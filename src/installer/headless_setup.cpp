/**
 * @file    installer/headless_setup.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "installer/headless_setup.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <format>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>

#include <rex/app/app.h>
#include <rex/platform/file.h>
#include <rex/string/text.h>

#include "core/app_root.h"
#include "core/cvar_table.h"
#include "core/i18n.h"
#include "core/logging.h"
#include "core/program_files.h"
#include "core/settings_migration.h"
#include "engine/engine.h"
#include "installer/disc_install.h"
#include "installer/self_install.h"
#include "vfs/vfs.h"

#include <rex/platform.h>

namespace bd::installer {
namespace {

namespace fs = std::filesystem;

constexpr std::string_view kContentVersion = "reblue-content-v1";
constexpr const char *kContentFile = ".reblue-content";
// What WriteHostFile leaves behind when it is stopped before its rename.
constexpr const char *kContentTempFile = ".reblue-content.tmp";
constexpr std::string_view kDiscOptions[kDiscCount] = {"disc1", "disc2",
                                                       "disc3"};
constexpr auto kPollInterval = std::chrono::milliseconds(250);
constexpr f64 kDiscBarShareBeforeDLC = 0.9;

void WriteLine(std::FILE *stream, std::string_view text) {
  const std::string line = std::string(text) + "\n";
  std::fputs(line.c_str(), stream);
  std::fflush(stream);
}

rex::ExitCode Fail(std::string_view text,
                   rex::ExitCode code = rex::ExitCode::kFailure) {
  REXBD_ERROR("{}", text);
  return code;
}

class ProgressOut {
public:
  void Report(f64 value, std::string_view text) {
    std::string line = std::format("progress {:.3f} {}", value, text);
    if (line == last_)
      return;
    WriteLine(stdout, line);
    last_ = std::move(line);
  }

private:
  std::string last_;
};

struct Pack {
  fs::path file;
  std::string name;
};

bool IsSetupOption(std::string_view name) {
  return std::ranges::find(HeadlessSetup::kActions, name,
                           &rex::CLIAction::name) !=
         HeadlessSetup::kActions.end();
}

std::string ContentVersion(const fs::path &file) {
  const auto bytes = rex::platform::ReadHostFile(file);
  return bytes ? std::string(bytes->begin(), bytes->end()) : std::string();
}

// A folder with nothing in it, or only what an interrupted content file write
// left, was made by setup or is safe to take.
bool IsUnclaimed(const fs::path &game) {
  std::error_code ec;
  if (!fs::is_directory(game, ec))
    return false;
  fs::directory_iterator it(game, ec);
  for (const fs::directory_iterator end; !ec && it != end; it.increment(ec)) {
    if (it->path().filename() != kContentTempFile)
      return false;
  }
  return !ec;
}

bool InCatalog(const vfs::DLCCatalog &catalog, std::string_view name) {
  for (size_t i = 0; i < catalog.Count(); ++i) {
    if (catalog.At(i).display_name == name)
      return true;
  }
  return false;
}

using DiscImages = std::array<std::unique_ptr<DiscImage>, kDiscCount>;

// Nothing after a refusal, which it reports.
std::optional<DiscImages>
OpenDiscs(const std::array<fs::path, kDiscCount> &discs, DiscSet &set) {
  DiscImages images;
  for (int i = 0; i < kDiscCount; ++i) {
    images[i] = DiscImage::Open(discs[i]);
    const bool found = images[i] && images[i]->Root(i + 1);
    const auto refusal = found ? set.Add(*images[i], i + 1) : std::nullopt;
    if (!found || refusal) {
      Fail(refusal && !refusal->empty()
               ? *refusal
               : I18N::Get().Fmt("installer.error.open_source",
                                 rex::string::PathToUTF8(discs[i].filename()),
                                 i + 1));
      return std::nullopt;
    }
  }
  return images;
}

// Every language the discs carry, text and voice where each has them, the way
// the wizard selects a full install.
std::optional<InstallSelection>
SelectAll(const std::array<fs::path, kDiscCount> &discs) {
  DiscSet set(kGameInstallSectionDigests);
  const std::optional<DiscImages> images = OpenDiscs(discs, set);
  if (!images)
    return std::nullopt;
  std::vector<vfs::BootLanguages> found;
  for (int i = 0; i < kDiscCount; ++i) {
    const DiscImage &image = *(*images)[i];
    found.push_back(
        vfs::BootLanguages::FromDisc(image.container(), *image.Root(i + 1)));
  }
  const vfs::BootLanguages languages = vfs::BootLanguages::Union(found);
  InstallSelection selection;
  for (const auto &code : languages.All())
    selection.languages.push_back(
        {code, languages.HasText(code), languages.HasVoice(code)});
  return selection;
}

rex::ExitCode InstallDiscs(const std::array<fs::path, kDiscCount> &discs,
                           const fs::path &game, bool repair,
                           const InstallSelection &selection, f64 share,
                           std::string_view done_key, ProgressOut &out) {
  InstallProgress progress;
  std::thread worker;
  try {
    worker = Installer::RunAsync(discs, game, repair, selection, progress,
                                 /*require_complete=*/true);
  } catch (const std::system_error &e) {
    return Fail(I18N::Get().Fmt("installer.error.spawn", e.what()));
  }

  const std::string working =
      I18N::Get().Text(repair ? "installer.progress.repairing"
                              : "installer.progress.installing");
  while (!progress.complete.load()) {
    if (rex::app::IsShutdownRequested())
      progress.canceled.store(true);
    const size_t total = progress.bytes_total.load();
    const f64 fraction =
        total == 0 ? 0.0
                   : static_cast<f64>(progress.bytes_done.load()) /
                         static_cast<f64>(total);
    const std::string file = progress.GetCurrentFile();
    out.Report(fraction * share,
               file.empty()
                   ? working
                   : I18N::Get().Fmt("installer.progress.current", file));
    std::this_thread::sleep_for(kPollInterval);
  }
  worker.join();

  if (progress.canceled.load())
    return Fail(I18N::Get().Text("installer.setup.stopped"));
  if (progress.failed.load())
    return Fail(I18N::Get().Fmt("installer.done.failed", progress.GetError()));
  out.Report(share, I18N::Get().Text(done_key));
  return rex::ExitCode::kSuccess;
}

