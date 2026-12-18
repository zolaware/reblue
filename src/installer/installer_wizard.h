/**
 * @file    installer/installer_wizard.h
 * @brief   First-run installer wizard: disc selection, validation, and copy.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <array>
#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>

struct ImGuiContext;
struct ImTextureData;
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include <rex/ui/ui_system.h>

#include "installer/disc_install.h"
#include "installer/install_config.h"
#include "vfs/vfs.h"

struct ImFont;
struct ImFontAtlas;

namespace bd::engine {
enum class SettingsPage : int;
} // namespace bd::engine

namespace bd::installer {

// A row the options page set, named by its catalog key rather than its index
// so the replay finds it wherever the row sits.
struct SettingPick {
  engine::SettingsPage page;
  const char *label;
  int option;
};

// Only a touched row is persisted into the profile config. create_shortcut
// and reset_config are plain bools rather than optional: unlike the two
// above, an untouched checkbox means "do nothing," not "leave it alone."
struct WizardChoices {
  // The options page writes live so the rows read back what was picked, but
  // the profile config is loaded after the wizard closes and would overwrite
  // that. These are replayed once it has.
  std::vector<SettingPick> settings;
  std::optional<bool> update_check;
  bool create_shortcut = false;
  bool reset_config = false;
};

class InstallerWizard : public rex::ui::DialogBase {
public:
  static void InitFonts(ImFontAtlas *atlas);

  // completed=true: install finished, cfg valid. completed=false: cancel/error.
  using CompletionCallback = std::function<void(
      bool completed, const InstallConfig &cfg, const WizardChoices &choices)>;

  // repair=true: an install already exists, so pre-fill its dir and copy only
  // the files missing from it (see Installer::RunAsync). existing != nullptr in
  // repair mode: its disc fingerprints are reused so the user can finish
  // without re-selecting the DVDs.
  InstallerWizard(const std::filesystem::path &default_install_dir, bool repair,
                  const InstallConfig *existing, CompletionCallback on_done);
  ~InstallerWizard();

  bool Draw(ImGuiIO &io) override;

private:
  // Content is what to install, Options is how it runs. Splitting them is
  // what keeps either from being a column of stacked boxes.
  enum class Page { Content, Options, Installing, RebuildingIndex, Done };

  void DrawContent();
  void DrawOptions();
  void DrawDiscs();
  void DrawLanguages();
  void DrawDLCSection();
  void DrawPreferences();
  void DrawFooter();
  // Draws the config menu's own row, found by its catalog key.
  void DrawSettingRow(engine::SettingsPage page, const char *label);
  void RecordPick(engine::SettingsPage page, const char *label, int option);
  void DrawInstalling();
  void DrawRebuildingIndex();
  void DrawDone();

  void PickSource();
  void AddSource(const std::filesystem::path &file);
  void RemoveSource(int index);
  void PickInstallDir();
  // Holds a repair to the set of the install in install_dir_, and removes
  // the discs added before when they are from another set.
  void TargetInstall();
  void SetPortable(bool portable);
  void DrawInstallMode();
  bool AllDiscsFilled() const;
  bool InputsReady() const;
  void RefreshLanguageChoices();
  InstallSelection BuildSelection() const;
  void StartInstall();
  void StartIndexRebuild();
  void Finish(bool completed);

  void InitDLCCatalog();
  void PickAndInstallDLC();

  static void DrawTitle(const char *text);
  static void SectionHeader(const char *text);
  static void PathLine(const std::string &text, bool dim);
  static void DirectoryRow(const char *heading, const char *sublabel,
                           const std::filesystem::path &path, const char *id,
                           const std::function<void()> &on_change);

  // Pushed only while the wizard draws, so other overlays keep the default font.
  static inline ImFont *body_font_ = nullptr;
  static inline ImFont *title_font_ = nullptr;
  static inline ImFont *path_font_ = nullptr;

  CompletionCallback on_done_;
  bool finished_ = false;
  bool repair_ = false; // existing install detected: verify + copy missing only
  std::optional<InstallConfig> existing_;
  InstallConnector connector_ = kPlatformConnector;
  bool portable_allowed_ = false;
  std::filesystem::path picked_dir_;

  // An ImGui user texture, which the overlay renderer uploads on first draw.
  std::unique_ptr<ImTextureData> background_texture_;
  ImGuiContext *background_context_ = nullptr;
  bool background_tried_ = false;

  Page page_ = Page::Content;

  struct DiscSlot {
    std::filesystem::path source;
    std::string fingerprint;
    vfs::BootLanguages languages;
    bool Filled() const { return !source.empty(); }
  };
  std::array<DiscSlot, kDiscCount> discs_;
  DiscSet disc_set_{kGameInstallSectionDigests};
  std::string sources_status_;

  vfs::BootLanguages disc_langs_;
  std::vector<LanguageChoice> lang_picks_;
  bool movies_ = true;

  std::filesystem::path
      install_dir_; // install_dir/{game,user} created at install time
  std::string install_status_;

  WizardChoices choices_;
  // Checkbox state, seeded from the live settings.
  bool update_check_ = false;
  bool create_shortcut_ = false;
  bool reset_config_ = false;

  InstallProgress progress_;
  std::thread install_thread_;
  std::string done_message_;
  bool done_success_ = false;

  std::atomic<bool> index_rebuild_done_{false};
  std::thread index_rebuild_thread_;

  struct DlcResult {
    bool ok;
    std::string message;
  };
  std::vector<DlcResult> dlc_results_;
};

} // namespace bd::installer
