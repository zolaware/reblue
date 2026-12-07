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
#include <string>

#include <rex/types.h>

namespace bd::engine {

enum class Action : int;
enum class ActionContext : u8;

enum class SettingsPage : int {
  Gameplay = 0,
  Display = 1,
  Graphics = 2,
  Audio = 3,
  Controls = 4,
};
inline constexpr int kSettingsPageCount = 5;

// How a row is rendered and driven.
enum class RowUi : int {
  Buttons,     // horizontal strip of value buttons
  Slider,      // continuous fill-bar slider
  SliderSteps, // discrete options presented as a fill-bar slider
  Action,
};

enum class SettingAction { None, Keybinds };

// The config menus that list a row.
enum class RowSurface : u8 { Both, InGame, Title };

std::string SettingsPageLabel(SettingsPage page);

// Rows this disc actually has. A row the locale drops (Text Size outside
// JP/KR/TW/CN, Ruby outside JP) is absent from the count and from every index
// below, so an index is a position among the visible rows and never needs
// filtering by the caller.
size_t SettingsCount(SettingsPage page);
std::string SettingsLabel(SettingsPage page, int index);
std::string SettingsDescription(SettingsPage page, int index);

// The visible index of the row carrying this label key, or -1 when the page
// does not have it or the locale dropped it. Lets a surface outside the config
// menu name the rows it wants instead of holding positions that move.
int SettingsFindRow(SettingsPage page, const char *label);

size_t SettingsSlotCount(SettingsPage page);

// Section title at a slot, empty for a slot carrying a row.
std::string SettingsSlotHeader(SettingsPage page, int slot);

// The row a slot carries, or -1 for a section title.
int SettingsSlotToRow(SettingsPage page, int slot);

// Where a row is drawn.
int SettingsRowToSlot(SettingsPage page, int row);

// Records the value each restart-bound row starts the run with. Called once at
// startup, before anything can stage a change.
void SettingsInit();

// True when a restart-bound row holds a value other than the one the run
// started with.
bool SettingsRestartPending();

// Puts every restart-bound row back to the value the run started with.
void SettingsWithdrawRestart();

// Grays out every restart-bound row, for a surface that cannot act on one.
// The in-game menu sets this, the title screen clears it. The rows stay in
// the counts and indices above, so both surfaces page identically and the
// player can see what the title screen offers.
void SettingsDisableRestartRows(bool disable);

// Lists the rows of one surface beside the rows of both. Each config menu sets
// its own on mount.
void SettingsSetSurface(RowSurface surface);

std::string SettingsValueText(SettingsPage page, int index);
bool SettingsRestartBound(SettingsPage page, int index);

RowUi SettingsRowUi(SettingsPage page, int index);

SettingAction SettingsRowAction(SettingsPage page, int index);

// True when any row on the page is restart-bound (footnote visibility).
bool SettingsPageHasRestart(SettingsPage page);

bool SettingsDisabled(SettingsPage page, int index);

// Discrete rows (Buttons / SliderSteps): option list and selected index.
int SettingsOptionCount(SettingsPage page, int index);
std::string SettingsOptionText(SettingsPage page, int index, int option);
int SettingsSelectedOption(SettingsPage page, int index);

bool SettingsOptionDisabled(SettingsPage page, int index, int option);

// Slider rows (Slider / SliderSteps): current value as a 0..1 fraction for
// the fill bar.
double SettingsSliderFraction(SettingsPage page, int index);

// Continuous slider rows: value range for direct-set UIs.
double SettingsSliderMin(SettingsPage page, int index);
double SettingsSliderMax(SettingsPage page, int index);

// Step the setting's value one step in 'dir' (+1/-1): cycles button options
// (wrapping) or nudges a slider by its step (clamped). Returns true on change.
bool CycleSetting(SettingsPage page, int index, int dir);

// Set a discrete row directly to 'option'. Returns true on success.
bool SetSelectedOption(SettingsPage page, int index, int option);

// Set a continuous slider row directly to 'value' (clamped to the row's
// range). Returns true on success.
bool SetSliderValue(SettingsPage page, int index, double value);

enum class BindCell : u8 { Blank, Header, Button, AxisKey, Overlay };

struct BindEntry {
  BindCell cell = BindCell::Blank;
  engine::ActionContext context{};
  engine::Action action{};
  int direction = -1;
  int overlay = -1;

  bool Bindable() const {
    return cell == BindCell::Button || cell == BindCell::AxisKey ||
           cell == BindCell::Overlay;
  }

  static int GridRows();
  static std::string PageLabel(int page);
  static BindEntry At(int page, int slot);
  static bool ChipAccepts(int chip, const std::string &token);
  static bool ResetAll();

  std::string Label() const;
  std::string ChipToken(int chip) const;
  std::string ChipLegend(int chip) const;
  bool ChipFixed(int chip) const;
  bool SetChip(int chip, const std::string &token, std::string *removed) const;
  bool ClearChip(int chip) const;
};

inline constexpr int kBindKeyChips = 2;
inline constexpr int kBindPadChip = kBindKeyChips;
inline constexpr int kBindChipCount = kBindKeyChips + 1;

inline constexpr int kBindPageCount = 2;

} // namespace bd::engine