rex::ExitCode NeedsDiscs(const std::array<fs::path, kDiscCount> &discs,
                         std::string_view action) {
  for (int i = 0; i < kDiscCount; ++i) {
    if (discs[i].empty())
      return Fail(I18N::Get().Fmt("installer.setup.needs_disc", kDiscOptions[i],
                                  action),
                  rex::ExitCode::kUsage);
  }
  return rex::ExitCode::kSuccess;
}

// Nothing when a package is unusable. RecompLauncher passes the same packs on
// every run, and one may be gone after the first. skip_missing passes over it.
std::optional<std::vector<Pack>> CheckPacks(const std::vector<fs::path> &dlc,
                                            bool skip_missing) {
  std::vector<Pack> packs;
  std::error_code ec;
  for (const fs::path &file : dlc) {
    if (skip_missing && !fs::exists(file, ec)) {
      REXBD_INFO("Skipping missing DLC package '{}'",
                 rex::string::PathToUTF8(file));
      continue;
    }
    const vfs::DLCValidation validation = vfs::DLCCatalog::Validate(file);
    if (!validation.ok) {
      Fail(I18N::Get().Fmt("installer.setup.dlc_invalid",
                           rex::string::PathToUTF8(file), validation.error));
      return std::nullopt;
    }
    packs.push_back({file, validation.display_name});
  }
  return packs;
}

// Removes an older version's marker first, to prevent an interrupted upgrade
// reading as set up. The marker is the only file setup ever removes.
bool StampContentVersion(const fs::path &game, bool owned,
                         std::string_view version) {
  std::error_code ec;
  if (owned && version != kContentVersion) {
    fs::remove(game / kInstallMarker, ec);
    if (ec) {
      REXBD_ERROR("{}", ec.message());
      Fail(I18N::Get().Fmt("installer.error.finish_failed",
                           rex::string::PathToUTF8(game)));
      return false;
    }
  }
  if (auto written =
          rex::platform::WriteHostFile(game / kContentFile, kContentVersion);
      !written) {
    REXBD_ERROR("{}", written.error().message);
    Fail(I18N::Get().Fmt("installer.error.finish_failed",
                         rex::string::PathToUTF8(game)));
    return false;
  }
  return true;
}

