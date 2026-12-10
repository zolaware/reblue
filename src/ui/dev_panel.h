/**
 * @file    ui/dev_panel.h
 * @brief   The dev panel: a tab for every db collection, each listing the
 *          rows and showing the selected row's fields. The skill tab edits a
 *          db.skill:Add definition and applies it to the running
 *          game.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <array>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <rex/types.h>
#include <rex/ui/ui_system.h>

struct ImGuiIO;

namespace bd::engine {
struct BrowseSnapshot;
struct PanelSnapshot;
class HostKeyboardClaim;
class HostPointerClaim;
} // namespace bd::engine

namespace bd::ui {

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

  // Any thread. Opens the panel when it is closed and closes it when open.
  static void Toggle();

  // UI thread. The live panel, null before the overlay is created.
  static DevPanel *Get() { return instance_; }

  // UI thread. Closes the panel and clears the rows of the title that
  // unloaded.
  void Reset();

private:
  static inline DevPanel *instance_ = nullptr;

  struct Editor;

  struct RowView {
    std::string id;
    std::string name;
    std::string search;
    u32 number = 0;
    u32 file = 0;
    bool added = false;
    bool changed = false;
  };

  enum class Filter : u8 { All, Added, Changed };

  void SetOpen(bool open);
  void SelectTab(std::string_view collection);
  void Rebuild();
  void Refilter();
  void Sort(u32 column, bool ascending);
  void DrawBody();
  void DrawList(float width, float height);
  void DrawRow(float height);
  void DrawStatus();

  rex::ui::IUISystem &ui_;
  bool open_ = false;
  std::unique_ptr<engine::HostPointerClaim> pointer_;
  std::unique_ptr<engine::HostKeyboardClaim> keyboard_;

  std::string tab_;
  std::shared_ptr<const engine::BrowseSnapshot> snapshot_;
  u64 viewSerial_ = 0;
  u64 filesHash_ = 0;
  std::vector<RowView> views_;
  std::vector<u32> visible_;
  std::array<char, 128> search_{};
  std::string searchApplied_;
  Filter filter_ = Filter::All;
  Filter filterApplied_ = Filter::All;
  u32 sortColumn_ = 0;
  bool sortAscending_ = true;
  std::optional<u32> selected_;
  std::string selectedId_;
  bool selectionChanged_ = false;
  std::unique_ptr<Editor> editor_;
};

} // namespace bd::ui
