/**
 * @file    vfs/dlc_catalog.cpp
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 * @license     BSD 3-Clause - see LICENSE
 */
#include "vfs/dlc_catalog.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <optional>
#include <set>
#include <sstream>
#include <system_error>
#include <utility>
#include <vector>

#include <toml++/toml.h>

#include <rex/filesystem/file_system.h>
#include <rex/filesystem/file_system_factory.h>
#include <rex/filesystem/stfs.h>
#include <rex/kernel/types/content.h>
#include <rex/module.h>
#include <rex/platform/file.h>
#include <rex/string/text.h>
#include <rex/types.h>

#include "core/logging.h"
#include "core/toml_file.h"
#include "core/xcontent.h"
#include "vfs/file_system.h"
#include "vfs/mounts.h"
#include "vfs/vfs.h"

using rex::kernel::XLanguage;

namespace bd::vfs {

namespace {

const DLCPackage kEmptyPackage{};

// info.txt holds "<discId> <packageId>". Some packs carry a single id.
i32 ParsePackageId(const std::filesystem::path &info_path) {
  const auto bytes = rex::platform::ReadHostFile(info_path);
  if (!bytes)
    return -1;
  std::istringstream ss(std::string(bytes->begin(), bytes->end()));
  i32 id = -1;
  i32 v;
  while (ss >> v)
    id = v;
  return id;
}

// Parse the [dlc] array of {file_name,enabled} in a dlc_state.toml at path.
// nullopt when the file is absent or fails to parse.
std::optional<std::map<std::string, bool>>
ParseDLCStateTOML(const std::filesystem::path &path) {
  auto tbl = LoadTOML(path);
  if (!tbl)
    return std::nullopt;

  std::map<std::string, bool> state;
  if (auto arr = (*tbl)["dlc"].as_array()) {
    for (auto &elem : *arr) {
      auto *t = elem.as_table();
      if (!t)
        continue;
      auto name = (*t)["file_name"].value<std::string>();
      if (!name || name->empty())
        continue;
      state[*name] = (*t)["enabled"].value<bool>().value_or(true);
    }
  }
  return state;
}

// A discovered pack with no dlc.toml entry would list as its content id hash.
// The .header sidecar carries the STFS display name, so prefer that.
std::string DisplayNameFromHeader(const std::filesystem::path &header_path) {
  const auto bytes = rex::platform::ReadHostFile(header_path, 0,
                                                 sizeof(rex::kernel::XCONTENT_AGGREGATE_DATA));
  if (!bytes || bytes->size() != sizeof(rex::kernel::XCONTENT_AGGREGATE_DATA))
    return {};
  rex::kernel::XCONTENT_AGGREGATE_DATA data{};
  std::memcpy(static_cast<void *>(&data), bytes->data(), sizeof(data));
  return rex::string::ToUTF8(data.GetDisplayName());
}

// Prune metadata entries whose pack is no longer present on disk, then add
// entries for newly discovered packs (name and enabled only). display_name
// falls back to the header sidecar, then the folder name. Returns whether
// the metadata list changed (caller should persist it).
bool ReconcileDLCList(std::vector<DLCPackage> &list,
                      const std::vector<std::pair<std::string, bool>> &packs,
                      const std::filesystem::path &sidecar_dir) {
  bool changed = false;

  auto it = list.begin();
  while (it != list.end()) {
    bool found = std::any_of(packs.begin(), packs.end(),
                             [&](const std::pair<std::string, bool> &p) {
                               return p.first == it->name;
                             });
    if (!found) {
      REXBD_INFO("dlc pruning stale entry: {}", it->name);
      it = list.erase(it);
      changed = true;
    } else {
      ++it;
    }
  }

  for (const auto &[name, enabled] : packs) {
    bool found =
        std::any_of(list.begin(), list.end(),
                    [&](const DLCPackage &info) { return info.name == name; });
    if (!found) {
      DLCPackage info;
      info.name = name;
      info.display_name =
          DisplayNameFromHeader(sidecar_dir / (name + ".header"));
      if (info.display_name.empty())
        info.display_name = name;
      info.enabled = enabled;
      REXBD_INFO("dlc discovered pack: {}", name);
      list.push_back(std::move(info));
      changed = true;
    }
  }

  return changed;
}

rex::Result<rex::filesystem::XContentPackageHeader>
ReadSTFSHeader(const std::filesystem::path &package) {
  return REX_FILES()->ReadPackageHeader(package);
}

using ContentId = std::array<u8, 0x14>;

constexpr ContentId kUltraHardMod = {0x2E, 0xA1, 0x10, 0xF0, 0xE8, 0xAA, 0x78,
                                     0x9C, 0x05, 0x0A, 0x34, 0xE2, 0x3B, 0x7A,
                                     0x6E, 0xDE, 0x65, 0x11, 0xA6, 0xAC};
constexpr ContentId kSixTreasures = {0x42, 0x89, 0xDC, 0x78, 0xFC, 0xC4, 0x4E,
                                     0x77, 0x36, 0x7C, 0x73, 0x10, 0x16, 0x2E,
                                     0x63, 0x99, 0xCE, 0x09, 0xC1, 0xE3};
constexpr ContentId kShuffleDungeon = {0x54, 0x71, 0x47, 0x7C, 0xA6, 0x38, 0xC7,
                                       0xC0, 0x2C, 0x1C, 0x9C, 0xF7, 0xFB, 0x65,
                                       0xDB, 0xB3, 0x42, 0x98, 0xF8, 0x79};
constexpr std::array<ContentId, 3> kSupportedContentIds = {
    kUltraHardMod, kSixTreasures, kShuffleDungeon};

bool IsSupportedContent(const u8 *content_id) {
  return std::any_of(kSupportedContentIds.begin(), kSupportedContentIds.end(),
                     [&](const ContentId &known) {
                       return std::equal(known.begin(), known.end(),
                                         content_id);
                     });
}

// Publish restores <pack>.header (XCONTENT_AGGREGATE_DATA + license mask)
// from the store sidecar into the profile XAM tree. Without it the engine's
// bdIsDownloadPackageInstalled sees license 0 and grants junk.
bool WriteHeaderSidecar(const std::filesystem::path &sidecar_dir,
                        const std::string &folder,
                        const rex::filesystem::XContentPackageHeader &stfs) {
  rex::kernel::XCONTENT_AGGREGATE_DATA data{};
  data.device_id = 1;
  data.content_type = rex::kernel::XContentType::kMarketplaceContent;
  data.title_id = stfs.metadata.execution_info.title_id;
  data.xuid = 0;
  data.SetDisplayName(stfs.metadata.GetDisplayName(XLanguage::kEnglish));
  data.SetFileName(folder);

  u32 license_mask = 0;
  for (const auto &lic : stfs.header.licenses) {
    if (lic.license_flags)
      license_mask |= lic.license_bits;
  }

  std::vector<u8> bytes(sizeof(data) + sizeof(license_mask));
  std::memcpy(bytes.data(), &data, sizeof(data));
  std::memcpy(bytes.data() + sizeof(data), &license_mask,
              sizeof(license_mask));
  return rex::platform::WriteHostFile(sidecar_dir / (folder + ".header"),
                                      bytes)
      .has_value();
}

// XAM marketplace content lives under xuid 0 (ContentType 2 forces it): content
// folders at <profile>/0000000000000000/4D5307DF/00000002/<name>, headers at
// .../Headers/00000002/<name>.header. The header (XCONTENT_AGGREGATE_DATA +
// license mask) is what the guest's bdIsDownloadPackageInstalled reads.
constexpr char kXUIDDir[] = "0000000000000000";
constexpr char kTitleDir[] = "4D5307DF";
constexpr char kTypeDir[] = "00000002";
constexpr char kHeadersDir[] = "Headers";

// DL_Param.ipk is registered natively through the guest's single "download"
// IPK slot (item grants + DL_config parsing). Each pack ships its own, so
// overlaying them would collide on shared paths. Only the map/data IPKs
// (DL_Map_*/DL_Dat_*) lack native backing.
bool IsOverlayArchive(std::string_view file) {
  return file.ends_with(".ipk") && !file.starts_with("dl_param");
}

// The engine reads DL_Param.ipk on its own, so it mounts below the engine's
// IO: it only gives a patched download\ table its base.
bool IsParamArchive(std::string_view file) {
  return file.ends_with(".ipk") && file.starts_with("dl_param");
}

std::string ArchiveMountName(const std::string &pack, const std::string &file) {
  return "dlc:" + pack + "/" + file;
}

} // namespace

// Sets root_ but does not scan: the enable flags a scan reads come from the
// profile, which is not known yet. SetProfile/Reload do the one scan.
void DLCCatalog::Init(const std::filesystem::path &dlc_root) {
  std::lock_guard lock(mutex_);
  root_ = dlc_root;
}

void DLCCatalog::SetProfile(const std::filesystem::path &profile) {
  std::lock_guard lock(mutex_);
  profile_ = profile;
}

void DLCCatalog::ScanLocked() {
  packages_.clear();

  auto enabled_map = LoadEnabledState();
  std::error_code ec;

  if (!std::filesystem::is_directory(root_, ec))
    return;

  for (const auto &entry : std::filesystem::directory_iterator(root_, ec)) {
    if (!entry.is_directory())
      continue;
    auto name = entry.path().filename().string();
    if (name == "dlc_thumbs" || name == ".headers")
      continue;

    DLCPackage pkg;
    pkg.name = name;
    pkg.display_name = name;
    pkg.root = entry.path();
    for (auto candidate :
         {pkg.root / "data" / "Download", pkg.root / "Download"}) {
      if (std::filesystem::is_directory(candidate, ec)) {
        pkg.download_dir = std::move(candidate);
        break;
      }
    }
    if (pkg.download_dir.empty()) {
      REXBD_WARN("dlc '{}' has no Download dir, ignoring", name);
      continue;
    }

    pkg.package_id =
        ParsePackageId(pkg.download_dir.parent_path() / "info.txt");

    if (!std::filesystem::is_regular_file(pkg.download_dir / "DL_Param.ipk",
                                          ec))
      REXBD_WARN("dlc pack '{}' has no DL_Param.ipk", pkg.name);

    auto it = enabled_map.find(pkg.name);
    pkg.enabled = it == enabled_map.end() ? true : it->second;
    packages_.push_back(std::move(pkg));
  }

  std::sort(
      packages_.begin(), packages_.end(),
      [](const DLCPackage &a, const DLCPackage &b) { return a.name < b.name; });

  auto enabled = std::count_if(packages_.begin(), packages_.end(),
                               [](const DLCPackage &p) { return p.enabled; });
  REXBD_INFO("dlc scanned {} pack(s), {} enabled", packages_.size(), enabled);
  for (const auto &pkg : packages_) {
    REXBD_DEBUG("dlc   pack '{}' package_id={} {}", pkg.name, pkg.package_id,
             pkg.enabled ? "enabled" : "disabled");
  }
}

void DLCCatalog::LoadMetadataLocked() {
  std::vector<DLCPackage> metadata;

  auto toml_path = root_ / "dlc.toml";
  if (auto tbl = LoadTOML(toml_path)) {
    if (auto arr = (*tbl)["dlc"].as_array()) {
      for (auto &elem : *arr) {
        auto *t = elem.as_table();
        if (!t)
          continue;

        DLCPackage info;
        if (auto v = (*t)["file_name"].value<std::string>())
          info.name = *v;
        if (auto v = (*t)["display_name"].value<std::string>())
          info.display_name = *v;
        if (auto v = (*t)["description"].value<std::string>())
          info.description = *v;
        if (auto v = (*t)["publisher"].value<std::string>())
          info.publisher = *v;

        if (info.name.empty())
          continue;
        if (info.display_name.empty())
          info.display_name = info.name;

        metadata.push_back(std::move(info));
      }
    }
  }

  std::vector<std::pair<std::string, bool>> packs;
  packs.reserve(packages_.size());
  for (const auto &pkg : packages_)
    packs.emplace_back(pkg.name, pkg.enabled);

  bool changed = ReconcileDLCList(metadata, packs, root_ / ".headers");

  for (auto &pkg : packages_) {
    auto it =
        std::find_if(metadata.begin(), metadata.end(),
                     [&](const DLCPackage &m) { return m.name == pkg.name; });
    if (it == metadata.end())
      continue;
    pkg.display_name = it->display_name;
    pkg.description = it->description;
    pkg.publisher = it->publisher;
  }

  if (changed)
    SaveMetadataLocked();
}

void DLCCatalog::SaveMetadataLocked() {
  auto toml_path = root_ / "dlc.toml";

  toml::array arr;
  for (const auto &pkg : packages_) {
    toml::table t;
    t.insert("file_name", pkg.name);
    t.insert("display_name", pkg.display_name);
    t.insert("description", pkg.description);
    t.insert("publisher", pkg.publisher);
    arr.push_back(std::move(t));
  }

  toml::table root;
  root.insert("dlc", std::move(arr));

  std::ostringstream text;
  text << root;
  if (auto written = rex::platform::WriteHostFile(toml_path, text.str());
      !written) {
    REXBD_ERROR("dlc failed writing dlc.toml: {}: {}", toml_path.string(),
                written.error().message);
    return;
  }

  REXBD_DEBUG("dlc saved dlc.toml ({} entries)", packages_.size());
}

std::map<std::string, bool> DLCCatalog::LoadEnabledState() const {
  if (profile_.empty())
    return {};
  auto parsed = ParseDLCStateTOML(profile_ / "dlc_state.toml");
  return parsed.value_or(std::map<std::string, bool>{});
}

bool DLCCatalog::SaveEnabledState(
    const std::map<std::string, bool> &state) const {
  if (profile_.empty())
    return false;
  toml::array arr;
  for (const auto &[name, en] : state) {
    toml::table t;
    t.insert("file_name", name);
    t.insert("enabled", en);
    arr.push_back(std::move(t));
  }
  toml::table root;
  root.insert("dlc", std::move(arr));
  std::ostringstream text;
  text << root;
  auto written =
      rex::platform::WriteHostFile(profile_ / "dlc_state.toml", text.str());
  if (!written) {
    REXBD_ERROR("dlc cannot write dlc_state.toml in {}: {}", profile_.string(),
                written.error().message);
    return false;
  }
  return true;
}

void DLCCatalog::ReloadLocked() {
  std::error_code ec;
  std::filesystem::create_directories(root_, ec);
  ScanLocked();
  LoadMetadataLocked();
  std::sort(packages_.begin(), packages_.end(),
            [](const DLCPackage &a, const DLCPackage &b) {
              return a.display_name < b.display_name;
            });
}

void DLCCatalog::Reload() {
  std::lock_guard lock(mutex_);
  if (root_.empty())
    return;
  ReloadLocked();
}

void DLCCatalog::FlushLocked() {
  std::map<std::string, bool> state;
  for (const auto &pkg : packages_)
    state[pkg.name] = pkg.enabled;
  if (SaveEnabledState(state))
    REXBD_DEBUG("dlc saved dlc_state.toml ({} entries)", state.size());
  else
    REXBD_WARN(
        "dlc dlc_state.toml not saved (no profile bound or write failed)");
}

size_t DLCCatalog::Count() const {
  std::lock_guard lock(mutex_);
  return packages_.size();
}

DLCPackage DLCCatalog::At(size_t i) const {
  std::lock_guard lock(mutex_);
  if (i >= packages_.size())
    return kEmptyPackage;
  return packages_[i];
}

bool DLCCatalog::IsEnabled(size_t i) const {
  std::lock_guard lock(mutex_);
  return i < packages_.size() && packages_[i].enabled;
}

bool DLCCatalog::SetEnabled(size_t i, bool on) {
  std::lock_guard lock(mutex_);
  if (i >= packages_.size() || packages_[i].enabled == on)
    return false;
  packages_[i].enabled = on;
  REXBD_INFO("dlc '{}' -> {}", packages_[i].display_name,
          on ? "enabled" : "disabled");
  FlushLocked();
  return true;
}

bool DLCCatalog::Remove(size_t i) {
  std::lock_guard lock(mutex_);
  if (i >= packages_.size()) {
    REXBD_ERROR("dlc Remove: index {} out of range", i);
    return false;
  }

  const DLCPackage pkg = packages_[i];
  if (pkg.name.empty() || pkg.name.find_first_of("/\\") != std::string::npos) {
    REXBD_ERROR("dlc Remove: refusing suspicious pack name '{}'", pkg.name);
    return false;
  }

  REXBD_INFO("dlc deleting '{}' ({})", pkg.display_name, pkg.name);

  // Before the delete: a mount holds its archive open, and one left registered
  // would go on answering for a pack that is gone.
  UnmountArchives(pkg);

  std::error_code ec;
  std::filesystem::remove_all(root_ / pkg.name, ec);
  if (ec) {
    REXBD_ERROR("dlc failed to remove pack dir: {}", ec.message());
    return false;
  }
  std::filesystem::remove(root_ / ".headers" / (pkg.name + ".header"), ec);
  RemovePublished(pkg.name);

  packages_.erase(packages_.begin() + static_cast<ptrdiff_t>(i));
  SaveMetadataLocked();
  FlushLocked();
  return true;
}

DLCValidation DLCCatalog::Validate(const std::filesystem::path &package) {
  DLCValidation result;

  std::error_code ec;
  if (package.empty() || !std::filesystem::is_regular_file(package, ec)) {
    result.error = "File not found.";
    return result;
  }

  // ReadSTFSHeader rejects missing/too-small files and invalid magic.
  auto header = ReadSTFSHeader(package);
  if (!header) {
    result.error = "Not a valid Xbox 360 content package (STFS).";
    return result;
  }

  const u32 title_id = header->metadata.execution_info.title_id;
  if (title_id != kBlueDragonTitleId) {
    REXBD_ERROR("dlc rejecting '{}': title {:08X} is not Blue Dragon ({:08X})",
             package.string(), title_id, kBlueDragonTitleId);
    result.error = "This package is not Blue Dragon content.";
    return result;
  }

  if (static_cast<rex::kernel::XContentType>(header->metadata.content_type) !=
      rex::kernel::XContentType::kMarketplaceContent) {
    result.error = "This package is not downloadable content (DLC).";
    return result;
  }

  if (!IsSupportedContent(header->header.content_id)) {
    REXBD_ERROR("dlc rejecting '{}': not a supported pack", package.string());
    result.error = "This package is not a supported Blue Dragon DLC.";
    return result;
  }

  result.ok = true;
  result.display_name =
      rex::string::ToUTF8(header->metadata.GetDisplayName(XLanguage::kEnglish));
  return result;
}

bool DLCCatalog::Install(const std::filesystem::path &package) {
  auto validation = Validate(package);
  if (!validation.ok) {
    REXBD_ERROR("dlc rejected '{}': {}", package.string(), validation.error);
    return false;
  }

  auto header = ReadSTFSHeader(package);
  if (!header) {
    REXBD_ERROR("dlc failed to read package header: {}", package.string());
    return false;
  }

  std::string display_name =
      rex::string::ToUTF8(header->metadata.GetDisplayName(XLanguage::kEnglish));
  std::string description =
      rex::string::ToUTF8(header->metadata.GetDescription(XLanguage::kEnglish));
  std::string publisher = rex::string::ToUTF8(header->metadata.GetPublisher());

  std::string folder = rex::platform::SanitizeFolderName(
      display_name, package.filename().string());
  // XCONTENT_DATA file_name is 42 chars. The .header must match the folder.
  if (folder.size() > 42)
    folder.resize(42);

  std::lock_guard lock(mutex_);

  auto dest = root_ / folder;
  if (std::filesystem::exists(dest)) {
    REXBD_WARN("dlc already installed: {}", folder);
    return false;
  }

  REXBD_INFO("dlc installing '{}' from {}", display_name, package.string());

  auto container = REX_FILES()->OpenContainer(package);
  if (!container) {
    REXBD_ERROR("dlc failed to open STFS package: {}: {}", package.string(),
             container.error().message);
    return false;
  }

  std::error_code ec;
  const bool ok = (*container)->Extract(dest).has_value();
  if (!ok) {
    REXBD_ERROR("dlc extraction failed: {}", package.string());
    std::filesystem::remove_all(dest, ec);
    return false;
  }

  if (!std::filesystem::exists(dest / "Download" / "DL_Param.ipk") &&
      !std::filesystem::exists(dest / "data" / "Download" / "DL_Param.ipk")) {
    REXBD_ERROR(
        "dlc package has no Download\\DL_Param.ipk, not Blue Dragon DLC");
    std::filesystem::remove_all(dest, ec);
    return false;
  }

  if (!WriteHeaderSidecar(root_ / ".headers", folder, *header)) {
    REXBD_ERROR("dlc failed to write header sidecar for '{}'", folder);
    std::filesystem::remove_all(dest, ec);
    return false;
  }

  ReloadLocked();

  // ReloadLocked's LoadMetadataLocked only knows name/display_name/enabled:
  // description and publisher come from the STFS header read above, so write
  // them onto the freshly reconciled entry before it hits disk.
  auto it = std::find_if(packages_.begin(), packages_.end(),
                         [&](const DLCPackage &p) { return p.name == folder; });
  if (it != packages_.end()) {
    it->description = description;
    it->publisher = publisher;
  }
  SaveMetadataLocked();

  REXBD_INFO("dlc installed successfully: {} ({})", display_name, folder);
  return true;
}

void DLCCatalog::RemovePublished(const std::string &name) const {
  if (profile_.empty() || name.empty())
    return;
  std::error_code ec;
  const auto title = profile_ / kXUIDDir / kTitleDir;
  std::filesystem::remove_all(title / kTypeDir / name, ec);
  if (ec)
    REXBD_WARN("dlc could not remove published pack '{}': {}", name,
            ec.message());
  std::filesystem::remove(title / kHeadersDir / kTypeDir / (name + ".header"),
                          ec);
}

void DLCCatalog::Publish() {
  std::vector<DLCPackage> packages;
  std::filesystem::path root, profile;
  {
    std::lock_guard lock(mutex_);
    packages = packages_;
    root = root_;
    profile = profile_;
  }
  if (profile.empty())
    return;

  const auto content_dir = profile / kXUIDDir / kTitleDir / kTypeDir;
  const auto headers_dir =
      profile / kXUIDDir / kTitleDir / kHeadersDir / kTypeDir;

  std::error_code ec;

  // Self-heal: a pack present only in the profile content tree means the
  // store copy was lost (e.g. the pre-fix wizard latch bug emptied it).
  // Adopt it back so the DLC menu and IPK overlay see it again.
  if (!root.empty() && std::filesystem::is_directory(content_dir, ec)) {
    bool adopted = false;
    for (const auto &e : std::filesystem::directory_iterator(content_dir, ec)) {
      std::error_code se;
      if (!e.is_directory(se) || e.is_symlink(se))
        continue;
      const auto name = e.path().filename().string();
      if (std::any_of(packages.begin(), packages.end(),
                      [&](const DLCPackage &p) { return p.name == name; }))
        continue;
      if (!std::filesystem::is_directory(e.path() / "Download", se) &&
          !std::filesystem::is_directory(e.path() / "data" / "Download", se))
        continue;
      const auto dest = root / name;
      if (std::filesystem::exists(dest, se))
        continue;
      std::error_code cp;
      std::filesystem::create_directories(root, cp);
      std::filesystem::copy(e.path(), dest,
                            std::filesystem::copy_options::recursive, cp);
      if (cp) {
        REXBD_ERROR("dlc failed to adopt orphaned pack '{}': {}", name,
                 cp.message());
        std::filesystem::remove_all(dest, cp);
        continue;
      }
      const auto header = headers_dir / (name + ".header");
      if (std::filesystem::is_regular_file(header, se)) {
        std::error_code hp;
        std::filesystem::create_directories(root / ".headers", hp);
        std::filesystem::copy_file(
            header, root / ".headers" / (name + ".header"),
            std::filesystem::copy_options::overwrite_existing, hp);
      }
      REXBD_DEBUG("dlc adopted orphaned pack '{}' from profile content tree",
               name);
      adopted = true;
    }
    if (adopted) {
      std::lock_guard lock(mutex_);
      if (!root_.empty())
        ReloadLocked();
      packages = packages_;
      root = root_;
      profile = profile_;
    }
  }

  std::set<std::string> enabled;
  for (const auto &p : packages)
    if (p.enabled)
      enabled.insert(p.name);

  // Clear entries we manage that are no longer enabled, plus any symlink left
  // on disk by installs that published packs as links. Unmanaged folders are
  // left for the enumerator.
  if (std::filesystem::is_directory(content_dir, ec)) {
    for (const auto &e : std::filesystem::directory_iterator(content_dir, ec)) {
      const auto name = e.path().filename().string();
      std::error_code se;
      if (e.is_symlink(se)) {
        // Never remove_all a symlink: remove only the link, not its target
        // (which is the master pack data in the store).
        std::filesystem::remove(e.path(), se);
        std::filesystem::remove(headers_dir / (name + ".header"), se);
        continue;
      }
      const bool is_pack =
          std::any_of(packages.begin(), packages.end(),
                      [&](const DLCPackage &p) { return p.name == name; });
      if (is_pack && !enabled.count(name)) {
        std::filesystem::remove_all(e.path(), se);
        std::filesystem::remove(headers_dir / (name + ".header"), se);
      }
    }
  }

  i32 ready = 0;
  for (const auto &p : packages) {
    if (!p.enabled)
      continue;
    const auto dest = content_dir / p.name;
    if (!std::filesystem::exists(dest, ec)) {
      std::filesystem::create_directories(content_dir, ec);
      std::error_code cp;
      std::filesystem::copy(p.root, dest,
                            std::filesystem::copy_options::recursive, cp);
      if (cp) {
        REXBD_ERROR("dlc failed to stage pack '{}': {}", p.name, cp.message());
        std::filesystem::remove_all(dest, cp);
        continue;
      }
    }
    // Header priority: the profile's own header, else the store sidecar. The
    // header's license mask is what the guest's bdIsDownloadPackageInstalled
    // reads. Missing it -> items granted as worthless junk.
    const auto header = headers_dir / (p.name + ".header");
    if (!std::filesystem::exists(header, ec)) {
      const auto sidecar = root / ".headers" / (p.name + ".header");
      if (std::filesystem::exists(sidecar, ec)) {
        std::error_code cp;
        std::filesystem::create_directories(headers_dir, cp);
        std::filesystem::copy_file(
            sidecar, header, std::filesystem::copy_options::overwrite_existing,
            cp);
        if (!cp)
          REXBD_DEBUG("dlc restored header for '{}' from store sidecar",
                      p.name);
      }
      if (!std::filesystem::exists(header, ec))
        REXBD_WARN("dlc no header sidecar for '{}': its items will not be "
                "granted (worthless junk)",
                p.name);
    }
    ++ready;
  }
  REXBD_DEBUG("dlc published {} enabled pack(s) into profile content tree",
           ready);
}

void DLCCatalog::MountArchives() {
  std::vector<DLCPackage> packages;
  {
    std::lock_guard lock(mutex_);
    packages = packages_;
  }

  // packages_ is display_name order (ReloadLocked sorts it for the UI list),
  // but this walk needs name order, matching the key IPKMount::Find resolves a
  // bare record name against, so two packs shipping the same record name
  // collide the same way regardless of how their display names sort.
  std::sort(
      packages.begin(), packages.end(),
      [](const DLCPackage &a, const DLCPackage &b) { return a.name < b.name; });

  // A pack disabled since the last launch stops answering before the enabled
  // packs register again.
  for (const auto &pack : packages)
    if (!pack.enabled)
      UnmountArchives(pack);

  i32 packs = 0, archives = 0;
  for (const auto &pack : packages) {
    if (!pack.enabled || pack.download_dir.empty())
      continue;

    std::error_code ec;
    bool any = false;
    for (const auto &de :
         std::filesystem::directory_iterator(pack.download_dir, ec)) {
      auto file = rex::string::utf8_lower_ascii(de.path().filename().string());
      const bool param = IsParamArchive(file);
      if (!param && !IsOverlayArchive(file))
        continue;

      // Prefixed so a browse of the guest file tree finds these records under
      // the pack that shipped them rather than loose at the disc root.
      auto mount = IPKMount::Open(de.path(), Key::FromRelative("dlc") /
                                                 Key::FromRelative(pack.name) /
                                                 Key::FromRelative(file));
      if (!mount)
        continue;
      VFS::Get().Files().Add(ArchiveMountName(pack.name, file),
                             param ? kPriorityDLCParam : kPriorityDLC,
                             std::move(mount));
      if (param)
        continue;
      ++archives;
      any = true;
    }
    if (any)
      ++packs;
  }

  REXBD_INFO("dlc mounted {} archive(s) from {} pack(s)", archives, packs);
}

void DLCCatalog::UnmountArchives(const DLCPackage &pack) const {
  if (pack.download_dir.empty())
    return;

  std::error_code ec;
  for (const auto &de :
       std::filesystem::directory_iterator(pack.download_dir, ec)) {
    const auto file =
        rex::string::utf8_lower_ascii(de.path().filename().string());
    if (IsOverlayArchive(file) || IsParamArchive(file))
      VFS::Get().Files().Remove(ArchiveMountName(pack.name, file));
  }
}

} // namespace bd::vfs