rex::ExitCode FinishSetup(const fs::path &install, const fs::path &game,
                          const std::vector<Pack> &packs, f64 share,
                          std::string_view done_key, ProgressOut &out) {
  auto &catalog = vfs::VFS::Get().DLC();
  catalog.Init(vfs::Paths(game, {}).DLC());
  catalog.Reload();
  for (size_t i = 0; i < packs.size(); ++i) {
    const Pack &pack = packs[i];
    const f64 done = share + (1.0 - share) * static_cast<f64>(i + 1) /
                                 static_cast<f64>(packs.size());
    if (InCatalog(catalog, pack.name)) {
      REXBD_INFO("DLC '{}' is already installed", pack.name);
      continue;
    }
    if (!catalog.Install(pack.file))
      return Fail(I18N::Get().Fmt("installer.dlc.install_failed", pack.name));
    out.Report(done, I18N::Get().Fmt("installer.dlc.added", pack.name));
  }

  std::error_code ec;
  const fs::path config =
      vfs::Paths::FromInstall(install, cvars::Get().profile.Get()).Profile() /
      kConfigFileName;
  if (const bool present = fs::exists(config, ec); !present && !ec) {
    if (auto written = SettingsMigration::WriteNewFile(config); !written) {
      REXBD_ERROR("{}", written.error().message);
      return Fail(
          I18N::Get().Fmt("installer.error.finish_failed",
                          rex::string::PathToUTF8(config.parent_path())));
    }
  }
  if (share < 1.0)
    out.Report(1.0, I18N::Get().Text(done_key));
  return rex::ExitCode::kSuccess;
}

std::array<std::string, kDiscCount>
Fingerprints(const std::array<fs::path, kDiscCount> &discs) {
  std::array<std::string, kDiscCount> out;
  for (int i = 0; i < kDiscCount; ++i) {
    if (const std::unique_ptr<DiscImage> image = DiscImage::Open(discs[i]))
      out[i] = image->Fingerprint(i + 1);
  }
  return out;
}

// Removes a trailing separator, to make two spellings of one folder compare
// equal.
fs::path Trimmed(const fs::path &path) {
  fs::path out = path.lexically_normal();
  if (out.has_relative_path() && !out.has_filename())
    out = out.parent_path();
  return out;
}

// True for the folder itself too.
bool IsWithin(const fs::path &path, const fs::path &folder) {
  const fs::path rel = path.lexically_relative(folder);
  return !rel.empty() && *rel.begin() != "..";
}

// Matches the first part of a program file's path, the D3D12 folder included.
bool IsProgramEntry(const fs::path &name) {
  return std::ranges::any_of(kProgramFiles, [&name](const char *file) {
    return *fs::path(file).begin() == name;
  });
}

u64 TreeSize(const fs::path &entry) {
  std::error_code ec;
  const fs::file_status status = fs::symlink_status(entry, ec);
  if (ec || fs::is_symlink(status))
    return 0;
  if (!fs::is_directory(status)) {
    const auto size = fs::file_size(entry, ec);
    return ec ? 0 : static_cast<u64>(size);
  }
  u64 total = 0;
  for (fs::recursive_directory_iterator it(entry, ec);
       !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
    std::error_code item;
    if (it->is_symlink(item) || !it->is_regular_file(item))
      continue;
    const auto size = it->file_size(item);
    if (!item)
      total += static_cast<u64>(size);
  }
  return total;
}

#if REX_PLATFORM_WIN32
u64 ProgramSize(const fs::path &folder) {
  u64 total = 0;
  for (const char *file : kProgramFiles)
    total += TreeSize(folder / file);
  return total;
}
#endif

// Moves the top level entries of an install into an empty folder, by rename
// when both sit on one volume and by copy otherwise.
class InstallMove {
public:
  InstallMove(fs::path source, fs::path dest, std::vector<fs::path> entries,
              bool created_dest)
      : source_(std::move(source)), dest_(std::move(dest)),
        entries_(std::move(entries)), created_dest_(created_dest) {}

  // All or nothing. A failed rename puts back the entries that moved.
  bool Rename() {
    for (const fs::path &entry : entries_) {
      std::error_code ec;
      fs::rename(entry, dest_ / entry.filename(), ec);
      if (ec) {
        REXBD_INFO("Cannot rename '{}' ({}), copying instead",
                   rex::string::PathToUTF8(entry), ec.message());
        PutBack();
        return false;
      }
      ++renamed_;
    }
    return true;
  }

