/**
 * @file    reblue_app.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "reblue_app.h"

#include <chrono>
#include <filesystem>
#include <format>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <imgui.h>

#include <rex/path_settings.h>
#include <rex/platform/perf.h>
#include <rex/app/app.h>
#include <rex/exit_code.h>
#include <rex/title.h>
#include <rex/filesystem/file_system.h>
#include <rex/logging/log_category.h>
#include <rex/logging/logger.h>
#include <rex/result.h>
#include <rex/settings_registry.h>
#include <rex/platform/file.h>
#include <rex/platform/process.h>
#include <rex/input_keys.h>
#include <rex/kernel/kernel_settings.h>
#include <rex/kernel/title_exit.h>
#include <rex/kernel/title_paths.h>
#include <rex/kernel/title_runtime.h>
#include <rex/ui/ui_system.h>
#include <rex/version.h>
#include <rex/xam/language.h>

#include <rex/string/text.h>

#include "audio/audio.h"
#include "core/app_root.h"
#include "core/build_info.h"
#include "core/cvar_table.h"
#include "core/i18n.h"
#include "core/logging.h"
#include "core/settings.h"
#include "core/settings_migration.h"
#include "engine/engine.h"
#include "generated/reblue_init.h"
#include "gpu/gpu.h"
#include "installer/installer.h"
#include "platform/platform.h"
#include "vfs/vfs.h"
#include "core/memory_helpers.h"

namespace {

// The profile dir IS user_data_root. Saves sit in a sibling subtree of
// achievements/ and any XAM content, so there is no content manager contention.
std::filesystem::path
ResolveSavesRoot(const std::filesystem::path &profile_root) {
  const auto &override_path = bd::cvars::Get().saves_path.Get();
  if (!override_path.empty())
    return std::filesystem::path(override_path);
  return profile_root / "saves";
}

constexpr u64 kLogDirBudget = u64(50) << 20;

constexpr bool kOfficialBuild = REBLUE_OFFICIAL_BUILD != 0;

// Created if absent so PSO capture can write into it.
std::filesystem::path ResolveCacheRoot() {
  std::filesystem::path root = bd::CacheRootFor(bd::AppRootFolder());
  std::error_code ec;
  std::filesystem::create_directories(root, ec);
  return root;
}

struct EarlyInstallInfo {
  std::filesystem::path root;
  std::filesystem::path game_root;
};

// Resolve the install without the wizard: --game_data_root's parent if set, else
// a schema-matched install record. nullopt on a fresh, unregistered install
// (the installer wires the profile later, then restarts into it).
std::optional<EarlyInstallInfo>
EarlyInstall(const std::filesystem::path &game_data_root) {
  if (!game_data_root.empty())
    return EarlyInstallInfo{
        .root = std::filesystem::absolute(game_data_root).parent_path(),
        .game_root = {}};
  if (auto cfg = bd::installer::InstallConfig::Read())
    if (cfg->schema_version == bd::installer::kInstallSchemaVersion)
      return EarlyInstallInfo{.root = cfg->install_root,
                              .game_root = cfg->game_data_path()};
  return std::nullopt;
}

// BD reads XCONFIG_USER_LANGUAGE once at boot. bd.language is a code from the
// install's own bd_boot.ini Language Set, or 'auto' to follow the host display
// language. Returns 0 through unknown_code when the code names no language.
u32 ResolveUserLanguage(std::string code, bool &autodetect,
                        std::string &unknown_code) {
  code = rex::string::utf8_lower_ascii(code);
  autodetect = code.empty() || code == "auto";
  u32 lang = autodetect ? bd::platform::DetectOsXLanguage()
                        : bd::platform::XLanguageFromCode(code);
  if (!autodetect && lang == 0) {
    unknown_code = code;
    lang = 1;
  }
  if (lang < 1 || lang > 10)
    lang = 1;
  return lang;
}

template <typename T>
std::unique_ptr<rex::ui::IDialog> CreateOverlay(rex::ui::IUISystem &ui) {
  return std::make_unique<T>(ui);
}

constexpr rex::ui::OverlayConfig kReblueOverlays[] = {
    {"fade", rex::KeyChord{}, CreateOverlay<bd::ui::FadeOverlay>},
    {"pause", rex::KeyChord{}, CreateOverlay<bd::ui::PauseOverlay>},
    {"perf", rex::KeyChord{}, CreateOverlay<bd::ui::PerfOverlay>},
    {bd::ui::DevPanel::kName, rex::KeyChord{}, CreateOverlay<bd::ui::DevPanel>},
};

} // namespace

ReblueApp::ReblueApp() : rex::app::TitleApp("reblue", GetRecompiledModule()) {}

ReblueApp::~ReblueApp() = default;

rex::AppSysRequirements ReblueApp::GetRequirements() const {
  // reblue renders natively, so it names no graphics family and no Xenos
  // provider loads.
  return {.graphics_family = rex::GraphicsFamily::kNone, .audio = true, .input = true, .ui = true};
}

rex::Result<i32> ReblueApp::OnToolAction(const rex::CLIActionHit &hit) {
#ifdef REBLUE_BUILD_INSTALLER
  return static_cast<i32>(
      bd::installer::HeadlessSetup::Run(hit, GetCommandLine()));
#else
  return rex::app::TitleApp::OnToolAction(hit);
#endif
}

// Runs once every provider is connected and the config file, the environment
// and the command line are applied, so every setting reads its final value
// here.
rex::Result<void> ReblueApp::OnInit() {
  if (!location_warning_.empty())
    GetUI().ShowMessage(rex::MessageType::kWarning, "re:Blue",
                        location_warning_);
  bd::platform::Systems::Get().Init();
  bd::engine::Bindings::Get().Init(GetInput());
  bd::engine::Bindings::Get().Register();
  bd::SettingsMigration::Apply();
  bd::engine::Bindings::Get().ReportParseErrors();
  bd::engine::GameOptions::Get().Init();
  bd::engine::SettingsInit();

  bd::engine::Achievements::Get().Init();
  bd::engine::LuaMods::Get().Init();
  bd::engine::GameTables::Get().Init();
  bd::engine::Player::Init();
  bd::engine::Chara::Init();
  bd::engine::Gimmicks::Get().Init();
  bd::engine::GmkWindow::Get().Init();

  REXBD_INFO("re:Blue v" REBLUE_VERSION_STRING " [" REXGLUE_BUILD_CONFIG
          "] " REBLUE_BUILD_PLATFORM);
  REXBD_INFO("  commit:  " REBLUE_GIT_COMMIT " on " REBLUE_GIT_BRANCH "{}{}",
          REBLUE_GIT_DIRTY ? " (local modifications)" : "",
          kOfficialBuild ? "" : " (development build)");
  REXBD_INFO("  built:   " REBLUE_BUILD_TIMESTAMP " with " REBLUE_BUILD_COMPILER);
  REXBD_INFO("  sdk:     {}", rex::GetBuildStamp());

  ApplyLaunchSettings();

  rex::ui::IUISystem &ui = GetUI();
  bd::ui::PauseOverlay::InitFonts(&ui.GetFonts());
#ifdef REBLUE_BUILD_INSTALLER
  bd::installer::InstallerWizard::InitFonts(&ui.GetFonts());
#endif
  bd::ui::Theme::Apply(ui.GetStyle());
  bd::ui::Theme::ApplyImGui(ui.GetImGuiStyle());
  overlay_drawer_ = std::make_unique<bd::gpu::ImGuiOverlayDrawer>();
  (void)ui.GetSettings().title.Lock(std::string("re:Blue v" REBLUE_VERSION_STRING " (") +
                                    bd::gpu::Video::BackendName() + ")");
  (void)ui.AddOverlays(kReblueOverlays);
  ui.ShowOverlay("fade", true);
  ui.ShowOverlay("pause", true);
  ui.ShowOverlay("perf", true);
  (void)ui.GetSettings().aspect_ratio.Set(bd::gpu::Output::ConfiguredWindowAspect());
  ui_listener_guard_ = ui.AddEventListener(*this);
  bd::platform::TitleRestart::Get().Init([this] { RequestTitleRestart(); });
  return rex::Ok();
}

// The runtime reads these when LaunchTitle loads the title, and they stay
// locked until it unloads.
void ReblueApp::ApplyLaunchSettings() {
  unknown_language_code_.clear();
  const u32 language = ResolveUserLanguage(bd::cvars::Get().language.Get(),
                                           language_autodetected_,
                                           unknown_language_code_);
  auto &user_language = GetTitleRuntime().GetKernelSettings().user_language;
  if (auto set = user_language.Set(language); !set)
    REXBD_WARN("{}", set.error().message);

  const bool devmode = bd::cvars::Get().devmode.Get();
  auto &writable = GetTitleRuntime().GetTitlePaths().game_writable;
  if (writable.Get() != devmode) {
    if (auto set = writable.Set(devmode); !set)
      REXBD_WARN("{}", set.error().message);
  }

  // The SDK settings and achievements overlays are developer tools here. Only
  // a bind cleared here goes back to its default, so a bind from the config
  // file stays.
  rex::SettingsRegistry &settings = rex::GetSettingsRegistry();
  for (const char *name : {"ui.bind.settings", "ui.bind.achievements"}) {
    if (!devmode) {
      (void)settings.SetText(rex::SettingLayer::kTitle, name, "");
      continue;
    }
    const auto bind = settings.Find(name);
    if (!bind)
      continue;
    const rex::SettingEntry entry = (*bind)->GetEntry();
    if (entry.layer != rex::SettingLayer::kTitle || !entry.text.empty())
      continue;
    if (auto reset = (*bind)->Reset(); !reset)
      REXBD_WARN("{}", reset.error().message);
  }
}

void ReblueApp::RequestTitleRestart() {
  if (rex::app::IsShutdownRequested() || restart_requested_.exchange(true))
    return;
  GetUI().PostTask([this] { RunTitleRestart(); });
}

void ReblueApp::RunTitleRestart() {
  if (rex::app::IsShutdownRequested())
    return;
  REXBD_INFO("Restarting the title");
  bd::cvars::Get().Flush();
  UnloadTitle();
  // An exit the old run reported before the unload waits in the UI queue, and
  // the unload stops any later report. Clearing the flag from a task queued
  // behind it makes OnTitleExit ignore that exit and no exit of the new run.
  GetUI().PostTask([this] { restart_requested_.store(false); });
  ResetHostState();
  ApplyLaunchSettings();
  if (auto launched = LaunchTitle(); !launched)
    rex::app::RequestShutdown(static_cast<i32>(rex::ExitCode::kFailure));
}

void ReblueApp::ResetHostState() {
  bd::gpu::Video::Reset();
  bd::engine::SaveStore::Get().Shutdown();
  bd::vfs::VFS::Get().ResetPendingReads();
  bd::vfs::VFS::Get().Log().Flush();
  bd::i18n::Reload();
  bd::engine::SettingsInit();
  bd::engine::LuaMods::Get().Reset();
  bd::engine::Game::Get().Reset();
  bd::installer::LanguageJob::Get().ResetChanged();
  bd::platform::Mindows::Get().ResetKeys();
  bd::platform::SetGameCursorActive(false);
  bd::platform::SetLookActive(false);
  bd::ui::ScreenFade::Get().FadeTo(0.0f, 0.0f);
  if (bd::ui::DevPanel *panel = bd::ui::DevPanel::Get())
    panel->Reset();
}

rex::Result<void> ReblueApp::OnConfigure(rex::SettingsRegistry &settings) {
  REX_TRY_VOID(rex::GetLogger().AddCategories(rex::log::kReblueLog));
  REX_TRY_VOID(settings.Register(bd::cvars::Table::Get()));
  REX_TRY_VOID(settings.Register(bd::cvars::SsScatterTable::Get()));
  REX_TRY_VOID(settings.Register(bd::cvars::AOTable::Get()));

  const auto title = [&settings](std::string_view name, std::string_view value) {
    if (auto set = settings.SetText(rex::SettingLayer::kTitle, name, value);
        !set)
      REXBD_WARN("default {} not applied: {}", name, set.error().message);
  };
  title("app.single_instance", "reblue");
  // Blue Dragon is single player and polls title user 0, so every pad drives it.
  title("hid.shared_pads", "true");
#if defined(__APPLE__)
  title("hid.sdl.mappings_file",
        (rex::platform::GetExecutableFolder() / "gamecontrollerdb.txt").string());
#endif
  title("ui.min_width", "640");
  title("ui.min_height", "360");
  title("ui.cursor_timeout", "5");
  // The F3 slot is reblue's own frame time overlay.
  title("ui.bind.debug", "");
  title("log.folder_budget", std::to_string(kLogDirBudget));
  if (auto set = GetTitleRuntime().GetKernelSettings().debug_text_encoding.Set("shift_jis");
      !set)
    REXBD_WARN("default kernel.debug_text_encoding not applied: {}", set.error().message);

  // The stock values left an audible gap, a runaway stream or sound from a
  // background window.
  title("apu.lfe", "0");
  title("apu.peak_limit", "8");
  title("apu.mute_unfocused", "true");
  title("apu.max_queued_frames", "16");

  settings.AddAlias("bd.audio_gain", "apu.gain");
  settings.AddAlias("bd.audio_center", "apu.center");
  settings.AddAlias("bd.audio_surround", "apu.surround");
  settings.AddAlias("bd.audio_lfe", "apu.lfe");
  settings.AddAlias("bd.audio_qframes", "apu.max_queued_frames");
  settings.AddAlias("bd.audio_limit", "apu.peak_limit");
  settings.AddAlias("bd.vibration", "hid.vibration");
  settings.AddAlias("bd.vsync", "gpu.vsync");
  settings.AddAlias("bd.fps_limit", "gpu.frame_limit");
  settings.AddAlias("bd.profiler", "perf.profiler");
  settings.AddAlias("profile", "bd.profile");
  settings.AddAlias("bind.leave_area_map", "");
  settings.AddAlias("bd.opt_ctl_mechatt_type", "");
  settings.AddAlias("bd.cursor_hide_seconds", "ui.cursor_timeout");

  // The SDK's bind defaults are arbitrary. These are the PC convention layout
  // for this game. A default moves under a value the user set, so a rebound
  // key stays what they chose. Cancel rides on RMB the way confirm rides on
  // LMB, and Q pairs with E on the other shoulder so the shop pager and the
  // leader cycle stay reachable.
  struct BindDefault {
    const char *setting;
    const char *value;
  };
  constexpr BindDefault kBindDefaults[] = {
      {"hid.keybind_a", "LMB,Ctrl+Space"},
      {"hid.keybind_b", "RMB,Escape"},
      {"hid.keybind_x", "Space"},
      {"hid.keybind_y", "C"},
      {"hid.keybind_left_trigger", "Z"},
      {"hid.keybind_right_trigger", "F"},
      {"hid.keybind_left_shoulder", "E"},
      {"hid.keybind_lstick_up", "W"},
      {"hid.keybind_lstick_down", "S"},
      {"hid.keybind_lstick_left", "A"},
      {"hid.keybind_lstick_right", "D"},
      {"hid.keybind_right_shoulder", "Q"},
      {"hid.keybind_lstick_press", "K"},
      {"hid.keybind_rstick_press", "L"},
      {"hid.keybind_back", "Tab"},
      {"hid.keybind_start", "M"},
  };
  for (const auto &bind : kBindDefaults)
    title(bind.setting, bind.value);

  // The profile comes from the command line, before any config file is read,
  // so a stale key in a profile toml can never override the launcher's choice.
  std::string requested = "default";
  const rex::CLIArgList &args = GetCommandLine();
  if (auto profile = args.Get("bd.profile"))
    requested = std::string(*profile);
  else if (auto legacy = args.Get("profile"))
    requested = std::string(*legacy);
  active_profile_ = rex::platform::SanitizeFolderName(requested);

  title("app.log_root", (bd::AppRootFolder() / "logs").string());

  // Before an install exists the config lives in the app root, which is writable
  // user storage for a package. A completed install replaces this with the
  // selected profile path.
  const std::filesystem::path config_file = bd::AppRootFolder() / bd::kConfigFileName;
  title("app.config_file", config_file.string());
  // A tool run reads the user's config file and never writes it.
  if (FindToolAction())
    return rex::Ok();
  bd::SettingsMigration::RewriteFile(config_file);

  const std::filesystem::path game_root_arg(
      args.Get("game_data_root").value_or(""));
  const auto install = EarlyInstall(game_root_arg);
  if (!install)
    return rex::Ok(); // fresh install: the installer restarts into the profile

  install_root_ = install->root;
  bd::SetAppRoot(install_root_);
  title("app.log_root", (bd::AppRootFolder() / "logs").string());
  profile_root_ = bd::ProfileRootFor(install_root_, active_profile_);
  std::error_code ec;
  std::filesystem::create_directories(profile_root_, ec);

  const auto profile_cfg = profile_root_ / bd::kConfigFileName;
  title("app.user_root", profile_root_.string());
  title("app.config_file", profile_cfg.string());
  bd::cvars::Get().SetProfile(profile_cfg);
  title("app.cache_root", ResolveCacheRoot().string());
  if (!install->game_root.empty()) {
    if (auto set = GetTitleRuntime().GetTitlePaths().game_root.Set(install->game_root); !set)
      REXBD_WARN("default title.game_root not applied: {}", set.error().message);
  }
  bd::SettingsMigration::RewriteFile(profile_cfg);
  bd::platform::WarmReboot::Get().SetProfile(active_profile_);

#if defined(_WIN32)
  const auto program_dir = rex::platform::GetExecutableFolder();
  if (program_dir != install_root_) {
    const auto warning =
        std::format("Warning: re:Blue is running outside of its install "
                    "directory. Please run the exe from {}",
                    install_root_.string());
    if (rex::platform::IsDebuggerAttached())
      REXBD_WARN("{}", warning);
    else
      location_warning_ = warning;
  }
#endif

#if !defined(_WIN32) && !defined(__APPLE__)
  bd::platform::Updates::ClearReplaced(install_root_);
#else
  // A build-dir exe run against this install is not part of it, so swapping
  // release binaries in under it would strand the debugger on the wrong image.
  // The mac bundle lives wherever the user dragged it, so there is no folder.
#if defined(_WIN32)
  if (program_dir == install_root_)
#endif
  {
    bd::platform::Updates::ClearReplaced(install_root_);
    if (bd::platform::Updates::InstallStaged(install_root_)) {
      rex::app::RequestRestart(bd::platform::WarmReboot::Get().Args());
      return rex::Ok();
    }
  }
#endif
  return rex::Ok();
}

bool ReblueApp::NeedsUpgradePrompt(
    const bd::installer::InstallConfig &cfg) const {
#if defined(_WIN32) && defined(REBLUE_BUILD_INSTALLER)
  return !cfg.Portable() && rex::platform::GetExecutableFolder() != cfg.install_root;
#else
  (void)cfg;
  return false;
#endif
}

void ReblueApp::RestampInstall(const bd::installer::InstallConfig &cfg) {
  if (!cfg.Write())
    REXBD_WARN("Install record restamp failed, this upgrade will be offered again");
}

#if defined(_WIN32) && defined(REBLUE_BUILD_INSTALLER)
void ReblueApp::BeginUpgrade(const bd::installer::InstallConfig &cfg) {
  constexpr u32 kAcceptButton = 0;
  bd::i18n::SyncLocale();
  const std::string body =
      cfg.app_version.empty()
          ? bd::i18n::Fmt("upgrade.body_unknown", cfg.install_root.string(),
                      REBLUE_VERSION_STRING)
          : bd::i18n::Fmt("upgrade.body", cfg.install_root.string(),
                      cfg.app_version, REBLUE_VERSION_STRING);
  upgrade_prompt_pending_ = true;
  GetUI().ShowPrompt(
      {.title = bd::i18n::Text("upgrade.title"),
       .body = body + "\n\n" + bd::i18n::Text("upgrade.notice"),
       .buttons = {bd::i18n::Text("upgrade.accept"),
                   bd::i18n::Text("upgrade.decline")}},
      [this, cfg](rex::ui::PromptResult result) {
        upgrade_prompt_pending_ = false;
        if (result.canceled || result.button != kAcceptButton) {
          REXBD_INFO("Upgrade declined, booting the install as it stands");
          return;
        }
        GetUI().PostTask([this, cfg] { FinishUpgrade(cfg); });
      });
}

void ReblueApp::FinishUpgrade(const bd::installer::InstallConfig &cfg) {
  std::string copy_error;
  if (!bd::installer::CopyProgramTo(cfg.install_root, copy_error)) {
    bd::platform::ShowFatal(
        "Upgrade failed", "Could not copy " + copy_error + " into " +
                              cfg.install_root.string() +
                              "\n\nThe installed version is untouched.");
    rex::app::RequestShutdown(1);
    return;
  }
  RestampInstall(cfg);
  handoff_exe_ = cfg.install_root / "reblue.exe";
  rex::app::RequestShutdown(0);
}
#endif

bool ReblueApp::PrepareSetup() {
  const bool user_supplied_path = GetCommandLine().Has("game_data_root");

  if (user_supplied_path) {
    const std::filesystem::path game_root =
        GetTitleRuntime().GetTitlePaths().game_root.Get();
    if (!std::filesystem::exists(game_root / "default.xex")) {
      bd::platform::ShowFatal(
          "reblue - invalid game directory",
          "Path '" + game_root.string() +
              "' does not contain default.xex. "
              "Pass the directory that contains default.xex (typically the "
              "'base' subdirectory of an installed copy).");
      rex::app::RequestShutdown(1);
      return false;
    }
    return false;
  }

  // A stale entry is kept rather than dropped, so the wizard opens in repair
  // mode against the install it names.
  bool repair_requested = false;
#ifdef REBLUE_BUILD_INSTALLER
  repair_requested = repair_requested_;
#endif

  std::optional<bd::installer::InstallConfig> existing_install;
  if (auto cfg = bd::installer::InstallConfig::Read()) {
    if (cfg->schema_version == bd::installer::kInstallSchemaVersion &&
        !repair_requested) {
      if (cfg->app_version != REBLUE_VERSION_STRING) {
        REXBD_INFO("Install at {} records version '{}', running '{}'",
                cfg->install_root.string(), cfg->app_version,
                REBLUE_VERSION_STRING);
        const bool newer = bd::platform::Version::Compare(
                               REBLUE_VERSION_STRING, cfg->app_version) > 0;
        if (kOfficialBuild && newer) {
#if defined(_WIN32) && defined(REBLUE_BUILD_INSTALLER)
          if (NeedsUpgradePrompt(*cfg)) {
            // The prompt draws through the setup frames, so the renderer has
            // to be up before it is raised. From here FinishUpgrade owns the
            // boot.
            if (!BeginPreTitleUI())
              return false;
            BeginUpgrade(*cfg);
            return true;
          }
#endif
          RestampInstall(*cfg);
        }
      }
      REXBD_INFO("Resolved install from {}",
              bd::installer::ToString(cfg->connector));
      REXBD_INFO("  install root:   {}", cfg->install_root.string());
      REXBD_INFO("  game data:      {}", cfg->game_data_path().string());
      REXBD_INFO("  user data:      {}", cfg->user_data_path().string());
      for (int i = 0; i < bd::installer::kDiscCount; ++i)
        REXBD_DEBUG("  disc{} hash:     {}", i + 1, cfg->iso_fingerprints[i]);
      return false;
    }
    if (repair_requested)
      REXBD_INFO("--repair: opening wizard in repair mode on existing install");
    else
      REXBD_DEBUG("Install schema {} != current {}, opening wizard in repair mode",
               cfg->schema_version, bd::installer::kInstallSchemaVersion);
    existing_install = std::move(cfg);
  }

#ifdef REBLUE_BUILD_INSTALLER
  if (bd::cvars::Get().no_installer.Get()) {
    bd::platform::ShowFatal(
        "reblue - game not installed",
        "Game not installed. Either run without --no-installer to launch the "
        "installer, or pass the installed game directory as the first "
        "argument.");
    rex::app::RequestShutdown(1);
    return false;
  }

  // No Runtime yet, so the wizard renders through the overlay hook in the
  // setup frames until the title launches.
  if (!BeginPreTitleUI())
    return false;

  const bool repair = existing_install.has_value();
  // Setup already put the executable in the directory the user picked.
  const auto default_install_dir =
      repair ? existing_install->install_root : bd::AppRootFolder();
  installer_wizard_ = std::make_unique<bd::installer::InstallerWizard>(
      default_install_dir, repair,
      existing_install ? &*existing_install : nullptr,
      [this](bool completed, const auto &cfg, const auto &choices) {
        FinishInstaller(completed, cfg, choices);
      });
  installer_wizard_guard_ = GetUI().AddDialog(*installer_wizard_);
  return true;
#else
  // No built-in installer: the external reBlue launcher performs the install,
  // writing the install record that InstallConfig::Read consumes above.
  bd::platform::ShowFatal(
      "reblue - game not installed",
      "No installed game was found. Install reblue with the reBlue launcher, "
      "or pass the installed game directory as the first argument.");
  rex::app::RequestShutdown(1);
  return false;
#endif
}

bool ReblueApp::SetupActive() const {
#if defined(_WIN32) && defined(REBLUE_BUILD_INSTALLER)
  return installer_wizard_ != nullptr || upgrade_prompt_pending_;
#elif defined(REBLUE_BUILD_INSTALLER)
  return installer_wizard_ != nullptr;
#else
  return false;
#endif
}

void ReblueApp::PresentSetupFrame() { bd::gpu::Video::PresentOverlayFrame(); }

void ReblueApp::RunHandoff() {
  if (!handoff_exe_)
    return;
  std::vector<std::string> args;
  if (!bd::platform::WarmReboot::Get().Profile().empty())
    args = bd::platform::WarmReboot::Get().Args();
  if (auto launched = rex::platform::Relaunch(*handoff_exe_, args,
                                              handoff_exe_->parent_path());
      !launched) {
    REXBD_ERROR("handoff relaunch failed: {}", launched.error().message);
    bd::platform::ShowFatal("Could not start re:Blue",
                            "Run " + handoff_exe_->string() + " by hand.");
  }
}

bool ReblueApp::BeginPreTitleUI() {
  if (!CreateDevice()) {
    bd::platform::ShowFatal("reblue - renderer init failed",
                            "Failed to initialize the renderer.");
    rex::app::RequestShutdown(1);
    return false;
  }
  return true;
}

#ifdef REBLUE_BUILD_INSTALLER
void ReblueApp::FinishInstaller(bool completed,
                                const bd::installer::InstallConfig &cfg,
                                const bd::installer::WizardChoices &choices) {
  installer_wizard_guard_.Reset();
  installer_wizard_.reset();

  if (!completed) {
    rex::app::RequestShutdown(1);
    return;
  }

  install_root_ = cfg.install_root;
  bd::SetAppRoot(install_root_);

#if defined(_WIN32)
  std::string copy_error;
  if (!bd::installer::CopyProgramTo(install_root_, copy_error)) {
    const auto answer = bd::platform::UI()->ShowChoice(
        {.type = rex::MessageType::kError,
         .title = "Install failed",
         .body = "Could not copy " + copy_error + " into " +
                 install_root_.string() +
                 "\n\nNothing was recorded, so a retry starts over.",
         .buttons = {"Retry", "Quit"}});
    if (answer && *answer == 0) {
      rex::app::RequestRestart(bd::platform::WarmReboot::Get().Args());
      return;
    }
    rex::app::RequestShutdown(1);
    return;
  }
#endif

  if (!cfg.Write())
    REXBD_WARN("Install record write failed, continuing into game for this session");
  REXBD_INFO("Installed to {}", cfg.install_root.string());
  for (int i = 0; i < bd::installer::kDiscCount; ++i)
    REXBD_INFO("  disc{} hash:     {}", i + 1, cfg.iso_fingerprints[i]);

  profile_root_ = bd::ProfileRootFor(install_root_, active_profile_);
  std::error_code ec;
  std::filesystem::create_directories(profile_root_, ec);
  bd::platform::WarmReboot::Get().SetProfile(active_profile_);

  // Nothing else writes this file before the guest boots. A profile config that
  // was not the one loaded this session is read back first, so saving keeps the
  // settings it already held.
  if (choices.reset_config || !choices.settings.empty() ||
      choices.update_check.has_value()) {
    const auto profile_cfg = profile_root_ / bd::kConfigFileName;
    if (choices.reset_config) {
      for (rex::SettingBase *setting : rex::GetSettingsRegistry().Enumerate()) {
        const std::string &name = setting->GetName();
        if (name.starts_with("app.") || name.starts_with("title."))
          continue;
        (void)setting->Reset();
      }
    } else if (std::filesystem::exists(profile_cfg, ec)) {
      if (auto loaded = rex::GetSettingsRegistry().Load(profile_cfg); !loaded)
        REXBD_WARN("config read back failed: {}", loaded.error().message);
    }
    // After the load, not before: it would otherwise put back whatever the
    // rows held when the wizard opened.
    for (const auto &pick : choices.settings) {
      const int row = bd::engine::SettingsFindRow(pick.page, pick.label);
      if (row >= 0 &&
          bd::engine::SetSelectedOption(pick.page, row, pick.option))
        (void)bd::engine::SettingsApply(pick.page);
    }
    if (choices.update_check.has_value())
      (void)bd::cvars::Get().update_check.Set(rex::SettingLayer::kRuntime,
                                              *choices.update_check);
    bd::cvars::Get().SetProfile(profile_cfg);
    bd::cvars::Get().Flush();
  }

#if defined(_WIN32)
  if (choices.create_shortcut) {
    std::string shortcut_error;
    if (!bd::platform::CreateDesktopShortcut(
            install_root_ / bd::installer::kGameExecutable, "re:Blue",
            shortcut_error))
      REXBD_WARN("Could not create the desktop shortcut: {}", shortcut_error);
  }

  // What boots the game is the exe sitting in the install directory, which is
  // not always here. Everything above has to be written before the hand-off:
  // what starts next reads it back.
  if (rex::platform::GetExecutableFolder() != install_root_) {
    handoff_exe_ = install_root_ / bd::installer::kGameExecutable;
    rex::app::RequestShutdown(0);
    return;
  }
#endif

  // The roots below the profile are startup settings, so the boot that follows
  // reads them from the install record instead of this one patching them in.
  rex::app::RequestRestart(bd::platform::WarmReboot::Get().Args());
}
#endif // REBLUE_BUILD_INSTALLER

rex::Result<void> ReblueApp::OnTitleLaunch(rex::kernel::TitleRuntime &title) {
  bd::mem::Init();
  title.GetDebugOutput().SetCategory(rex::log::engine);

  {
    const u32 lang = title.GetKernelSettings().user_language.Get();
    if (!unknown_language_code_.empty()) {
      std::string valid = "auto";
      for (const bd::i18n::LocaleInfo &locale : bd::i18n::kLocales)
        valid.append(", ").append(locale.lower);
      REXBD_WARN("Unknown bd.language '{}', using English. Valid: {}",
              unknown_language_code_, valid);
    }
    REXBD_INFO("UI language: {} (XLanguage {}, {})",
            rex::xam::GetLanguageName(bd::i18n::KernelLanguage(lang)), lang,
            language_autodetected_ ? "auto-detected" : "config override");
  }

  const std::filesystem::path profile_root(REX_PATHS().user_root.Get());
  REXBD_INFO("profile active '{}' (user data: {})", active_profile_,
          profile_root.string());

  bd::vfs::VFS::Get().Init(title.GetTitlePaths().game_root.Get(),
                           REX_PATHS().cache_root.Get());
  bd::vfs::VFS::Get().SetProfile(profile_root);

  // Arms the channel watch. The check itself runs at the title, ahead of
  // the guest's own downloadable-content load.
  bd::platform::Updates::Get().Init(install_root_);

  bd::engine::SaveStore::Get().Init(&title.GetFileSystem(),
                                    ResolveSavesRoot(profile_root));

  if (bd::cvars::Get().devmode.Get())
    bd::vfs::VFS::Get().PrepareDevWriteDirs();

  // Enabled packs are published into the profile's XAM content tree so the SDK
  // ContentManager enumerates and mounts them and the guest's own title screen
  // DLC pipeline runs natively.
  bd::vfs::VFS::Get().DLC().Publish();
  // Map/standard pack content (dungeon scripts, geometry, models, enemy AI)
  // that the guest does not route through its single "download" IPK slot.
  bd::vfs::VFS::Get().DLC().MountArchives();

  if (!CreateDevice())
    return rex::Err<void>(rex::ErrorCategory::kRuntime,
                          "native renderer initialization failed");
  return rex::Ok();
}

bool ReblueApp::CreateDevice() {
  rex::ui::IUISystem &ui = GetUI();
  const auto native = ui.GetNativeWindow();
  if (!native)
    return false;
  u32 width = static_cast<u32>(ui.GetSettings().window_width.Get());
  u32 height = static_cast<u32>(ui.GetSettings().window_height.Get());
  if (!width || !height) {
    const rex::VideoMode mode = ui.GetVideoMode();
    width = mode.width;
    height = mode.height;
  }
  if (!bd::gpu::Video::CreateHostDevice(*native, width, height))
    return false;
  InstallOverlayDrawHook();
  ui.RaiseWindow();
  return true;
}

// Present runs on the title thread and ImGui on the UI thread, so this marshals
// synchronously. The guest holds s.mutex while parked, leaving the UI thread
// sole command list accessor. The setup frames present from the UI thread
// itself and draw inline.
void ReblueApp::InstallOverlayDrawHook() {
  bd::gpu::Video::SetOverlayDrawHook([this](plume::RenderCommandList *cmd,
                                            plume::RenderFramebuffer *fb, u32 w,
                                            u32 h) {
    // The UI thread stops pumping once shutdown starts, and while a restart
    // unloads the title, so a marshal from here would block the title thread
    // with s.mutex held. Skipping the overlay for those frames costs nothing.
    if (rex::app::IsShutdownRequested() || restart_requested_.load())
      return;
    // Draw would return having done nothing, and the round trip parks this
    // thread for as long as the UI thread takes to wake.
    if (!GetUI().HasDialogs() && !PendingOverlayWork())
      return;
    auto draw = [this, cmd, fb, w, h] {
      REX_PROFILE_SCOPE("OverlayDraw");
      MaybeShowUpdatePrompt();
      UpdateCheckStatus();
      overlay_drawer_->SetTarget(cmd, fb, w, h);
      GetUI().DrawOverlays(*overlay_drawer_);
    };
    if (GetUI().IsUIThread()) {
      draw();
      return;
    }
    // Split so a capture prices the marshal (this zone minus the inner one)
    // apart from the ImGui work itself.
    REX_PROFILE_SCOPE("OverlayMarshal");
    if (!GetUI().RunSynchronous(draw))
      REXBD_DEBUG("overlay draw skipped, the ui system stopped");
  });
}

bool ReblueApp::PendingOverlayWork() const {
  using Sync = bd::platform::ContentSync;
  using Updates = bd::platform::Updates;

  auto &updates = Updates::Get();
  if (updates.State() == Updates::Stage::kChecking)
    return true;
  if (updates.CanApply() && updates.HasNewer() &&
      updates.Generation() != update_prompt_generation_)
    return true;
  const auto sync = Sync::Get().State();
  return sync == Sync::Stage::kChecking || sync == Sync::Stage::kFetching;
}

void ReblueApp::UpdateCheckStatus() {
  const bool finished = bd::ui::UpdateStatusOverlay::Finished();
  if (!update_status_ && !finished) {
    update_status_ = std::make_unique<bd::ui::UpdateStatusOverlay>();
    update_status_guard_ = GetUI().AddDialog(*update_status_);
  } else if (update_status_ && finished) {
    update_status_guard_.Reset();
    update_status_.reset();
  }
}

void ReblueApp::MaybeShowUpdatePrompt() {
  if (update_prompt_ && update_prompt_->IsClosed()) {
    update_prompt_guard_.Reset();
    update_prompt_.reset();
  }
  if (!bd::platform::Updates::Get().CanApply())
    return;
  const u32 generation = bd::platform::Updates::Get().Generation();
  if (generation == update_prompt_generation_)
    return;
  // The title puts this answer to the player in the engine's own windows.
  if (bd::engine::UpdatePrompt::Get().Active()) {
    update_prompt_generation_ = generation;
    return;
  }
  const auto newer = bd::platform::Updates::Get().Newer();
  if (!newer)
    return;
  update_prompt_generation_ = generation;

  bd::ui::UpdatePromptContext ctx;
  ctx.version = newer->version;
  if (const auto manifest = bd::platform::Updates::Get().Current()) {
    if (const auto *artifact = manifest->ArtifactForThisPlatform())
      ctx.size = artifact->size;
  }

  update_prompt_ = std::make_unique<bd::ui::UpdatePromptDialog>(std::move(ctx));
  update_prompt_guard_ = GetUI().AddDialog(*update_prompt_);
}

void ReblueApp::OnInputEvent(rex::InputEvent &event) {
  bd::engine::InputSources::Get().OnInputEvent(event);
  bd::platform::Mindows::Get().OnInputEvent(event);
}

void ReblueApp::OnUIEvent(const rex::ui::UIEvent &event) {
  using Type = rex::ui::UIEvent::Type;
  if (event.GetType() == Type::kClosing) {
    update_prompt_guard_.Reset();
    update_prompt_.reset();
    update_status_guard_.Reset();
    update_status_.reset();
#ifdef REBLUE_BUILD_INSTALLER
    installer_wizard_guard_.Reset();
  installer_wizard_.reset();
#endif
    return;
  }
  if (event.GetType() == Type::kResize)
    bd::gpu::Video::RequestResize();
}

std::span<const rex::CLIAction> ReblueApp::GetActions() const {
  return kActions;
}

rex::Result<void> ReblueApp::OnAction(const rex::CLIActionHit &hit) {
  if (hit.action.name == kRepairAction.name) {
    repair_requested_ = true;
    return rex::Ok();
  }
  // Every other action is an option for the setup tool actions.
  if (!FindToolAction())
    return rex::Err(rex::ErrorCategory::kConfig,
                    bd::i18n::Text("installer.setup.needs_prepare"));
  return rex::Ok();
}

// A title exit ends the process in place of the SDK's restart prompt.
void ReblueApp::OnTitleExit(rex::kernel::TitleExitReason reason) {
  if (restart_requested_.load())
    return;
  REXBD_INFO("title exited ({})", rex::kernel::GetTitleExitReasonName(reason));
  bd::engine::Game::Get().ClearTasks();
  rex::app::RequestShutdown(0);
}

void ReblueApp::OnTitleUnload(rex::kernel::TitleRuntime &) {
  bd::gpu::Video::DetachTitle();
  // Cleared before the title memory is freed, to prevent a late write from
  // another thread.
  bd::mem::Shutdown();
}

void ReblueApp::OnShutdown() {
  // A tool run starts none of these and never writes the user's config file.
  if (FindToolAction())
    return;
  bd::cvars::Get().Flush();
  // The HTTP shutdown comes first so the joins do not wait on the network.
  bd::platform::HTTP::Shutdown();
  bd::platform::Updates::Get().Shutdown();
  bd::platform::ContentSync::Get().Shutdown();
  bd::engine::GameOptions::Get().Shutdown();
  bd::gpu::Output::Shutdown();
  ui_listener_guard_.Reset();
  bd::platform::KeyCapture::Get().Shutdown();
  bd::engine::Bindings::Get().Shutdown();
  bd::vfs::VFS::Get().Prefetch().Shutdown();
  bd::vfs::VFS::Get().Log().Shutdown();
  bd::gpu::Video::BeginShutdown();
  bd::gpu::Video::Shutdown();
  bd::platform::Systems::Get().Shutdown();
  bd::gpu::HostHeap::Get().Shutdown();
}
