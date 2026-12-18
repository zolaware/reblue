/**
 * @file    engine/menus/settings_model.h
 * @brief   Config menu row model: pages, rows, options and their bindings.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <cstddef>
#include <memory>
#include <string>

#include <rex/types.h>
#include <rex/utility.h>

namespace bd::engine {

enum class SettingsPage : int {
  Game = 0,
  UI = 1,
  Video = 2,
  Audio = 3,
  Controls = 4,
  Cheats = 5,
  Extras = 6,
};
inline constexpr int kSettingsPageCount = 7;

// How a row is rendered and driven.
enum class RowUi : int {
  Buttons,     // horizontal strip of value buttons
  Slider,      // continuous fill-bar slider
  SliderSteps, // discrete options presented as a fill-bar slider
  Action,
};

enum class SettingAction { None, Keybinds, ResetCheats };

// The config menus that list a row.
enum class RowSurface : u8 { Both, InGame, Title };

struct SettingsApplied {
  bool display = false; // a display row was written, see KeepDisplay
};

// A page holds the values its rows are given until Apply, and every reader
// shows the held value. A preview row writes through as it is adjusted and
// returns to its earlier value on Discard.
class SettingsModel : public rex::NonCopyable {
public:
  static SettingsModel &Get();

  // Captures the value each restart-bound row starts the run with and clears
  // the held values. Called at startup and at each title restart, before
  // anything can stage a change.
  void Init();

  std::string PageLabel(SettingsPage page) const;

  // True when the page has a row that holds a value, as against a page of rows
  // that each open a screen.
  bool PageEditable(SettingsPage page) const;

  int PendingCount(SettingsPage page) const;

  // Rows this disc has. A row the locale drops (Text Size outside JP/KR/TW/CN,
  // Ruby outside JP) is absent from the count and from every index below, so
  // an index is a position among the visible rows and never needs filtering by
  // the caller.
  size_t Count(SettingsPage page) const;
  std::string Label(SettingsPage page, int index) const;
  std::string Description(SettingsPage page, int index) const;

  // The visible index of the row carrying this label key, or -1 when the page
  // does not have it or the locale dropped it. Lets a surface outside the
  // config menu name the rows it wants instead of holding positions that move.
  int FindRow(SettingsPage page, const char *label) const;

  size_t SlotCount(SettingsPage page) const;

  // Section title at a slot, empty for a slot carrying a row.
  std::string SlotHeader(SettingsPage page, int slot) const;

  // The row a slot carries, or -1 for a section title.
  int SlotToRow(SettingsPage page, int slot) const;

  // Where a row is drawn.
  int RowToSlot(SettingsPage page, int row) const;

  // True when a restart-bound row holds a value other than the one the run
  // started with.
  bool RestartPending() const;

  // Puts every restart-bound row back to the value the run started with.
  void WithdrawRestart();

  // Grays out every restart-bound row, for a surface that cannot act on one.
  // The in-game menu sets this, the title screen clears it. The rows stay in
  // the counts and indices above, so both surfaces page identically and the
  // player can see what the title screen offers.
  void SetRestartDisabled(bool disabled);

  // Lists the rows of one surface beside the rows of both. Each config menu
  // sets its own on mount.
  void SetSurface(RowSurface surface);

  std::string ValueText(SettingsPage page, int index) const;
  bool RestartBound(SettingsPage page, int index) const;
  engine::RowUi RowUi(SettingsPage page, int index) const;
  SettingAction RowAction(SettingsPage page, int index) const;
  bool Disabled(SettingsPage page, int index) const;

  // Discrete rows (Buttons / SliderSteps): option list and selected index.
  int OptionCount(SettingsPage page, int index) const;
  std::string OptionText(SettingsPage page, int index, int option) const;
  int SelectedOption(SettingsPage page, int index) const;
  bool OptionDisabled(SettingsPage page, int index, int option) const;

  // Slider rows (Slider / SliderSteps): current value as a 0..1 fraction for
  // the fill bar.
  double SliderFraction(SettingsPage page, int index) const;

  // Continuous slider rows: value range for direct-set UIs.
  double SliderMin(SettingsPage page, int index) const;
  double SliderMax(SettingsPage page, int index) const;

  // Steps the row's value once in 'dir' (+1/-1): cycles button options
  // (wrapping) or nudges a slider by its step (clamped). Returns true on
  // change.
  bool Cycle(SettingsPage page, int index, int dir);

  // Sets a discrete row to 'option'. Returns true on success.
  bool SetSelectedOption(SettingsPage page, int index, int option);

  // Sets a continuous slider row to 'value' (clamped to the row's range).
  // Returns true on success.
  bool SetSliderValue(SettingsPage page, int index, double value);

  // Writes every held value of the page through its row's binding, in row
  // order, and releases them.
  SettingsApplied Apply(SettingsPage page);

  void Discard(SettingsPage page);
  void DiscardAll();

  // Holds each row's default, for the rows that have one and are not grayed
  // out.
  void ResetPage(SettingsPage page);

  // The display rows the last Apply wrote keep their new values, or go back to
  // the values they had before it.
  void KeepDisplay();
  void RevertDisplay();

private:
  SettingsModel();
  ~SettingsModel();

  struct State;
  std::unique_ptr<State> state_;
};

} // namespace bd::engine