  // Copies every entry and checks each copied file's size against its
  // source. The source stays as it was.
  bool Copy(u64 total, ProgressOut &out) {
    copied_ = true;
    u64 done = 0;
    for (const fs::path &entry : entries_) {
      if (!CopyEntry(entry, dest_ / entry.filename(), total, done, out))
        return false;
    }
    return true;
  }

  // Puts the source back as it was and empties the destination. The
  // destination held nothing before the move.
  void Undo() {
    PutBack();
    std::vector<fs::path> written;
    std::error_code ec;
    fs::directory_iterator it(dest_, ec);
    for (const fs::directory_iterator end; !ec && it != end; it.increment(ec))
      written.push_back(it->path());
    for (const fs::path &path : written) {
      std::error_code removed;
      fs::remove_all(path, removed);
    }
    if (created_dest_)
      fs::remove(dest_, ec);
  }

  // False when part of the source could not be removed.
  bool RemoveSource() {
    bool clean = true;
    if (copied_) {
      for (const fs::path &entry : entries_) {
        std::error_code ec;
        fs::remove_all(entry, ec);
        if (ec) {
          REXBD_WARN("Cannot remove '{}', {}", rex::string::PathToUTF8(entry),
                     ec.message());
          clean = false;
        }
      }
    }
    // Only an emptied folder goes. One that holds the record or the running
    // program stays.
    std::error_code ec;
    fs::remove(source_, ec);
    return clean;
  }

private:
  // Renames back the entries that moved. The destination folder stays for the
  // copy that follows a failed rename.
  void PutBack() {
    for (size_t i = renamed_; i-- > 0;) {
      std::error_code ec;
      fs::rename(dest_ / entries_[i].filename(), entries_[i], ec);
      if (ec)
        REXBD_ERROR("Cannot put '{}' back, {}",
                    rex::string::PathToUTF8(entries_[i]), ec.message());
    }
    renamed_ = 0;
  }

  bool CopyEntry(const fs::path &from, const fs::path &to, u64 total,
                 u64 &done, ProgressOut &out) {
    if (rex::app::IsShutdownRequested()) {
      Fail(I18N::Get().Fmt("installer.setup.move_stopped",
                           rex::string::PathToUTF8(source_)));
      return false;
    }
    std::error_code ec;
    const fs::file_status status = fs::symlink_status(from, ec);
    if (!ec && fs::is_symlink(status)) {
      fs::copy_symlink(from, to, ec);
    } else if (!ec && fs::is_directory(status)) {
      fs::create_directory(to, ec);
      std::vector<fs::path> children;
      if (!ec) {
        fs::directory_iterator it(from, ec);
        for (const fs::directory_iterator end; !ec && it != end;
             it.increment(ec))
          children.push_back(it->path());
      }
      if (!ec) {
        for (const fs::path &child : children) {
          if (!CopyEntry(child, to / child.filename(), total, done, out))
            return false;
        }
        return true;
      }
    } else if (!ec) {
      out.Report(
          total == 0 ? 0.0 : static_cast<f64>(done) / static_cast<f64>(total),
          I18N::Get().Fmt(
              "installer.setup.copying",
              rex::string::PathToUTF8(from.lexically_relative(source_))));
      fs::copy_file(from, to, ec);
      const auto size = ec ? 0 : fs::file_size(from, ec);
      if (!ec && fs::file_size(to, ec) != size && !ec)
        ec = std::make_error_code(std::errc::io_error);
      done += static_cast<u64>(size);
    }
    if (!ec)
      return true;
    REXBD_ERROR("Cannot copy '{}' to '{}', {}", rex::string::PathToUTF8(from),
                rex::string::PathToUTF8(to), ec.message());
    Fail(I18N::Get().Fmt("installer.setup.move_copy_failed",
                         rex::string::PathToUTF8(from),
                         rex::string::PathToUTF8(source_)));
    return false;
  }

  fs::path source_;
  fs::path dest_;
  std::vector<fs::path> entries_;
  bool created_dest_ = false;
  size_t renamed_ = 0;
  bool copied_ = false;
};

} // namespace

