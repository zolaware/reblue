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
#include "core/settings_migration.h"
#include "installer/disc_install.h"
#include "vfs/vfs.h"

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

SetupExit Fail(std::string_view text, SetupExit code = SetupExit::kFailed) {
  REXBD_ERROR("{}", text);
  WriteLine(stderr, text);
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

// Every language the discs carry, text and voice where each has them, the way
// the wizard selects a full install.
std::optional<InstallSelection>
SelectAll(const std::array<fs::path, kDiscCount> &discs) {
  std::vector<vfs::BootLanguages> found;
  for (int i = 0; i < kDiscCount; ++i) {
    const std::unique_ptr<DiscImage> image = DiscImage::Open(discs[i]);
    const auto *root = image ? image->Root(i + 1) : nullptr;
    const auto refusal =
        root ? image->ReleaseRefusal(i + 1, kGameInstallSectionDigests)
             : std::nullopt;
    if (!root || refusal) {
      Fail(refusal && !refusal->empty()
               ? *refusal
               : i18n::Fmt("installer.error.open_source",
                           rex::string::PathToUTF8(discs[i].filename()), i + 1));
      return std::nullopt;
    }
    found.push_back(vfs::BootLanguages::FromDisc(image->container(), *root));
  }
  const vfs::BootLanguages languages = vfs::BootLanguages::Union(found);
  InstallSelection selection;
  for (const auto &code : languages.All())
    selection.languages.push_back(
        {code, languages.HasText(code), languages.HasVoice(code)});
  return selection;
}

SetupExit InstallDiscs(const std::array<fs::path, kDiscCount> &discs,
                       const fs::path &game, bool repair,
                       const InstallSelection &selection, f64 share,
                       ProgressOut &out) {
  InstallProgress progress;
  std::thread worker;
  try {
    worker = Installer::RunAsync(discs, game, repair, selection, progress,
                                 /*require_complete=*/true);
  } catch (const std::system_error &e) {
    return Fail(i18n::Fmt("installer.error.spawn", e.what()));
  }

  const std::string working =
      i18n::Text(repair ? "installer.progress.repairing"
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
               file.empty() ? working
                            : i18n::Fmt("installer.progress.current", file));
    std::this_thread::sleep_for(kPollInterval);
  }
  worker.join();

  if (progress.canceled.load())
    return Fail(i18n::Text("installer.setup.stopped"));
  if (progress.failed.load())
    return Fail(i18n::Fmt("installer.done.failed", progress.GetError()));
  out.Report(share, i18n::Text("installer.done.complete"));
  return SetupExit::kOk;
}

} // namespace

std::optional<HeadlessSetup::Request>
HeadlessSetup::Request::FromCommandLine(const rex::CLIArgList &args) {
  const auto bad = [](const std::string &why) {
    Fail(why, SetupExit::kBadArguments);
    return std::optional<Request>();
  };
  if (!args.Has("prepare-content"))
    return bad(i18n::Text("installer.setup.needs_prepare"));
  if (args.Has("repair"))
    return bad(i18n::Text("installer.setup.repair_conflict"));
  if (!args.GetPositionals().empty())
    return bad(i18n::Fmt("installer.setup.unexpected_argument",
                         args.GetPositionals().front()));

  Request request;
  for (const rex::CLIOption &option : args.GetOptions()) {
    const std::string_view name = option.name;
    if (!IsSetupOption(name))
      continue;
    if (name == "prepare-content") {
      if (option.value)
        return bad(i18n::Text("installer.setup.prepare_value"));
      continue;
    }
    if (!option.value || option.value->empty())
      return bad(i18n::Fmt("installer.setup.needs_path", name));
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
      return bad(i18n::Fmt("installer.setup.repeated", name));
    *slot = path;
  }
  if (request.install_dir.empty())
    return bad(i18n::Text("installer.setup.needs_install_dir"));
  return request;
}

bool HeadlessSetup::IsRequested(const rex::CLIArgList &args) {
  return std::ranges::any_of(kActions, [&args](const rex::CLIAction &action) {
    return args.Has(action.name);
  });
}

