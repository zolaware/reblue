/**
 * @file    engine/menus/settings_rows.h
 * @brief   The row tables behind the config menu: what a row is, and how one
 *          binds to the value it shows.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include "engine/menus/settings_model.h"

#include <rex/setting.h>

namespace bd::engine {

// The rows whose options are not known at compile time: Language narrows to
// what the install declared, VoiceLanguage to the voice tracks it carries.
enum class SettingSpecial { None, Language, VoiceLanguage, Monitor };

struct SettingOption {
  const char *text; // notation ("1280x720", "4x"), used when key is null
  double num;       // numeric form: matches the current value, and is what a
                    // Settings binding writes
  const char *value = nullptr; // the text a setText binding writes
  const char *key = nullptr;   // catalog key, wins over text
  double num2 = 0;             // paired second value for a setPair binding
};

// Language rows match by code, not by number, so num carries the BD locale id.

// A row reads and writes through one binding, for reblue's settings and the
// SDK's alike.
//
// A row reads through get. It writes through exactly one of three forms, which
// WriteValue resolves in this order: setPair, setText, set. SettingRow two is
// not a merge, it is the earlier one winning and the later one never firing.
struct SettingBinding {
  double (*get)() = nullptr;
  bool (*set)(double) = nullptr;
  bool (*setPair)(double, double) = nullptr; // two values, one row
  bool (*setText)(const char *) = nullptr;   // string-valued rows (Language)
};

struct SettingRow {
  const char *label;
  const char *group = nullptr;
  const char *desc = nullptr;
  SettingBinding binding;
  RowUi ui = RowUi::Buttons;
  const SettingOption *options = nullptr; // Buttons and SliderSteps
  int count = 0;                   // Buttons and SliderSteps
  // The setting a restart-bound row stages for the next start, null on every
  // other row.
  rex::SettingBase *(*restart)() = nullptr;
  double smin = 0, smax = 0, sstep = 0; // Slider
  const char *sfmt = "%.2f";            // slider value/write format
  bool windowedGated = false;
  // Grays out one option while the row itself stays active. Cycling steps over
  // a grayed-out option rather than stopping on it.
  bool (*optionDisabled)(const SettingOption &) = nullptr;
  SettingSpecial special = SettingSpecial::None;
  // The disc does not have this row at all. The guest's own removal pass is
  // Camp__Config__MainTask__BuildRows and these predicates mirror its
  // conditions.
  bool (*hidden)() = nullptr;
  // InGame for a value of the loaded save.
  RowSurface surface = RowSurface::Both;
  SettingAction action = SettingAction::None;
};

struct SettingsPageTable {
  const char *label;
  const SettingRow *items;
  int count;
};

// The rows of one page, in sidebar order.
const SettingsPageTable &SettingsRowTable(SettingsPage page);

} // namespace bd::engine