std::optional<HeadlessSetup::Request>
HeadlessSetup::Request::FromCommandLine(const rex::CLIActionHit &hit,
                                        const rex::CLIArgList &args) {
  const auto bad = [](const std::string &why) {
    Fail(why, rex::ExitCode::kUsage);
    return std::optional<Request>();
  };
  if (hit.option.value)
    return bad(
        I18N::Get().Fmt("installer.setup.action_value", hit.action.name));
  if (args.Has("repair"))
    return bad(
        I18N::Get().Fmt("installer.setup.repair_conflict", hit.action.name));
  if (!args.GetPositionals().empty())
    return bad(I18N::Get().Fmt("installer.setup.unexpected_argument",
                               args.GetPositionals().front()));

  Request request;
  for (const rex::CLIOption &option : args.GetOptions()) {
    const std::string_view name = option.name;
    if (!IsSetupOption(name) || name == hit.action.name)
      continue;
    if (hit.action.name == kMoveInstallAction.name && name != "install-dir")
      return bad(I18N::Get().Fmt("installer.setup.not_for_action", name,
                                 hit.action.name));
    if (!option.value || option.value->empty())
      return bad(I18N::Get().Fmt("installer.setup.needs_path", name));
    const fs::path path = rex::string::to_path(*option.value);
    if (name == "dlc") {
      request.dlc.push_back(path);
      continue;
    }
    fs::path *slot = &request.install_dir;
    if (const auto *disc = std::ranges::find(kDiscOptions, name);
        disc != std::end(kDiscOptions))
      slot = &request.discs[static_cast<size_t>(
          disc - std::begin(kDiscOptions))];
    if (!slot->empty())
      return bad(I18N::Get().Fmt("installer.setup.repeated", name));
    *slot = path;
  }
  return request;
}

rex::ExitCode HeadlessSetup::Run(const rex::CLIActionHit &hit,
                                 const rex::CLIArgList &args) {
  engine::GameText::Get().SyncLocale();
  const std::optional<Request> request = Request::FromCommandLine(hit, args);
  if (!request)
    return rex::ExitCode::kUsage;
  if (hit.action.name == kRepairInstallAction.name)
    return Repair(*request);
  if (hit.action.name == kMoveInstallAction.name)
    return Move(*request);
  return Run(*request);
}

rex::ExitCode HeadlessSetup::Run(const Request &request) {
  engine::GameText::Get().SyncLocale();
  if (request.install_dir.empty())
    return Fail(I18N::Get().Text("installer.setup.needs_install_dir"),
                rex::ExitCode::kUsage);

  std::error_code ec;
  const fs::path install = fs::absolute(request.install_dir, ec);
  if (ec)
    return Fail(I18N::Get().Fmt("installer.setup.bad_install_dir",
                                rex::string::PathToUTF8(request.install_dir),
                                ec.message()));
  const fs::path game = vfs::Paths::FromInstall(install).Game();
  const fs::path content_file = game / kContentFile;
  REXBD_INFO("Setting up '{}'", rex::string::PathToUTF8(game));

  const bool owned = fs::is_regular_file(content_file, ec);
  if (!owned && fs::exists(game, ec) && !IsUnclaimed(game))
    return Fail(I18N::Get().Fmt("installer.setup.not_ours",
                                rex::string::PathToUTF8(game)));
  const std::string version = owned ? ContentVersion(content_file) : "";
  const bool set_up = owned && version == kContentVersion &&
                      fs::is_regular_file(game / kInstallMarker, ec);

  if (!set_up) {
    if (const rex::ExitCode code =
            NeedsDiscs(request.discs, kInstallAction.name);
        code != rex::ExitCode::kSuccess)
      return code;
  }

  const std::optional<std::vector<Pack>> packs =
      CheckPacks(request.dlc, set_up);
  if (!packs)
    return rex::ExitCode::kFailure;

  ProgressOut out;
  const f64 share = set_up || packs->empty() ? 1.0 : kDiscBarShareBeforeDLC;
  constexpr std::string_view kDone = "installer.done.complete";
  if (set_up) {
    out.Report(1.0, I18N::Get().Text("installer.setup.already_set_up"));
  } else {
    const std::optional<InstallSelection> selection = SelectAll(request.discs);
    if (!selection)
      return rex::ExitCode::kFailure;
    if (!StampContentVersion(game, owned, version))
      return rex::ExitCode::kFailure;
    if (const rex::ExitCode code =
            InstallDiscs(request.discs, game, owned, *selection, share, kDone,
                         out);
        code != rex::ExitCode::kSuccess)
      return code;
  }
  return FinishSetup(install, game, *packs, share, kDone, out);
}