SetupExit HeadlessSetup::Run(const rex::CLIArgList &args) {
  i18n::SyncLocale();
  const std::optional<Request> request = Request::FromCommandLine(args);
  return request ? Run(*request) : SetupExit::kBadArguments;
}

SetupExit HeadlessSetup::Run(const Request &request) {
  i18n::SyncLocale();

  std::error_code ec;
  const fs::path install = fs::absolute(request.install_dir, ec);
  if (ec)
    return Fail(i18n::Fmt("installer.setup.bad_install_dir",
                          rex::string::PathToUTF8(request.install_dir),
                          ec.message()));
  const fs::path game = install / "game";
  const fs::path content_file = game / kContentFile;
  REXBD_INFO("Setting up '{}'", rex::string::PathToUTF8(game));

  const bool owned = fs::is_regular_file(content_file, ec);
  if (!owned && fs::exists(game, ec) && !IsUnclaimed(game))
    return Fail(i18n::Fmt("installer.setup.not_ours",
                          rex::string::PathToUTF8(game)));
  const std::string version = owned ? ContentVersion(content_file) : "";
  const bool set_up = owned && version == kContentVersion &&
                      fs::is_regular_file(game / kInstallMarker, ec);

  if (!set_up) {
    for (int i = 0; i < kDiscCount; ++i) {
      if (request.discs[i].empty())
        return Fail(i18n::Fmt("installer.setup.needs_disc", kDiscOptions[i]),
                    SetupExit::kBadArguments);
    }
  }

  std::vector<Pack> packs;
  for (const fs::path &file : request.dlc) {
    // RecompLauncher passes the same packs on every run, and one may be gone
    // by the time a finished install runs setup again.
    if (set_up && !fs::exists(file, ec)) {
      REXBD_INFO("Skipping missing DLC package '{}'",
                 rex::string::PathToUTF8(file));
      continue;
    }
    const vfs::DLCValidation validation = vfs::DLCCatalog::Validate(file);
    if (!validation.ok)
      return Fail(i18n::Fmt("installer.setup.dlc_invalid",
                            rex::string::PathToUTF8(file), validation.error));
    packs.push_back({file, validation.display_name});
  }

  ProgressOut out;
  const f64 share = set_up || packs.empty() ? 1.0 : kDiscBarShareBeforeDLC;
  if (set_up) {
    out.Report(1.0, i18n::Text("installer.setup.already_set_up"));
  } else {
    const std::optional<InstallSelection> selection = SelectAll(request.discs);
    if (!selection)
      return SetupExit::kFailed;
    // An older version's marker would make an interrupted upgrade read as set
    // up. It is the only file setup ever removes.
    if (owned && version != kContentVersion) {
      fs::remove(game / kInstallMarker, ec);
      if (ec) {
        REXBD_ERROR("{}", ec.message());
        return Fail(i18n::Fmt("installer.error.finish_failed",
                              rex::string::PathToUTF8(game)));
      }
    }
    if (auto written =
            rex::platform::WriteHostFile(content_file, kContentVersion);
        !written) {
      REXBD_ERROR("{}", written.error().message);
      return Fail(i18n::Fmt("installer.error.finish_failed",
                            rex::string::PathToUTF8(game)));
    }
    if (const SetupExit code = InstallDiscs(request.discs, game, owned,
                                            *selection, share, out);
        code != SetupExit::kOk)
      return code;
  }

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
      return Fail(i18n::Fmt("installer.dlc.install_failed", pack.name));
    out.Report(done, i18n::Fmt("installer.dlc.added", pack.name));
  }

  const fs::path config =
      ProfileRootFor(install, cvars::Get().profile.Get()) / kConfigFileName;
  if (const bool present = fs::exists(config, ec); !present && !ec) {
    if (auto written = SettingsMigration::WriteNewFile(config); !written) {
      REXBD_ERROR("{}", written.error().message);
      return Fail(i18n::Fmt("installer.error.finish_failed",
                            rex::string::PathToUTF8(config.parent_path())));
    }
  }
  if (share < 1.0)
    out.Report(1.0, i18n::Text("installer.done.complete"));
  return SetupExit::kOk;
}

} // namespace bd::installer
