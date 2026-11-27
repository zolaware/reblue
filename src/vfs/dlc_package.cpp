/**
 * @file    vfs/dlc_package.cpp
 * @brief   STFS package validation, extraction, and header sidecar handling.
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 * @license     BSD 3-Clause - see LICENSE
 */
#include "core/logging.h"
#include "core/xcontent.h"
#include "vfs/dlc_catalog.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <system_error>
#include <vector>

#include <rex/filesystem/file_system.h>
#include <rex/platform/file.h>
#include <rex/filesystem/file_system_factory.h>
#include <rex/filesystem/stfs.h>
#include <rex/module.h>
#include <rex/string/text.h>
#include <rex/kernel/types/content.h>
#include <rex/types.h>

using rex::kernel::XLanguage;

namespace bd::vfs {

namespace {

rex::Result<rex::filesystem::XContentPackageHeader>
ReadSTFSHeader(const std::filesystem::path &package) {
  auto *files = rex::AppInterfaces::Get<rex::filesystem::IFileSystemFactory>();
  if (!files) {
    return rex::Err<rex::filesystem::XContentPackageHeader>(
        rex::ErrorCategory::kModule, "the file system module is not running");
  }
  return files->ReadPackageHeader(package);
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

std::string SanitizeFolderName(const std::string &name) {
  std::string out;
  for (char c : name) {
    if (std::isalnum(static_cast<unsigned char>(c)) || c == ' ' || c == '-' ||
        c == '_' || c == '.')
      out += c;
  }
  while (!out.empty() && (out.back() == ' ' || out.back() == '.'))
    out.pop_back();
  auto b = out.find_first_not_of(' ');
  return b == std::string::npos ? std::string() : out.substr(b);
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

} // namespace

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

  std::string folder = SanitizeFolderName(display_name);
  if (folder.empty())
    folder = package.filename().string();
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

  auto *files = rex::AppInterfaces::Get<rex::filesystem::IFileSystemFactory>();
  if (!files) {
    REXBD_ERROR("dlc cannot open {}: the file system module is not running",
                 package.string());
    return false;
  }
  auto container = files->OpenContainer(package);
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

} // namespace bd::vfs