rex::ExitCode HeadlessSetup::Repair(const Request &request) {
  engine::GameText::Get().SyncLocale();
  if (const rex::ExitCode code =
          NeedsDiscs(request.discs, kRepairInstallAction.name);
      code != rex::ExitCode::kSuccess)
    return code;

  std::optional<InstallConfig> record = InstallConfig::Read();
  std::error_code ec;
  fs::path install;
  if (!request.install_dir.empty()) {
    install = fs::absolute(request.install_dir, ec);
    if (ec)
      return Fail(I18N::Get().Fmt("installer.setup.bad_install_dir",
                                  rex::string::PathToUTF8(request.install_dir),
                                  ec.message()));
  } else if (record) {
    install = record->install_root;
  } else {
    return Fail(I18N::Get().Text("installer.setup.no_record"),
                rex::ExitCode::kUsage);
  }
  const fs::path game = vfs::Paths::FromInstall(install).Game();
  const fs::path content_file = game / kContentFile;
  REXBD_INFO("Repairing '{}'", rex::string::PathToUTF8(game));

  const bool owned = fs::is_regular_file(content_file, ec);
  if (!owned && !fs::is_regular_file(game / kInstallMarker, ec) &&
      !fs::is_regular_file(game / "default.xex", ec))
    return Fail(I18N::Get().Fmt("installer.setup.not_an_install",
                                rex::string::PathToUTF8(install)));

  // A folder the record does not name is compared by its own files.
  const bool recorded =
      record && fs::equivalent(record->install_root, install, ec);
  DiscSet set(kGameInstallSectionDigests);
  set.SetInstall(game, recorded ? record->disc_set : std::nullopt);
  const std::optional<std::vector<Pack>> packs =
      CheckPacks(request.dlc, false);
  if (!packs || !OpenDiscs(request.discs, set))
    return rex::ExitCode::kFailure;
  if (const std::string version = owned ? ContentVersion(content_file) : "";
      owned && version != kContentVersion &&
      !StampContentVersion(game, owned, version))
    return rex::ExitCode::kFailure;

  ProgressOut out;
  const f64 share = packs->empty() ? 1.0 : kDiscBarShareBeforeDLC;
  constexpr std::string_view kDone = "installer.done.repair_complete";
  if (const rex::ExitCode code =
          InstallDiscs(request.discs, game, /*repair=*/true,
                       InstallSelection::FromInstall(game), share, kDone, out);
      code != rex::ExitCode::kSuccess)
    return code;
  if (const rex::ExitCode code =
          FinishSetup(install, game, *packs, share, kDone, out);
      code != rex::ExitCode::kSuccess)
    return code;

  // The record follows the discs this repair used, the way the wizard's repair
  // writes it. A folder the record does not name keeps the record as it was.
  if (recorded) {
    record->iso_fingerprints = Fingerprints(request.discs);
    record->disc_set = set.Identity();
    if (!record->Write())
      REXBD_WARN("Install record write failed after the repair");
  }
  return rex::ExitCode::kSuccess;
}

