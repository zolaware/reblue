/**
 * @file    ui/dev_panel/dev_panel.h
 * @brief   The dev panel: a tab for every db collection, each listing the
 *          rows and showing the selected row's fields. The skill tab edits a
 *          db.skill:Add definition and applies it to the running
 *          game. The search points tab edits the loaded stage's search
 *          points in place.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <memory>
#include <string>
#include <string_view>

#include <rex/types.h>
#include <rex/ui/ui_system.h>

#include "engine/engine.h"

struct ImGuiIO;

namespace bd::ui {

class RowList;
class SearchPointsTab;
class SkillEditor;

// Everything here runs on the UI thread. The rows come from snapshots the
// engine thread takes when a tab is opened or Refresh is pressed, and the
// panel never reads engine memory or touches a Lua state. A check, a save, an
// apply or a give is a request the engine thread carries out at its next mod
// step.
class DevPanel final : public rex::ui::DialogBase {
public:
  static constexpr std::string_view kName = "dev_panel";

  explicit DevPanel(rex::ui::IUISystem &ui);
  ~DevPanel();

  bool Draw(ImGuiIO &io) override;
  bool WantsExclusiveInput() const override { return true; }

  // Binds the dev panel action to Toggle, available in devmode.
  static void Init();

  // Any thread. Opens the panel when it is closed and closes it when open.
  static void Toggle();

  // UI thread. The live panel, null before the overlay is created.
  static DevPanel *Get() { return instance_; }

  // UI thread. Closes the panel and clears the rows of the title that
  // unloaded.
  void Reset();

private:
  static inline DevPanel *instance_ = nullptr;

  void SetOpen(bool open);
  void SelectTab(std::string_view collection);
  void DrawBody();
  void DrawSearchPoints();
  void DrawStatus();

  rex::ui::IUISystem &ui_;
  bool open_ = false;
  std::unique_ptr<engine::HostPointerClaim> pointer_;
  std::unique_ptr<engine::HostKeyboardClaim> keyboard_;

  std::string tab_;
  u64 filesHash_ = 0;
  std::unique_ptr<RowList> rows_;
  std::unique_ptr<SkillEditor> editor_;
  std::unique_ptr<SearchPointsTab> searchPoints_;
};

} // namespace bd::ui
