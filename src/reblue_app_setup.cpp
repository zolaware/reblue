/**
 * @file    reblue_app_setup.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "reblue_app.h"

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include <rex/app/app.h>
#include <rex/kernel/title_paths.h>
#include <rex/kernel/title_runtime.h>
#include <rex/module.h>
#include <rex/platform.h>
#include <rex/platform/file.h>
#include <rex/platform/process.h>
#include <rex/settings_registry.h>
#include <rex/ui/ui_system.h>

#include "core/app_root.h"
#include "core/build_info.h"
#include "core/cvar_table.h"
#include "core/i18n.h"
#include "core/logging.h"
#include "engine/engine.h"
#include "gpu/gpu.h"
#include "installer/installer.h"
#include "platform/platform.h"
#include "vfs/vfs.h"

namespace {

constexpr bool kOfficialBuild = REBLUE_OFFICIAL_BUILD != 0;

} // namespace

bool ReblueApp::NeedsUpgradePrompt(
    const bd::installer::InstallConfig &cfg) const {
#if REX_PLATFORM_WIN32 && defined(REBLUE_BUILD_INSTALLER)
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

#if REX_PLATFORM_WIN32 && defined(REBLUE_BUILD_INSTALLER)
void ReblueApp::BeginUpgrade(const bd::installer::InstallConfig &cfg) {
  constexpr u32 kAcceptButton = 0;
  bd::engine::GameText::Get().SyncLocale();
  const std::string body =
      cfg.app_version.empty()
          ? bd::I18N::Get().Fmt("upgrade.body_unknown",
                                cfg.install_root.string(),
                                REBLUE_VERSION_STRING)
          : bd::I18N::Get().Fmt("upgrade.body", cfg.install_root.string(),
                                cfg.app_version, REBLUE_VERSION_STRING);
  upgrade_prompt_pending_ = true;
  GetUI().ShowPrompt(
      {.title = bd::I18N::Get().Text("upgrade.title"),
       .body = body + "\n\n" + bd::I18N::Get().Text("upgrade.notice"),
       .buttons = {bd::I18N::Get().Text("upgrade.accept"),
                   bd::I18N::Get().Text("upgrade.decline")}},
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
    bd::platform::HostUI::ShowFatal(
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
      bd::platform::HostUI::ShowFatal(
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
#if REX_PLATFORM_WIN32 && defined(REBLUE_BUILD_INSTALLER)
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
      REXBD_INFO(
          "  game data:      {}",
          bd::vfs::Paths::FromInstall(cfg->install_root).Game().string());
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
    bd::platform::HostUI::ShowFatal(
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
  bd::platform::HostUI::ShowFatal(
      "reblue - game not installed",
      "No installed game was found. Install reblue with the reBlue launcher, "
      "or pass the installed game directory as the first argument.");
  rex::app::RequestShutdown(1);
  return false;
#endif
}

bool ReblueApp::SetupActive() const {
#if REX_PLATFORM_WIN32 && defined(REBLUE_BUILD_INSTALLER)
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
    bd::platform::HostUI::ShowFatal(
        "Could not start re:Blue",
        "Run " + handoff_exe_->string() + " by hand.");
  }
}

bool ReblueApp::BeginPreTitleUI() {
  if (!CreateDevice()) {
    bd::platform::HostUI::ShowFatal("reblue - renderer init failed",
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

#if REX_PLATFORM_WIN32
  std::string copy_error;
  if (!bd::installer::CopyProgramTo(install_root_, copy_error)) {
    const auto answer = REX_UI()->ShowChoice(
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

  profile_root_ =
      bd::vfs::Paths::FromInstall(install_root_, active_profile_).Profile();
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
      for (rex::SettingBase *setting : REX_SETTINGS().Enumerate()) {
        const std::string &name = setting->GetName();
        if (name.starts_with("app.") || name.starts_with("title."))
          continue;
        (void)setting->Reset();
      }
    } else if (std::filesystem::exists(profile_cfg, ec)) {
      if (auto loaded = REX_SETTINGS().Load(profile_cfg); !loaded)
        REXBD_WARN("config read back failed: {}", loaded.error().message);
    }
    // After the load, not before: it would otherwise put back whatever the
    // rows held when the wizard opened.
    bd::engine::SettingsModel &model = bd::engine::SettingsModel::Get();
    for (const auto &pick : choices.settings) {
      const int row = model.FindRow(pick.page, pick.label);
      if (row >= 0 && model.SetSelectedOption(pick.page, row, pick.option))
        (void)model.Apply(pick.page);
    }
    if (choices.update_check.has_value())
      (void)bd::cvars::Get().update_check.Set(rex::SettingLayer::kRuntime,
                                              *choices.update_check);
    bd::cvars::Get().SetProfile(profile_cfg);
    bd::cvars::Get().Flush();
  }

#if REX_PLATFORM_WIN32
  if (choices.create_shortcut) {
    std::string shortcut_error;
    if (!bd::installer::DesktopShortcut::Create(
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
