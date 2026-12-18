/**
 * @file    installer/disc_install.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "installer/disc_install.h"

#include <rex/filesystem/file_system.h>
#include <rex/filesystem/file_system_factory.h>
#include <rex/filesystem/stfs.h>
#include <rex/module.h>
#include <rex/platform/file.h>
#include <rex/kernel/module.h>
#include <rex/kernel/types/content.h>
#include <rex/string/text.h>

#include <algorithm>
#include <array>
#include <exception>
#include <map>
#include <optional>
#include <set>
#include <string_view>
#include <utility>
#include <vector>

#include "core/i18n.h"
#include "core/logging.h"
#include "core/xcontent.h"
#include "embedded.h"
#include "vfs/vfs.h"

namespace bd::installer {

namespace fs = std::filesystem;

namespace {

std::string DiscMarker(int disc_number) {
  return "bd_disc_" + std::to_string(disc_number) + ".xml";
}

bool ValidateDisc(const rex::filesystem::IContainerImage &container,
                  const rex::filesystem::ContainerNode &root, int disc_number) {
  return FindEntry(container, root, DiscMarker(disc_number)) != nullptr;
}

constexpr std::string_view kDefaultXEX = "default.xex";

constexpr std::string_view kDigestMount = "\\Device\\Install";

// Mounts source as type and reads the section digest of the default.xex in
// its folder.
std::optional<SectionDigest>
ReadSectionDigest(rex::filesystem::ProviderType type, const fs::path &source,
                  const std::string &folder) {
  auto *factory = REX_FILES();
  if (!factory)
    return std::nullopt;
  const auto files = factory->Create();
  const auto mounted = files->Mount(
      {.path = std::string(kDigestMount), .type = type, .source = source});
  if (!mounted) {
    REXBD_ERROR("installer cannot mount {}: {}",
                rex::string::PathToUTF8(source),
                mounted.error().GetDescription());
    return std::nullopt;
  }
  std::string path(kDigestMount);
  if (!folder.empty())
    path += "\\" + folder;
  path += "\\";
  path += kDefaultXEX;
  const auto digest = factory->ReadImageDigest(*files, path);
  if (!digest) {
    REXBD_ERROR("installer cannot read the digest of {}: {}", path,
                digest.error().GetDescription());
    return std::nullopt;
  }
  return *digest;
}

} // namespace

std::optional<SectionDigest> DiscImage::Digest(int disc_number) const {
  const auto *root = Root(disc_number);
  if (!root)
    return std::nullopt;
  return ReadSectionDigest(
      container_->GetType() == rex::filesystem::ContainerType::kGDFX
          ? rex::filesystem::ProviderType::kDiscImage
          : rex::filesystem::ProviderType::kSTFS,
      container_->GetPath(), container_->GetNodePath(*root));
}

std::optional<std::string>
DiscSet::SetInstall(const fs::path &game,
                    const std::optional<SetIdentity> &recorded) {
  installed_ = Installed{.recorded = recorded};
  if (!recorded) {
    installed_->release = ReadSectionDigest(
        rex::filesystem::ProviderType::kHostDirectory, game, {});
    installed_->languages =
        vfs::BootLanguages::FromFile(game / "bd_boot.ini");
    if (!installed_->release)
      REXBD_WARN("installer cannot read the release of {}, a repair takes "
                 "the discs of either release",
                 rex::string::PathToUTF8(game));
  }
  for (int n = 1; n <= kDiscCount; ++n) {
    if (const auto &added = discs_[n - 1]) {
      if (auto refusal = InstallRefusal(*added, "an added disc", n))
        return refusal;
    }
  }
  return std::nullopt;
}

// Without a recorded set, only the installed bd_boot.ini tells the two
// Western sets apart. Unticked languages, adds from another set and removals
// change its [Language] and [Voice] lines, and [MovieVoice] holds the voices
// of the set the movies came from. A repair is refused only when none of the
// installed languages but English is on the discs and [MovieVoice] differs
// from their voices. It is confirmed only when every installed language is
// on the discs and [MovieVoice] equals their voices.
DiscSet::Match DiscSet::Compare(const SetIdentity &disc) const {
  if (installed_->recorded)
    return disc == *installed_->recorded ? Match::kSame : Match::kOther;
  if (!installed_->release)
    return Match::kUnknown;
  if (disc.digest != *installed_->release)
    return Match::kOther;

  const vfs::BootLanguages &ini = installed_->languages;
  const auto on_disc = [&disc](const std::string &code) {
    return std::ranges::contains(disc.text, code) ||
           std::ranges::contains(disc.voice, code);
  };
  std::set<std::string> extra = ini.All();
  extra.erase(std::string(vfs::BootLanguages::kRequired));
  if (extra.empty())
    return Match::kUnknown;
  const bool movies = ini.Movie() == disc.voice;
  if (!movies && std::ranges::none_of(extra, on_disc))
    return Match::kOther;
  if (movies && std::ranges::all_of(ini.All(), on_disc))
    return Match::kSame;
  return Match::kUnknown;
}

std::optional<std::string> DiscSet::InstallRefusal(const SetIdentity &disc,
                                                   std::string_view name,
                                                   int disc_number) const {
  if (!installed_ || Compare(disc) != Match::kOther)
    return std::nullopt;
  const SetIdentity::Record set = disc.ToRecord();
  if (installed_->recorded) {
    const SetIdentity::Record installed = installed_->recorded->ToRecord();
    REXBD_ERROR("installer refused {} as DVD {}, its set is {} with text [{}] "
                "and voice [{}], the install has {} with text [{}] and voice "
                "[{}]",
                name, disc_number, set.digest, set.text, set.voice,
                installed.digest, installed.text, installed.voice);
  } else {
    const SetIdentity::Record installed =
        SetIdentity{.digest = *installed_->release,
                    .text = installed_->languages.Text(),
                    .voice = installed_->languages.Voice()}
            .ToRecord();
    const SetIdentity::Record movies =
        SetIdentity{.voice = installed_->languages.Movie()}.ToRecord();
    REXBD_ERROR("installer refused {} as DVD {}, its set is {} with text [{}] "
                "and voice [{}], the install has {} with text [{}], voice [{}] "
                "and movie voice [{}]",
                name, disc_number, set.digest, set.text, set.voice,
                installed.digest, installed.text, installed.voice,
                movies.voice);
  }
  return I18N::Get().Text("installer.error.other_set");
}

std::optional<std::string> DiscSet::Add(const DiscImage &image,
                                        int disc_number) {
  const std::string name =
      rex::string::PathToUTF8(image.container().GetPath().filename());
  const auto digest = image.Digest(disc_number);
  if (!digest) {
    REXBD_ERROR("installer cannot read the {} header in {}", kDefaultXEX, name);
    return std::string();
  }
  if (!std::ranges::contains(allowed_, *digest)) {
    REXBD_ERROR("installer refused {}, its {} section digest is {}", name,
                kDefaultXEX, SetIdentity{.digest = *digest}.ToRecord().digest);
    return I18N::Get().Text(*digest == kJapaneseReleaseSectionDigest
                                ? "installer.error.japanese_release"
                                : "installer.error.incompatible_disc");
  }
  const vfs::BootLanguages languages =
      vfs::BootLanguages::FromDisc(image.container(), *image.Root(disc_number));
  SetIdentity disc{*digest, languages.Text(), languages.Voice()};
  if (auto refusal = InstallRefusal(disc, name, disc_number))
    return refusal;
  for (int other = 1; other <= kDiscCount; ++other) {
    const auto &added = discs_[other - 1];
    if (other == disc_number || !added || *added == disc)
      continue;
    const SetIdentity::Record set = disc.ToRecord();
    const SetIdentity::Record before = added->ToRecord();
    REXBD_ERROR("installer refused {} as DVD {}, its {} section digest is {} "
                "with text [{}] and voice [{}], DVD {} has {} with text [{}] "
                "and voice [{}]",
                name, disc_number, kDefaultXEX, set.digest, set.text,
                set.voice, other, before.digest, before.text, before.voice);
    return I18N::Get().Fmt("installer.error.mixed_sets", disc_number, other);
  }
  discs_[disc_number - 1] = std::move(disc);
  return std::nullopt;
}

std::optional<SetIdentity> DiscSet::Identity() const {
  const bool complete = std::ranges::all_of(
      discs_, [](const auto &added) { return added.has_value(); });
  if (!installed_)
    return complete ? discs_[0] : std::nullopt;
  if (complete && Compare(*discs_[0]) == Match::kSame)
    return discs_[0];
  return installed_->recorded;
}

std::string DiscImage::Fingerprint(int disc_number) const {
  size_t marker_size = 0;
  if (const auto *entry = FindEntry(*container_, *Root(disc_number),
                                    DiscMarker(disc_number));
      entry != nullptr)
    marker_size = entry->info.size;
  return std::to_string(content_size_) + ":" + std::to_string(marker_size);
}

DiscImage::DiscImage(std::unique_ptr<rex::filesystem::IContainerImage> container,
                     size_t content_size)
    : container_(std::move(container)), content_size_(content_size) {
  const auto &root = container_->GetRoot();
  for (int n = 1; n <= kDiscCount; ++n) {
    if (ValidateDisc(*container_, root, n)) {
      roots_[n - 1] = &root;
      continue;
    }
    const auto *sub = container_->Find("Disc" + std::to_string(n));
    if (sub && ValidateDisc(*container_, *sub, n))
      roots_[n - 1] = sub;
  }
}

DiscImage::~DiscImage() = default;

std::unique_ptr<DiscImage> DiscImage::Open(const fs::path &file) {
  std::error_code ec;
  if (!fs::is_regular_file(file, ec))
    return nullptr;

  auto *files = REX_FILES();
  if (!files)
    return nullptr;
  auto opened = files->OpenContainer(file);
  if (!opened)
    return nullptr;
  auto container = std::move(*opened);
  if (container->GetType() == rex::filesystem::ContainerType::kGDFX)
    return std::make_unique<DiscImage>(std::move(container),
                                       fs::file_size(file, ec));

  const auto *header = container->GetHeader();
  if (!header)
    return nullptr;
  if (static_cast<rex::kernel::XContentType>(header->metadata.content_type) !=
          rex::kernel::XContentType::kGamesOnDemand ||
      header->metadata.execution_info.title_id != kBlueDragonTitleId)
    return nullptr;
  return std::make_unique<DiscImage>(
      std::move(container),
      static_cast<size_t>(header->metadata.data_file_size));
}

namespace {

std::vector<std::string> LoadManifest() {
  const std::string_view blob = bd::Embedded("installer/manifest.txt").text();
  std::vector<std::string> out;
  for (const std::string_view line : rex::string::utf8_split(blob, "\r\n", true))
    out.emplace_back(line);
  return out;
}

bool IsUnsafePath(const std::string &path) {
  if (path.empty())
    return true;
  if (path.find('\0') != std::string::npos)
    return true;
  if (path.front() == '/' || path.front() == '\\')
    return true;
  if (path.size() >= 2 && path[1] == ':')
    return true;
  fs::path p(path);
  for (const auto &part : p) {
    if (part.string() == "..")
      return true;
  }
  return false;
}

struct DiscEntry {
  const rex::filesystem::IContainerImage *container = nullptr;
  const rex::filesystem::ContainerNode *node = nullptr;

  explicit operator bool() const { return node != nullptr; }
  DiscEntry Find(std::string_view path) const {
    return {container, FindEntry(*container, *node, path)};
  }
};

void CollectDiscFiles(const DiscEntry &dir, const std::string &prefix,
                      std::vector<std::pair<std::string, DiscEntry>> &out) {
  for (const u32 index : dir.node->children) {
    const DiscEntry child{dir.container, &dir.container->GetNodes()[index]};
    std::string child_path = prefix + "/" + child.node->info.name;
    if (IsDirectory(*child.node)) {
      CollectDiscFiles(child, child_path, out);
    } else {
      out.emplace_back(std::move(child_path), child);
    }
  }
}

bool ExtractOne(const DiscEntry &entry, const fs::path &dest_path,
                InstallProgress &progress) {
  if (CopyEntry(*entry.container, *entry.node, dest_path))
    return true;
  progress.SetError(I18N::Get().Fmt("installer.error.copy_failed",
                                    entry.container->GetNodePath(*entry.node)));
  progress.failed.store(true);
  return false;
}

constexpr std::string_view kIPKExt = ".ipk";
constexpr std::string_view kIPKMagic = "IPK1";

bool IsDamagedIPK(const std::string &relative_path, const fs::path &file) {
  if (!relative_path.ends_with(kIPKExt))
    return false;
  const auto magic = rex::platform::ReadHostFile(file, 0, kIPKMagic.size());
  return !magic || magic->size() != kIPKMagic.size() ||
         std::string_view(reinterpret_cast<const char *>(magic->data()),
                          magic->size()) != kIPKMagic;
}

using DiscRoots = std::array<DiscEntry, kDiscCount>;

bool OpenRoots(const std::array<fs::path, kDiscCount> &sources,
               std::map<fs::path, std::unique_ptr<DiscImage>> &images,
               DiscRoots &roots, InstallProgress &progress) {
  for (int i = 0; i < kDiscCount; ++i) {
    auto &image = images[sources[i]];
    if (!image)
      image = DiscImage::Open(sources[i]);
    if (image)
      roots[i] = {&image->container(), image->Root(i + 1)};
    if (!roots[i]) {
      progress.SetError(I18N::Get().Fmt("installer.error.open_source",
                                        sources[i].filename().string(), i + 1));
      progress.failed.store(true);
      return false;
    }
  }
  return true;
}

bool CheckReleases(const std::array<fs::path, kDiscCount> &sources,
                   const std::map<fs::path, std::unique_ptr<DiscImage>> &images,
                   std::span<const SectionDigest> allowed,
                   InstallProgress &progress) {
  DiscSet discs(allowed);
  for (int i = 0; i < kDiscCount; ++i) {
    const auto refusal = discs.Add(*images.at(sources[i]), i + 1);
    if (!refusal)
      continue;
    progress.SetError(!refusal->empty()
                          ? *refusal
                          : I18N::Get().Fmt("installer.error.open_source",
                                            sources[i].filename().string(),
                                            i + 1));
    progress.failed.store(true);
    return false;
  }
  return true;
}

struct Selected {
  std::set<std::string> text;
  std::set<std::string> voice;
  bool movies = true;

  std::set<std::string> Codes() const {
    std::set<std::string> out(text.begin(), text.end());
    out.insert(voice.begin(), voice.end());
    return out;
  }
};

Selected Resolve(const InstallSelection &selection) {
  Selected out;
  out.movies = selection.movies;
  for (const auto &lang : selection.languages) {
    if (lang.text)
      out.text.insert(lang.code);
    if (lang.voice)
      out.voice.insert(lang.code);
  }
  return out;
}

std::string ForwardSlashes(const std::string &path) {
  std::string out = path;
  for (auto &ch : out) {
    if (ch == '\\')
      ch = '/';
  }
  return out;
}

constexpr std::string_view kMovieDirs[] = {"movie/", "map/movie/"};

bool IsMovieRow(const std::string &path) {
  const std::string norm = ForwardSlashes(path);
  for (auto dir : kMovieDirs) {
    if (norm.rfind(dir, 0) == 0)
      return true;
  }
  return false;
}

bool Wanted(const std::string &path, const Selected &selection) {
  const std::string norm = ForwardSlashes(path);

  for (auto dir : kMovieDirs) {
    if (norm.rfind(dir, 0) == 0)
      return selection.movies;
  }

  const std::string head = norm.substr(0, norm.find('/'));
  for (const I18N::LocaleInfo &locale : I18N::kLocales) {
    const std::string code(locale.lower);
    const auto files = vfs::BootLanguages::Files(code);
    if (norm == files.pack.generic_string())
      return selection.text.count(code) != 0;
    if (head == files.memory.generic_string() ||
        head == files.stream.generic_string())
      return selection.voice.count(code) != 0;
  }

  return true;
}

struct PlanItem {
  std::string path;
  DiscEntry entry;
  size_t size;
  bool needs_copy;
};

struct InstallPlan {
  fs::path dest;
  bool skip_present = false;

  std::vector<PlanItem> items;
  size_t total_bytes = 0;
  size_t hits_per_disc[kDiscCount] = {};
  std::set<std::string> seen_lang;

  bool WillCopy(const std::string &path, const DiscEntry &entry) const {
    if (!entry)
      return false;
    if (!skip_present)
      return true;
    std::error_code ec;
    const auto present = dest / fs::path(path);
    if (!fs::exists(present, ec) ||
        fs::file_size(present, ec) != entry.node->info.size)
      return true;
    return IsDamagedIPK(path, present);
  }

  void Add(const std::string &path, const DiscEntry &entry, int disc,
           bool force = false) {
    const size_t size = entry ? static_cast<size_t>(entry.node->info.size) : 0;
    const bool needs_copy = force ? static_cast<bool>(entry)
                                  : WillCopy(path, entry);
    if (needs_copy)
      total_bytes += size;
    if (disc >= 0)
      ++hits_per_disc[disc];
    items.push_back({path, entry, size, needs_copy});
  }

  void AddMovies(const DiscRoots &roots,
                 const std::vector<std::string> &manifest) {
    for (const auto &path : manifest) {
      if (IsUnsafePath(path) || !IsMovieRow(path))
        continue;
      for (int di = 0; di < kDiscCount; ++di) {
        const auto e = roots[di].Find(path);
        if (!e)
          continue;
        Add(path, e, di, true);
        break;
      }
    }
  }

  void AddLanguage(const DiscRoots &roots, const std::string &lang, bool text,
                   bool voice) {
    const auto files = vfs::BootLanguages::Files(lang);
    const std::string packmem = files.pack.generic_string();
    const std::string lang_dirs[] = {files.memory.generic_string(),
                                     files.stream.generic_string()};
    for (int di = 0; di < kDiscCount; ++di) {
      const auto &root = roots[di];

      if (text) {
        if (const auto e = root.Find(packmem);
            e && seen_lang.insert(packmem).second) {
          Add(packmem, e, di);
        }
      }

      if (!voice)
        continue;

      for (const auto &dir_name : lang_dirs) {
        const auto d = root.Find(dir_name);
        if (!d || !IsDirectory(*d.node))
          continue;
        std::vector<std::pair<std::string, DiscEntry>> files;
        CollectDiscFiles(d, dir_name, files);
        for (auto &[rel, entry] : files) {
          if (!seen_lang.insert(rel).second)
            continue;
          Add(rel, entry, di);
        }
      }
    }
  }
};

bool RunCopyLoop(const InstallPlan &plan, const fs::path &game_data_dest,
                 InstallProgress &progress, size_t &skipped) {
  for (const auto &item : plan.items) {
    if (progress.canceled.load())
      break;
    if (progress.failed.load())
      break;

    if (!item.needs_copy) {
      if (item.entry)
        ++skipped;
      progress.files_done.fetch_add(1);
      continue;
    }

    progress.SetCurrentFile(item.path);

    const auto dest_path = game_data_dest / fs::path(item.path);
    if (!ExtractOne(item.entry, dest_path, progress))
      return false;

    if (IsDamagedIPK(item.path, dest_path)) {
      REXBD_ERROR("Damaged archive on the install source: {}", item.path);
      progress.SetError(
          I18N::Get().Fmt("installer.error.damaged_source", item.path));
      progress.failed.store(true);
      return false;
    }

    progress.files_done.fetch_add(1);
    progress.bytes_done.fetch_add(item.size);
  }

  return !progress.failed.load() && !progress.canceled.load();
}

// 'length' bytes of a disc file from 'offset'. Empty on a short read.
std::vector<u8> ReadDiscBytes(const DiscEntry &entry, u64 offset, u64 length) {
  const u64 size = entry.node->info.size;
  if (offset > size || length > size - offset)
    return {};
  std::vector<u8> out(static_cast<size_t>(length));
  if (out.empty())
    return out;
  const auto read = entry.container->Read(*entry.node, offset, out);
  if (!read || *read != out.size())
    return {};
  return out;
}

// The engine builds a voice language's lip sync names from the voice type
// ('%s%s.lip') and names its staff roll list sequence\staff\voicelist_yy.u16.
// Every other record with a language suffix belongs to that language's text.
bool IsVoiceRecord(std::string_view stem, std::string_view extension) {
  return extension == ".lip" || stem.starts_with("voicelist_");
}

// The archives every language shares, on every disc of the set.
std::vector<std::pair<std::string, DiscEntry>>
SharedArchives(const DiscRoots &roots) {
  std::vector<std::pair<std::string, DiscEntry>> archives;
  for (const DiscEntry &root : roots) {
    std::vector<std::pair<std::string, DiscEntry>> files;
    CollectDiscFiles(root, "", files);
    for (auto &[path, entry] : files) {
      const std::string lower = rex::string::utf8_lower_ascii(path);
      const std::string_view name =
          std::string_view(lower).substr(lower.rfind('/') + 1);
      if (lower.ends_with(kIPKExt) && !name.starts_with("packmem_"))
        archives.emplace_back(std::move(path), entry);
    }
  }
  return archives;
}

// A language's records in the archives every language shares are its text,
// fonts, tutorial screens and title logos, and its voice's lip sync. Only the
// installed set's shared archives are on disk. Each language in 'languages'
// gets its records in a text and a voice archive of its own. Counts one file
// done per archive in 'archives'.
bool CopySharedRecords(
    const std::vector<std::pair<std::string, DiscEntry>> &archives,
    const std::vector<LanguageChoice> &languages, const fs::path &game,
    InstallProgress &progress) {
  if (std::ranges::none_of(languages, [](const LanguageChoice &lang) {
        return lang.text || lang.voice;
      })) {
    progress.files_done.fetch_add(archives.size());
    return true;
  }

  struct Output {
    std::vector<vfs::IPKStoredRecord> records;
    std::set<std::string> names;
  };
  std::map<fs::path, Output> outputs;
  for (const auto &[path, entry] : archives) {
    if (progress.canceled.load())
      return false;
    progress.SetCurrentFile(path);

    const u64 table_size = vfs::IPKMount::TableSize(
        ReadDiscBytes(entry, 0, vfs::IPKMount::kHeaderSize));
    const std::vector<u8> table =
        table_size ? ReadDiscBytes(entry, 0, table_size) : std::vector<u8>{};
    for (const vfs::IPKRecord &record : vfs::IPKMount::Records(table)) {
      const std::string lower = rex::string::utf8_lower_ascii(record.name);
      const size_t slash = lower.rfind('\\');
      const std::string_view base =
          slash == std::string::npos
              ? std::string_view(lower)
              : std::string_view(lower).substr(slash + 1);
      const size_t dot = base.rfind('.');
      const std::string_view stem = base.substr(0, dot);
      const std::string_view extension =
          dot == std::string_view::npos ? std::string_view{}
                                        : base.substr(dot);
      const bool voice = IsVoiceRecord(stem, extension);

      for (const LanguageChoice &lang : languages) {
        if (!(voice ? lang.voice : lang.text) ||
            !stem.ends_with("_" + lang.code))
          continue;
        const auto files = vfs::BootLanguages::Files(lang.code);
        Output &out = outputs[voice ? files.voiceArchive : files.textArchive];
        if (!out.names.insert(lower).second)
          break;
        std::vector<u8> stored =
            ReadDiscBytes(entry, record.offset, record.zsize);
        if (stored.size() != record.zsize) {
          REXBD_ERROR("Could not read {} from {}", record.name, path);
          progress.SetError(
              I18N::Get().Fmt("installer.error.copy_failed", record.name));
          progress.failed.store(true);
          return false;
        }
        out.records.push_back({.record = record, .stored = std::move(stored)});
        break;
      }
    }
    progress.files_done.fetch_add(1);
  }

  for (const auto &[relative, out] : outputs) {
    const fs::path dest = game / relative;
    progress.SetCurrentFile(rex::string::PathToUTF8(relative));
    std::error_code ec;
    fs::create_directories(dest.parent_path(), ec);
    if (!rex::platform::WriteHostFile(dest, vfs::IPKMount::Build(out.records))) {
      REXBD_ERROR("Could not write {}", dest.string());
      progress.SetError(I18N::Get().Fmt("installer.error.copy_failed",
                                        rex::string::PathToUTF8(relative)));
      progress.failed.store(true);
      return false;
    }
    REXBD_INFO("Language records: {} ({} records)",
               rex::string::PathToUTF8(relative), out.records.size());
  }
  return true;
}

std::array<vfs::BootLanguages, kDiscCount>
DiscLanguages(const DiscRoots &roots) {
  std::array<vfs::BootLanguages, kDiscCount> out;
  for (int i = 0; i < kDiscCount; ++i)
    out[i] = vfs::BootLanguages::FromDisc(*roots[i].container, *roots[i].node);
  return out;
}

bool FlushBootIni(const vfs::BootLanguages &langs,
                  const fs::path &game_data_dest, InstallProgress &progress) {
  const auto ini_path = game_data_dest / "bd_boot.ini";
  if (langs.Flush(ini_path))
    return true;
  REXBD_ERROR("Failed to update '{}'", ini_path.string());
  progress.SetError(
      I18N::Get().Fmt("installer.error.boot_ini", ini_path.string()));
  progress.failed.store(true);
  return false;
}

void RebuildPackIndex(const fs::path &game_data_dest,
                      InstallProgress &progress) {
  progress.SetCurrentFile("pack index");
  vfs::VFS::BuildPackIndex(game_data_dest,
                           vfs::Paths(game_data_dest, {}).Cache());
}

template <typename F> std::thread Guarded(InstallProgress &progress, F body) {
  return std::thread([&progress, body = std::move(body)]() mutable {
    std::string what;
    try {
      body();
      return;
    } catch (const std::exception &e) {
      what = e.what();
    } catch (...) {
      what = "unknown";
    }
    REXBD_ERROR("Installer thread stopped on an exception: {}", what);
    progress.SetError(I18N::Get().Fmt("installer.error.exception", what));
    progress.failed.store(true);
    progress.complete.store(true);
  });
}

} // namespace

InstallSelection InstallSelection::FromInstall(const fs::path &game) {
  InstallSelection selection;
  const vfs::BootLanguages installed =
      vfs::BootLanguages::FromFile(game / "bd_boot.ini");
  for (const auto &code : installed.All())
    selection.languages.push_back(
        {code, installed.HasText(code), installed.HasVoice(code)});
  std::error_code ec;
  selection.movies = fs::is_directory(game / "movie", ec);
  return selection;
}

std::thread
Installer::RunAsync(const std::array<fs::path, kDiscCount> &sources,
                    const fs::path &game_data_dest, bool repair,
                    const InstallSelection &selection,
                    InstallProgress &progress, bool require_complete) {
  return Guarded(progress, [sources, game_data_dest, repair, selection, &progress, require_complete]() {
    std::map<fs::path, std::unique_ptr<DiscImage>> images;
    DiscRoots roots{};
    if (!OpenRoots(sources, images, roots, progress) ||
        !CheckReleases(sources, images, kGameInstallSectionDigests, progress)) {
      progress.complete.store(true);
      return;
    }

    const vfs::BootLanguages disc =
        vfs::BootLanguages::Union(DiscLanguages(roots));
    std::set<std::string> available = disc.All();
    if (available.empty())
      available.emplace(vfs::BootLanguages::kRequired);
    {
      std::string joined;
      for (const auto &l : available)
        joined += l + " ";
      REXBD_INFO("Installer: languages available on discs: {}", joined);
    }

    Selected chosen = Resolve(selection);
    if (chosen.text.empty() && chosen.voice.empty()) {
      chosen.text = available;
      chosen.voice = available;
    }
    {
      std::string text_list;
      for (const auto &l : chosen.text)
        text_list += l + " ";
      std::string voice_list;
      for (const auto &l : chosen.voice)
        voice_list += l + " ";
      REXBD_INFO("Installer: text [{}], voice [{}], movies {}", text_list,
              voice_list, chosen.movies ? "yes" : "no");
    }

    const auto manifest = LoadManifest();
    if (manifest.empty()) {
      progress.SetError(I18N::Get().Text("installer.error.manifest_missing"));
      progress.failed.store(true);
      progress.complete.store(true);
      return;
    }

    InstallPlan plan;
    plan.dest = game_data_dest;
    plan.skip_present = repair;
    plan.items.reserve(manifest.size());
    size_t missing = 0;

    for (const auto &path : manifest) {
      if (IsUnsafePath(path)) {
        REXBD_ERROR("Manifest contains unsafe path: {}", path);
        progress.SetError(
            I18N::Get().Fmt("installer.error.manifest_bad", path));
        progress.failed.store(true);
        progress.complete.store(true);
        return;
      }
      if (!Wanted(path, chosen))
        continue;
      DiscEntry entry;
      int disc = -1;
      for (int i = 0; i < kDiscCount; ++i) {
        if (const auto e = roots[i].Find(path)) {
          entry = e;
          disc = i;
          break;
        }
      }
      if (!entry) {
        REXBD_WARN("MISSING: {} (not on any disc)", path);
        ++missing;
      }
      plan.Add(path, entry, disc);
    }

    for (const auto &lang : available) {
      const bool text = chosen.text.count(lang) != 0;
      const bool voice = chosen.voice.count(lang) != 0;
      if (text || voice)
        plan.AddLanguage(roots, lang, text, voice);
    }

    progress.files_total.store(plan.items.size());
    progress.bytes_total.store(plan.total_bytes);

    if (require_complete && missing) {
      progress.SetError(
          I18N::Get().Fmt("installer.error.discs_incomplete", missing));
      progress.failed.store(true);
      progress.complete.store(true);
      return;
    }

    REXBD_INFO("Install plan ({}): {} files, {} bytes to copy",
            repair ? "repair" : "full", plan.items.size(), plan.total_bytes);
    REXBD_INFO("  DVD1: {} files, DVD2: {} files, DVD3: {} files, missing: {}",
            plan.hits_per_disc[0], plan.hits_per_disc[1], plan.hits_per_disc[2],
            missing);

    std::error_code ec;
    fs::create_directories(game_data_dest, ec);

    size_t skipped = 0;
    if (!RunCopyLoop(plan, game_data_dest, progress, skipped)) {
      progress.complete.store(true);
      return;
    }

    vfs::BootLanguages installed = disc;
    installed.Keep(chosen.text, chosen.voice);
    installed.SetMovie(chosen.movies ? disc.Voice()
                                     : std::vector<std::string>());
    if (!FlushBootIni(installed, game_data_dest, progress)) {
      progress.complete.store(true);
      return;
    }

    const auto marker_path = game_data_dest / kInstallMarker;
    if (auto written = rex::platform::WriteHostFile(marker_path, "installed");
        !written) {
      REXBD_ERROR("Failed to write install marker at '{}': {}",
                  marker_path.string(), written.error().message);
      progress.SetError(I18N::Get().Fmt("installer.error.finish_failed",
                                        game_data_dest.string()));
      progress.failed.store(true);
      progress.complete.store(true);
      return;
    }

    RebuildPackIndex(game_data_dest, progress);

    if (repair) {
      REXBD_INFO("Repair complete: {} files already present, {} missing on discs.",
              skipped, missing);
    } else {
      REXBD_INFO("Installation complete ({} files missing - see log).", missing);
    }
    progress.complete.store(true);
  });
}

std::thread Installer::AddLanguagesAsync(
    const std::array<fs::path, kDiscCount> &sources,
    const fs::path &game_data_dest, const InstallSelection &selection,
    InstallProgress &progress) {
  return Guarded(progress, [sources, game_data_dest, selection, &progress]() {
    std::map<fs::path, std::unique_ptr<DiscImage>> images;
    DiscRoots roots{};
    if (!OpenRoots(sources, images, roots, progress) ||
        !CheckReleases(sources, images, kLanguageSourceSectionDigests,
                       progress)) {
      progress.complete.store(true);
      return;
    }

    const Selected chosen = Resolve(selection);

    InstallPlan plan;
    plan.dest = game_data_dest;
    plan.skip_present = true;
    for (const auto &lang : selection.languages) {
      if (lang.text || lang.voice)
        plan.AddLanguage(roots, lang.code, lang.text, lang.voice);
    }
    if (chosen.movies) {
      const auto manifest = LoadManifest();
      if (manifest.empty()) {
        progress.SetError(I18N::Get().Text("installer.error.manifest_missing"));
        progress.failed.store(true);
        progress.complete.store(true);
        return;
      }
      plan.AddMovies(roots, manifest);
    }

    const auto archives = SharedArchives(roots);
    progress.files_total.store(plan.items.size() + archives.size());
    progress.bytes_total.store(plan.total_bytes);

    std::string joined;
    for (const auto &lang : selection.languages) {
      if (!lang.text && !lang.voice)
        continue;
      if (!joined.empty())
        joined += ' ';
      joined += lang.code;
      if (!lang.voice)
        joined += "(text)";
      else if (!lang.text)
        joined += "(voice)";
    }
    if (chosen.movies) {
      if (!joined.empty())
        joined += ' ';
      joined += "movies";
    }
    REXBD_INFO("Language install plan: {} ({} files, {} bytes to copy)", joined,
            plan.items.size(), plan.total_bytes);

    size_t skipped = 0;
    if (!RunCopyLoop(plan, game_data_dest, progress, skipped)) {
      progress.complete.store(true);
      return;
    }

    // Text the install holds whole is not copied again. A selected
    // language whose voice is installed without its voice archive gets one.
    const vfs::Paths paths(game_data_dest, {});
    const std::set<std::string> held = vfs::BootLanguages::BootRecords(paths);
    const vfs::BootLanguages before =
        vfs::BootLanguages::FromFile(game_data_dest / "bd_boot.ini");
    std::vector<LanguageChoice> shared;
    for (const LanguageChoice &lang : selection.languages) {
      const auto files = vfs::BootLanguages::Files(lang.code);
      std::error_code ec;
      shared.push_back(
          {.code = lang.code,
           .text = lang.text && !vfs::BootLanguages::HasCompleteText(
                                    paths, held, lang.code),
           .voice = lang.voice ||
                    (before.HasVoice(lang.code) &&
                     !fs::exists(game_data_dest / files.voiceArchive, ec))});
    }
    if (!CopySharedRecords(archives, shared, game_data_dest, progress)) {
      progress.complete.store(true);
      return;
    }

    const std::set<std::string> records = vfs::BootLanguages::BootRecords(paths);
    for (const std::string &code : chosen.text) {
      if (vfs::BootLanguages::HasCompleteText(paths, records, code))
        continue;
      REXBD_ERROR("Language {} text is incomplete after the copy. bd_boot.ini "
                  "is left as it was.",
                  rex::string::utf8_upper_ascii(code));
      progress.SetError(I18N::Get().Fmt(
          "installer.error.copy_failed",
          rex::string::PathToUTF8(
              vfs::BootLanguages::Files(code).textArchive)));
      progress.failed.store(true);
      progress.complete.store(true);
      return;
    }

    vfs::BootLanguages installed =
        vfs::BootLanguages::FromFile(game_data_dest / "bd_boot.ini");
    const vfs::BootLanguages disc =
        vfs::BootLanguages::Union(DiscLanguages(roots));
    vfs::BootLanguages picked = disc;
    picked.Keep(chosen.text, chosen.voice);
    installed.Add(picked, chosen.Codes());
    if (chosen.movies)
      installed.SetMovie(disc.Voice());
    if (!FlushBootIni(installed, game_data_dest, progress)) {
      progress.complete.store(true);
      return;
    }

    RebuildPackIndex(game_data_dest, progress);

    REXBD_INFO("Language install complete: {}", joined);
    progress.complete.store(true);
  });
}

std::thread Installer::RemoveLanguageAsync(const fs::path &game_data_dest,
                                           const std::string &lang,
                                           InstallProgress &progress) {
  return Guarded(progress, [game_data_dest, lang, &progress]() {
    const auto files = vfs::BootLanguages::Files(lang);
    const std::array<fs::path, 5> targets = {
        game_data_dest / files.pack, game_data_dest / files.memory,
        game_data_dest / files.stream, game_data_dest / files.textArchive,
        game_data_dest / files.voiceArchive};

    progress.files_total.store(targets.size());

    for (const auto &target : targets) {
      progress.SetCurrentFile(target.filename().string());

      std::error_code probe;
      std::error_code ec;
      if (fs::is_directory(target, probe))
        fs::remove_all(target, ec);
      else
        fs::remove(target, ec);

      if (ec) {
        REXBD_ERROR("Failed to delete '{}': {}", target.string(), ec.message());
        progress.SetError(ec.message());
        progress.failed.store(true);
        progress.complete.store(true);
        return;
      }
      progress.files_done.fetch_add(1);
    }

    vfs::BootLanguages installed =
        vfs::BootLanguages::FromFile(game_data_dest / "bd_boot.ini");
    installed.Remove(lang);
    if (!FlushBootIni(installed, game_data_dest, progress)) {
      progress.complete.store(true);
      return;
    }

    RebuildPackIndex(game_data_dest, progress);

    REXBD_INFO("Language removal complete: {}", lang);
    progress.complete.store(true);
  });
}

} // namespace bd::installer