rex::ExitCode HeadlessSetup::Move(const Request &request) {
  engine::GameText::Get().SyncLocale();
  if (request.install_dir.empty())
    return Fail(I18N::Get().Text("installer.setup.needs_install_dir"),
                rex::ExitCode::kUsage);

  const std::optional<InstallConfig> record = InstallConfig::Read();
  if (!record)
    return Fail(I18N::Get().Text("installer.setup.move_no_record"));
  // Writing the record back would lose what a newer schema added.
  if (record->schema_version != kInstallSchemaVersion)
    return Fail(I18N::Get().Text("installer.setup.move_newer_record"));
  const fs::path source = Trimmed(record->install_root);
  const std::string source_text = rex::string::PathToUTF8(source);
  if (record->Portable())
    return Fail(I18N::Get().Fmt("installer.setup.move_portable", source_text));

  std::error_code ec;
  const fs::path dest = Trimmed(fs::absolute(request.install_dir, ec));
  const fs::path real_dest =
      ec ? fs::path() : Trimmed(fs::weakly_canonical(dest, ec));
  if (ec)
    return Fail(I18N::Get().Fmt("installer.setup.bad_install_dir",
                                rex::string::PathToUTF8(request.install_dir),
                                ec.message()));
  const std::string dest_text = rex::string::PathToUTF8(dest);
  const fs::path real_source = Trimmed(fs::weakly_canonical(source, ec));
  if (ec)
    return Fail(I18N::Get().Fmt("installer.setup.move_read_failed", source_text,
                                ec.message()));
  if (IsWithin(real_dest, real_source))
    return Fail(
        I18N::Get().Fmt("installer.setup.move_inside", dest_text, source_text),
        rex::ExitCode::kUsage);
  const bool dest_exists = fs::exists(dest, ec);
  if (dest_exists && (!fs::is_directory(dest, ec) || !fs::is_empty(dest, ec)))
    return Fail(I18N::Get().Fmt("installer.setup.move_not_empty", dest_text),
                rex::ExitCode::kUsage);

  // The record file and the running program stay where they are.
  const fs::path record_file = record->RecordFile();
  const bool program_here =
      fs::equivalent(rex::platform::GetExecutableFolder(), source, ec);
  bool program_left = false;
  std::vector<fs::path> entries;
  fs::directory_iterator it(source, ec);
  for (const fs::directory_iterator end; !ec && it != end; it.increment(ec)) {
    const fs::path &entry = it->path();
    std::error_code same;
    if (!record_file.empty() && fs::equivalent(entry, record_file, same))
      continue;
    if (program_here && IsProgramEntry(entry.filename())) {
      program_left = true;
      continue;
    }
    entries.push_back(entry);
  }
  if (ec)
    return Fail(I18N::Get().Fmt("installer.setup.move_read_failed", source_text,
                                ec.message()));

  ProgressOut out;
  out.Report(0.0, I18N::Get().Fmt("installer.setup.moving", dest_text));
  REXBD_INFO("Moving '{}' to '{}'", source_text, dest_text);
  fs::create_directories(dest, ec);
  if (ec)
    return Fail(I18N::Get().Fmt("installer.setup.move_create_failed", dest_text,
                                ec.message()));

  InstallMove install_move(source, dest, entries, !dest_exists);
  if (!install_move.Rename()) {
    u64 needed = 0;
    for (const fs::path &entry : entries)
      needed += TreeSize(entry);
#if REX_PLATFORM_WIN32
    if (program_here)
      needed += ProgramSize(source);
#endif
    const fs::space_info space = fs::space(dest, ec);
    if (!ec && space.available < needed) {
      install_move.Undo();
      return Fail(I18N::Get().Fmt("installer.setup.move_space", dest_text,
                                  I18N::Bytes(space.available),
                                  I18N::Bytes(needed)));
    }
    if (!install_move.Copy(needed, out)) {
      install_move.Undo();
      return rex::ExitCode::kFailure;
    }
  }

#if REX_PLATFORM_WIN32
  if (program_here) {
    std::string copy_error;
    if (!CopyProgramTo(dest, copy_error)) {
      install_move.Undo();
      return Fail(I18N::Get().Fmt("installer.setup.move_copy_failed",
                                  copy_error, source_text));
    }
  }
#endif

  InstallConfig moved = *record;
  moved.install_root = dest;
  if (!moved.Write()) {
    install_move.Undo();
    // A failed registry write clears the key. The old record is written back.
    if (!record->Write())
      REXBD_ERROR("Cannot write the install record back for '{}'",
                  source_text);
    return Fail(
        I18N::Get().Fmt("installer.setup.move_record_failed", source_text));
  }

  const bool clean = install_move.RemoveSource();
  out.Report(1.0, I18N::Get().Fmt("installer.setup.moved", dest_text));
  if (!clean)
    REXBD_WARN("{}",
               I18N::Get().Fmt("installer.setup.move_leftover", source_text));
  if (program_left) {
#if REX_PLATFORM_WIN32
    REXBD_WARN("{}", I18N::Get().Fmt("installer.setup.move_program_copied",
                                     source_text));
#else
    REXBD_WARN("{}", I18N::Get().Fmt("installer.setup.move_program_stayed",
                                     source_text));
#endif
  }
  return rex::ExitCode::kSuccess;
}

} // namespace bd::installer
