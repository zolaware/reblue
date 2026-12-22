/**
 * @file    reblue_app.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "reblue_app.h"

#include <algorithm>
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
#include <rex/platform.h>
#include <rex/platform/perf.h>
#include <rex/app/app.h>
#include <rex/title.h>
#include <rex/filesystem/file_system.h>
#include <rex/logging/log_category.h>
#include <rex/logging/logger.h>
#include <rex/result.h>
#include <rex/settings_registry.h>
#include <rex/string/text.h>
#include <rex/platform/file.h>
#include <rex/platform/process.h>
#include <rex/input_keys.h>
#include <rex/kernel/kernel_settings.h>
#include <rex/kernel/title_exit.h>
#include <rex/kernel/title_paths.h>
#include <rex/kernel/title_runtime.h>
#include <rex/ui/ui_system.h>
#include <rex/version.h>

#include <rex/module.h>

#include "audio/audio.h"
#include "core/app_root.h"
#include "core/build_info.h"
#include "core/cvar_table.h"
#include "core/i18n.h"
#include "core/logging.h"
#include "core/settings_migration.h"
#include "engine/engine.h"
#include "generated/reblue_init.h"
#include "gpu/gpu.h"
#include "installer/installer.h"
#include "platform/platform.h"
#include "vfs/vfs.h"

namespace {

constexpr u64 kLogDirBudget = u64(50) << 20;

// The install found without the wizard.
struct EarlyInstall {
  std::filesystem::path root;
  std::filesystem::path game_root;

  // --game_data_root's parent if set, else a schema-matched install record.
  // nullopt on a fresh, unregistered install (the installer wires the profile
  // later, then restarts into it).
  static std::optional<EarlyInstall>
  Find(const std::filesystem::path &game_data_root) {
    if (!game_data_root.empty())
      return EarlyInstall{
          .root = bd::vfs::Paths(game_data_root, {}).Install(),
          .game_root = {}};
    if (auto cfg = bd::installer::InstallConfig::Read())
      if (cfg->schema_version == bd::installer::kInstallSchemaVersion)
        return EarlyInstall{
            .root = cfg->install_root,
            .game_root = bd::vfs::Paths::FromInstall(cfg->install_root).Game()};
    return std::nullopt;
  }
};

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

ReblueApp::ReblueApp() : rex::app::TitleApp("reblue", GetRecompiledModules()) {}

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
  bd::engine::Bindings::Get().Init(GetInput());
  bd::engine::Bindings::Get().Register();
  bd::SettingsMigration::Apply();
  bd::engine::Bindings::Get().ReportParseErrors();
  bd::engine::GameOptions::Get().Init();
  bd::engine::SettingsModel::Get().Init();

  bd::engine::Achievements::Get().Init();
  bd::engine::LuaMods::Get().Init();
  bd::engine::GameTables::Get().Init();
  bd::engine::Player::Init();
  bd::engine::Gimmicks::Get().Init();
  bd::engine::GmkWindow::Get().Init();
  bd::engine::VisualRender::Init();
  bd::engine::ShadowMapInfo::Init();

  REXBD_INFO("re:Blue v" REBLUE_VERSION_STRING " [" REXGLUE_BUILD_CONFIG
          "] " REBLUE_BUILD_PLATFORM);
  REXBD_INFO("  commit:  " REBLUE_GIT_COMMIT " on " REBLUE_GIT_BRANCH "{}{}",
          REBLUE_GIT_DIRTY ? " (local modifications)" : "",
          REBLUE_OFFICIAL_BUILD ? "" : " (development build)");
  REXBD_INFO("  built:   " REBLUE_BUILD_TIMESTAMP " with " REBLUE_BUILD_COMPILER);
  REXBD_INFO("  sdk:     {}", rex::GetBuildStamp());

  ApplyLaunchSettings();

  rex::ui::IUISystem &ui = GetUI();
  bd::ui::PauseOverlay::InitFonts(&ui.GetFonts());
#ifdef REBLUE_BUILD_INSTALLER
  bd::installer::InstallerWizard::InitFonts(&ui.GetFonts());
  bd::installer::DiscLanguageJob::Get().Init();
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
  bd::ui::DevPanel::Init();
  (void)ui.GetSettings().aspect_ratio.Set(bd::gpu::Output::ConfiguredWindowAspect());
  ui_listener_guard_ = ui.AddEventListener(*this);
  update_offer_.Init(ui);
  return rex::Ok();
}

// The runtime reads these when LaunchTitle loads the title, and they stay
// locked until it unloads.
void ReblueApp::ApplyLaunchSettings() {
  language_ =
      bd::platform::UserLanguage::FromSetting(bd::cvars::Get().language.Get());
  RepairLanguages();
  auto &user_language = GetTitleRuntime().GetKernelSettings().user_language;
  if (auto set = user_language.Set(language_.xLanguage); !set)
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
  rex::SettingsRegistry &settings = REX_SETTINGS();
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

void ReblueApp::RepairLanguages() {
  const std::filesystem::path game =
      GetTitleRuntime().GetTitlePaths().game_root.Get();
  if (game.empty())
    return;

  const std::string code =
      bd::engine::Locale::FromXLanguage(language_.xLanguage).CodeLower();
  const std::vector<std::string> removed =
      bd::vfs::BootLanguages::RemoveIncomplete(bd::vfs::Paths(game, {}));
  if (std::find(removed.begin(), removed.end(), code) == removed.end())
    return;

  REXBD_ERROR("Language {} is incomplete. Booting in English.",
              rex::string::utf8_upper_ascii(code));
  language_.xLanguage = static_cast<u32>(rex::kernel::XLanguage::kEnglish);
  if (!language_.autodetected) {
    (void)bd::CvarReset(bd::cvars::Get().language.GetName());
    bd::cvars::Get().Flush();
  }
}

rex::Result<std::shared_ptr<rex::filesystem::IFileSystemProvider>>
ReblueApp::CreateGameSource() {
  if (relaunch_) {
    relaunch_ = false;
    REXBD_INFO("Restarting the title");
    ResetHostState();
    ApplyLaunchSettings();
  }
  return rex::app::TitleApp::CreateGameSource();
}

void ReblueApp::ResetHostState() {
  bd::gpu::Video::Reset();
  bd::vfs::VFS::Get().Log().Flush();
  bd::engine::GameText::Get().Reload();
  bd::I18N::Get().Reload();
  bd::engine::SettingsModel::Get().Init();
  bd::engine::LanguageJob::Get().ResetChanged();
  bd::engine::Mindows::Get().ResetKeys();
  bd::platform::SetGameCursorActive(false);
  bd::platform::SetLookActive(false);
  bd::engine::ScreenFade::Get().FadeTo(0.0f, 0.0f);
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
#if REX_PLATFORM_MAC
  title("hid.sdl.mappings_file",
        (rex::platform::GetExecutableFolder() / "gamecontrollerdb.txt").string());
#else
  // Pinned before app.root moves to the install root, so the file stays where
  // the SDK default put it.
  title("hid.sdl.mappings_file",
        rex::string::PathToUTF8(root.Get() / "gamecontrollerdb.txt"));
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
  settings.AddAlias("bd.cache_path", "app.cache_root");
  settings.AddAlias("bd.ao.scene", "bd.ambient_occlusion");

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

  // Before an install exists the config lives in the app root, which is writable
  // user storage for a package. A completed install replaces this with the
  // selected profile path.
  const std::filesystem::path config_file = root.Get() / bd::kConfigFileName;
  title("app.config_file", config_file.string());
  title("app.cache_root", "{app.root}/cache");
  // A tool run reads the user's config file and never writes it.
  if (FindToolAction())
    return rex::Ok();
  bd::SettingsMigration::RewriteFile(config_file);

  const std::filesystem::path game_root_arg(
      args.Get("game_data_root").value_or(""));
  const auto install = EarlyInstall::Find(game_root_arg);
  if (!install)
    return rex::Ok(); // fresh install: the installer restarts into the profile

  install_root_ = install->root;
  bd::SetAppRoot(install_root_);
  title("app.root", rex::string::PathToUTF8(install_root_));
  profile_root_ =
      bd::vfs::Paths::FromInstall(install_root_, active_profile_).Profile();
  std::error_code ec;
  std::filesystem::create_directories(profile_root_, ec);

  const auto profile_cfg = profile_root_ / bd::kConfigFileName;
  title("app.user_root", profile_root_.string());
  title("app.config_file", profile_cfg.string());
  bd::cvars::Get().SetProfile(profile_cfg);
  if (!install->game_root.empty()) {
    if (auto set = GetTitleRuntime().GetTitlePaths().game_root.Set(install->game_root); !set)
      REXBD_WARN("default title.game_root not applied: {}", set.error().message);
  }
  bd::SettingsMigration::RewriteFile(profile_cfg);
  bd::platform::WarmReboot::Get().SetProfile(active_profile_);

#if REX_PLATFORM_WIN32
  const auto program_dir = rex::platform::GetExecutableFolder();
  if (program_dir != install_root_) {
    const auto warning =
        std::format("re:Blue is running outside its install folder.\n\n"
                    "Run it from {}",
                    install_root_.string());
    if (rex::platform::IsDebuggerAttached())
      REXBD_WARN("{}", warning);
    else
      location_warning_ = warning;
  }
#endif

#if !REX_PLATFORM_WIN32 && !REX_PLATFORM_MAC
  bd::platform::Updates::ClearReplaced(install_root_);
#else
  // A build-dir exe run against this install is not part of it, so swapping
  // release binaries in under it would strand the debugger on the wrong image.
  // The mac bundle lives wherever the user dragged it, so there is no folder.
#if REX_PLATFORM_WIN32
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

rex::Result<void> ReblueApp::OnTitleLaunch(rex::kernel::TitleRuntime &title) {
  bd::engine::Game::Get().AttachTitle();
  title.GetDebugOutput().SetCategory(rex::log::engine);

  language_.Log(title.GetKernelSettings().user_language.Get());

  const std::filesystem::path profile_root(REX_PATHS().user_root.Get());
  REXBD_INFO("profile active '{}' (user data: {})", active_profile_,
          profile_root.string());

  bd::vfs::VFS::Get().Init(title.GetTitlePaths().game_root.Get(),
                           REX_PATHS().cache_root.Get());
  bd::vfs::VFS::Get().SetProfile(profile_root);

  // Arms the channel watch. The check itself runs at the title, ahead of
  // the guest's own downloadable-content load.
  bd::platform::Updates::Get().Init(
      install_root_, bd::vfs::Paths::FromInstall(install_root_).Cache(),
      [](const std::string &url) { bd::vfs::ContentSync::Get().Start(url); });

  bd::engine::SaveStore::Get().Init(&title.GetFileSystem(),
                                    SavesRoot(profile_root));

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

void ReblueApp::InstallOverlayDrawHook() {
  bd::gpu::Video::SetOverlayDrawHook([this](plume::RenderCommandList *cmd,
                                            plume::RenderFramebuffer *fb, u32 w,
                                            u32 h) {
    REX_PROFILE_SCOPE("OverlayDraw");
    overlay_drawer_->SetTarget(cmd, fb, w, h);
    GetUI().DrawOverlays(*overlay_drawer_);
  });
}

// The profile dir IS user_data_root. Saves sit in a sibling subtree of
// achievements/ and any XAM content, so there is no content manager contention.
std::filesystem::path
ReblueApp::SavesRoot(const std::filesystem::path &profile_root) {
  const auto &override_path = bd::cvars::Get().saves_path.Get();
  if (!override_path.empty())
    return std::filesystem::path(override_path);
  return profile_root / "saves";
}

void ReblueApp::OnInputEvent(rex::InputEvent &event) {
  bd::engine::InputSources::Get().OnInputEvent(event);
  bd::engine::Mindows::Get().OnInputEvent(event);
}

void ReblueApp::OnUIEvent(const rex::ui::UIEvent &event) {
  using Type = rex::ui::UIEvent::Type;
  if (event.GetType() == Type::kClosing) {
    update_offer_.Close();
#ifdef REBLUE_BUILD_INSTALLER
    installer_wizard_guard_.Reset();
  installer_wizard_.reset();
#endif
    return;
  }
  if (event.GetType() == Type::kResize)
    bd::gpu::Video::RequestResize();
}

rex::platform::CrashReporterOptions ReblueApp::GetCrashOptions() {
  auto options = rex::app::TitleApp::GetCrashOptions();
  options.app_name = "re:Blue";
  return options;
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
                    bd::I18N::Get().Text("installer.setup.needs_prepare"));
  return rex::Ok();
}

// A title exit ends the process in place of the SDK's restart prompt.
void ReblueApp::OnTitleExit(rex::kernel::TitleExitReason reason) {
  REXBD_INFO("title exited ({})", rex::kernel::GetTitleExitReasonName(reason));
  bd::engine::Game::Get().ClearTasks();
  rex::app::RequestShutdown(0);
}

void ReblueApp::OnTitleUnload(rex::kernel::TitleRuntime &) {
  bd::gpu::Video::DetachTitle();
  bd::engine::SaveStore::Get().Shutdown();
  bd::vfs::VFS::Get().ResetPendingReads();
  bd::engine::LuaMods::Get().Reset();
  bd::engine::Game::Get().DetachTitle();
  relaunch_ = true;
}

void ReblueApp::OnShutdown() {
  // A tool run starts none of these and never writes the user's config file.
  if (FindToolAction())
    return;
  bd::cvars::Get().Flush();
  // The HTTP shutdown comes first so the joins do not wait on the network.
  bd::platform::HTTP::Shutdown();
  bd::platform::Updates::Get().Shutdown();
  bd::vfs::ContentSync::Get().Shutdown();
  bd::engine::GameOptions::Get().Shutdown();
  bd::gpu::Output::Shutdown();
  ui_listener_guard_.Reset();
  bd::platform::KeyCapture::Get().Shutdown();
  bd::engine::Bindings::Get().Shutdown();
  bd::vfs::VFS::Get().Prefetch().Shutdown();
  bd::vfs::VFS::Get().Log().Shutdown();
  bd::gpu::Video::BeginShutdown();
  bd::gpu::Video::Shutdown();
  bd::gpu::HostHeap::Get().Shutdown();
}
