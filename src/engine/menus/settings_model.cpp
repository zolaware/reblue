/**
 * @file    engine/menus/settings_model.cpp
 * @brief   Config menu row model implementation.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "engine/menus/settings_model.h"
#include "core/i18n.h"
#include "core/logging.h"
#include "core/cvar_table.h"
#include "core/settings.h"
#include "engine/menus/settings_rows.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>


#include "engine/input/actions.h"
#include "engine/input/binding_registry.h"
#include "engine/language.h"
#include "platform/platform.h"
#include "ui/ui.h"

#include <rex/ui/window.h>
#include <rex/module.h>
#include <rex/ui/ui_system.h>
#include <rex/hid/input_system.h>

namespace bd::engine {
namespace {

// An empty key stays empty: that is how a row with no hint is spelled.
std::string Localized(const char *key) {
  return (key && *key) ? i18n::Text(key) : std::string();
}

// A row can word a shared option its own way, such as a feminine On. The key is
// the label key with "label" replaced by the option key's last part. It counts
// only in a language with a line for it, and other languages keep the shared
// word.
std::string OptionLabel(const SettingRow &s, const SettingOption &o) {
  if (!o.key)
    return o.text ? o.text : "";
  constexpr std::string_view kLabelSuffix = ".label";
  const std::string_view label = s.label ? s.label : "";
  if (label.ends_with(kLabelSuffix)) {
    const std::string_view key = o.key;
    const size_t dot = key.rfind('.');
    std::string own(label.substr(0, label.size() - kLabelSuffix.size() + 1));
    own.append(dot == std::string_view::npos ? key : key.substr(dot + 1));
    if (own != key && i18n::HasText(own))
      return i18n::Text(own);
  }
  return i18n::Text(o.key);
}

const SettingsPageTable &Table(SettingsPage page) { return SettingsRowTable(page); }

bool s_disableRestart = false;
RowSurface s_surface = RowSurface::Title;

// What each restart-bound setting held when the run started.
struct RestartStart {
  rex::SettingBase *setting;
  rex::SettingEntry start;
};
std::vector<RestartStart> s_restartStarts;

bool Shown(const SettingRow &s) {
  return (s.surface == RowSurface::Both || s.surface == s_surface) &&
         (!s.hidden || !s.hidden());
}

// An index is a position among the rows this disc has, so a locale-dropped row
// is not merely skipped by callers, it is not addressable at all.
const SettingRow *Find(SettingsPage page, int index) {
  if (index < 0)
    return nullptr;
  const auto &table = Table(page);
  for (int i = 0; i < table.count; ++i) {
    if (!Shown(table.items[i]))
      continue;
    if (index-- == 0)
      return &table.items[i];
  }
  return nullptr;
}

bool InRange(SettingsPage page, int index) {
  return Find(page, index) != nullptr;
}

// A page's drawn slots: the section titles its rows name, interleaved with the
// rows themselves. Rebuilt whenever the locale drops or restores a row or the
// surface changes, which are the only things that move them.
struct PageSlots {
  static constexpr int kMaxSlots = 48;
  const char *header[kMaxSlots] = {}; // section key, null on a row slot
  int row[kMaxSlots] = {};            // model index, -1 on a title
  int slot[kMaxSlots] = {};           // model index to slot
  int count = 0;
  int rows = -1; // forces the first build
  // Both surfaces can list the same number of rows in different groups.
  RowSurface surface = RowSurface::Both;
};

const PageSlots &Slots(SettingsPage page) {
  static PageSlots cache[kSettingsPageCount];
  PageSlots &p = cache[static_cast<int>(page)];
  const SettingsPageTable &table = Table(page);
  const int rows = static_cast<int>(SettingsCount(page));
  if (p.rows == rows && p.surface == s_surface)
    return p;

  p.count = 0;
  const char *open = nullptr;
  int row = 0;
  for (int i = 0; i < table.count && p.count + 1 < PageSlots::kMaxSlots; ++i) {
    const SettingRow &s = table.items[i];
    if (!Shown(s))
      continue;
    if (s.group && (!open || std::strcmp(s.group, open) != 0)) {
      open = s.group;
      p.header[p.count] = s.group;
      p.row[p.count] = -1;
      ++p.count;
    }
    p.header[p.count] = nullptr;
    p.row[p.count] = row;
    p.slot[row] = p.count;
    ++p.count;
    ++row;
  }
  p.rows = rows;
  p.surface = s_surface;
  return p;
}

const SettingRow &At(SettingsPage page, int index) { return *Find(page, index); }

bool Windowed() {
  auto *ui = REX_INTERFACE(rex::ui::IUISystem);
  return !ui || !ui->GetSettings().fullscreen.Get();
}

// Menu spelling of one bind token. The cvar stores rex's canonical key names
// (rex::ParseVirtualKey), which read as words rather than as the key legend
// a player is looking for, so punctuation shows its printed character and the
// long names shorten to what fits on a keycap.
struct KeyAlias {
  const char *name;
  const char *legend;
};

constexpr KeyAlias kKeyAliases[] = {
    {"Backtick", "`"},
    {"Minus", "-"},
    {"Plus", "="},
    {"Comma", ","},
    {"Period", "."},
    {"Semicolon", ";"},
    {"Slash", "/"},
    {"Backslash", "\\"},
    {"LBracket", "["},
    {"RBracket", "]"},
    {"Quote", "'"},
    {"Return", "Enter"},
    {"Backspace", "Bksp"},
    {"Escape", "Esc"},
    {"Delete", "Del"},
    {"Insert", "Ins"},
    {"PageUp", "PgUp"},
    {"PageDown", "PgDn"},
    {"CapsLock", "Caps"},
    {"NumLock", "NumLk"},
    {"ScrollLock", "ScrLk"},
    {"PrintScreen", "PrtSc"},
    {"Numpad0", "Num 0"},
    {"Numpad1", "Num 1"},
    {"Numpad2", "Num 2"},
    {"Numpad3", "Num 3"},
    {"Numpad4", "Num 4"},
    {"Numpad5", "Num 5"},
    {"Numpad6", "Num 6"},
    {"Numpad7", "Num 7"},
    {"Numpad8", "Num 8"},
    {"Numpad9", "Num 9"},
    {"NumpadPlus", "Num +"},
    {"NumpadMinus", "Num -"},
    {"NumpadStar", "Num *"},
    {"NumpadSlash", "Num /"},
    {"NumpadEnter", "Num Enter"},
    {"PadA", "A"},
    {"PadB", "B"},
    {"PadX", "X"},
    {"PadY", "Y"},
    {"PadLB", "LB"},
    {"PadRB", "RB"},
    {"PadLT", "LT"},
    {"PadRT", "RT"},
    {"PadStart", "Start"},
    {"PadBack", "Back"},
    {"PadLS", "L3"},
    {"PadRS", "R3"},
    {"PadDUp", "Pad Up"},
    {"PadDDown", "Pad Down"},
    {"PadDLeft", "Pad Left"},
    {"PadDRight", "Pad Right"},
    {"LStick", "L Stick"},
    {"RStick", "R Stick"},
    {"LStickUp", "L Up"},
    {"LStickDown", "L Down"},
    {"LStickLeft", "L Left"},
    {"LStickRight", "L Right"},
    {"RStickUp", "R Up"},
    {"RStickDown", "R Down"},
    {"RStickLeft", "R Left"},
    {"RStickRight", "R Right"},
    {"WheelUp", "Wheel Up"},
    {"WheelDown", "Wheel Dn"},
};

using Ctx = engine::ActionContext;

constexpr Ctx kExploration[] = {Ctx::Field, Ctx::Battle, Ctx::Mechat};
constexpr Ctx kMenus[] = {Ctx::General, Ctx::CampMenu, Ctx::MapMenu,
                          Ctx::Config};
constexpr Ctx kSystem[] = {Ctx::Misc, Ctx::System};

struct BindGroup {
  const char *labelKey;
  std::span<const Ctx> sections;
};

constexpr BindGroup kBindGroups[] = {
    {"settings.binds.group_exploration", kExploration},
    {"settings.binds.group_menus", kMenus},
    {"settings.binds.group_system", kSystem},
};
static_assert(std::size(kBindGroups) == kBindGroupCount);

constexpr const char *kBindDeviceKeys[kBindDeviceCount] = {
    "settings.binds.device_keyboard", "settings.binds.device_controller"};

const char *BindSectionKey(Ctx context) {
  switch (context) {
  case Ctx::Field:
    return "settings.binds.field";
  case Ctx::General:
    return "settings.binds.general";
  case Ctx::CampMenu:
    return "settings.binds.camp_menu";
  case Ctx::MapMenu:
    return "settings.binds.map_menu";
  case Ctx::Battle:
    return "settings.binds.battle";
  case Ctx::Misc:
    return "settings.binds.misc";
  case Ctx::Config:
    return "settings.binds.config";
  case Ctx::Mechat:
    return "settings.binds.mechat";
  case Ctx::System:
    return "settings.binds.system";
  }
  return "";
}

constexpr const char *kAxisDirectionKeys[rex::hid::kAxisDirections] = {
    "settings.binds.axis_up", "settings.binds.axis_down",
    "settings.binds.axis_left", "settings.binds.axis_right"};
struct AxisKeyLabel {
  engine::Action action;
  int direction;
  const char *key;
};

constexpr AxisKeyLabel kAxisKeyLabels[] = {
    {engine::Action::Move, 0, "settings.binds.move_forward"},
    {engine::Action::Move, 1, "settings.binds.move_backward"},
};

constexpr const char *kStickDirectionNames[rex::hid::kAxisDirections] = {
    "Up", "Down", "Left", "Right"};

struct OverlayBind {
  const char *setting;
  const char *labelKey;
};

constexpr OverlayBind kOverlayBinds[] = {
    {"ui.bind.console", "settings.action.console"},
    {"ui.bind.settings", "settings.action.settings_overlay"},
    {"ui.bind.achievements", "settings.action.achievements_overlay"},
};

constexpr int kOverlayBindCount = static_cast<int>(std::size(kOverlayBinds));

const OverlayBind *OverlayOf(const BindEntry &entry) {
  if (entry.cell != BindCell::Overlay || entry.overlay < 0 ||
      entry.overlay >= kOverlayBindCount)
    return nullptr;
  return &kOverlayBinds[entry.overlay];
}

std::optional<engine::Source> OverlaySource(const OverlayBind &bind) {
  const std::string text = CvarGet(bind.setting);
  if (text.empty())
    return std::nullopt;
  const auto source =
      REX_INTERFACE(rex::hid::IInputSystem)->ParseInputSource(text);
  if (!source)
    return std::nullopt;
  return *source;
}

int OverlayHolding(const engine::Source &source, int except) {
  for (int i = 0; i < kOverlayBindCount; ++i) {
    if (i == except)
      continue;
    const auto held = OverlaySource(kOverlayBinds[i]);
    if (held && rex::IsSameInput(*held, source))
      return i;
  }
  return -1;
}

std::string SourceText(const engine::Source *source) {
  return source ? REX_INTERFACE(rex::hid::IInputSystem)->InputSourceToString(
                      *source)
                : std::string();
}

void AppendBindSection(std::vector<BindEntry> &column, Ctx context) {
  column.push_back({.cell = BindCell::Header, .context = context});
  for (int i = 0; i < engine::kActionCount; ++i) {
    const auto action = static_cast<engine::Action>(i);
    const engine::ActionDesc &desc = engine::Describe(action);
    if (desc.context == context && desc.axis == engine::AxisPair::None)
      column.push_back(
          {.cell = BindCell::Button, .context = context, .action = action});
  }
  for (int i = 0; i < engine::kActionCount; ++i) {
    const auto action = static_cast<engine::Action>(i);
    const engine::ActionDesc &desc = engine::Describe(action);
    if (desc.context != context || desc.axis == engine::AxisPair::None)
      continue;
    for (int dir = 0; dir < rex::hid::kAxisDirections; ++dir)
      column.push_back({.cell = BindCell::AxisKey,
                        .context = context,
                        .action = action,
                        .direction = dir});
  }
  if (context != Ctx::System)
    return;
  for (int i = 0; i < kOverlayBindCount; ++i)
    column.push_back(
        {.cell = BindCell::Overlay, .context = context, .overlay = i});
}

struct BindList {
  std::vector<BindEntry> entries;
  int groupSlot[kBindGroupCount] = {};
};

const BindList &Binds() {
  static const BindList list = [] {
    BindList out;
    for (int g = 0; g < kBindGroupCount; ++g) {
      out.groupSlot[g] = static_cast<int>(out.entries.size());
      for (const Ctx context : kBindGroups[g].sections)
        AppendBindSection(out.entries, context);
    }
    return out;
  }();
  return list;
}

bool PadSource(const engine::Source &source) {
  return source.type == engine::SourceKind::kPadButton ||
         source.type == engine::SourceKind::kPadAxes;
}

void RemoveSource(engine::Action owner, const engine::Source &taken) {
  engine::Bindings &binds = engine::Bindings::Get();
  std::vector<engine::Source> kept;
  for (const engine::Source &held : binds.Sources(owner)) {
    if (!rex::IsSameInput(held, taken))
      kept.push_back(held);
  }
  binds.SetSources(owner, kept);
  REXBD_DEBUG("config {} lost {}", engine::ToString(owner), SourceText(&taken));
}

void NoteRemoved(std::string *notice, std::string_view label) {
  if (!notice)
    return;
  if (!notice->empty())
    notice->append(", ");
  notice->append(label);
}

bool PadChip(int chip) { return chip >= kBindPadChip; }

int ChipSource(const BindEntry &entry, int chip) {
  const std::vector<engine::Source> sources =
      engine::Bindings::Get().Sources(entry.action);
  const int count = static_cast<int>(sources.size());
  switch (entry.cell) {
  case BindCell::Button: {
    const bool pad = PadChip(chip);
    int nth = pad ? chip - kBindPadChip : chip;
    for (int i = 0; i < count; ++i) {
      if (PadSource(sources[i]) == pad && nth-- == 0)
        return i;
    }
    return -1;
  }
  case BindCell::AxisKey:
    if (chip < 0 || chip >= kBindKeyChips)
      return -1;
    for (int i = 0; i < count; ++i)
      if (sources[i].axis_slot ==
          rex::hid::GetAxisSlot(static_cast<u8>(entry.direction),
                                static_cast<u8>(chip)))
        return i;
    return -1;
  default:
    return -1;
  }
}

std::string KeyDisplay(const std::string &token) {
  // A bind on the '+' key is spelled Plus, so a '+' can only be a separator.
  size_t sep = token.find_last_of('+');
  std::string key = sep == std::string::npos ? token : token.substr(sep + 1);
  for (const KeyAlias &a : kKeyAliases) {
    if (key == a.name)
      return (sep == std::string::npos ? std::string()
                                       : token.substr(0, sep + 1)) +
             a.legend;
  }
  return token;
}

// === Language list (SettingSpecial::Language) ===
// Narrows to the languages BD's boot config declared, which BD only parses once
// the guest boots.

constexpr u32 kNoLocale = 0xFFFFFFFFu;

// The language setting holds a boot config code, and platform accepts the ISO
// aliases ('en', 'ja', 'ko', 'pt') that BD's own codes do not.
u32 LocaleOfCode(std::string_view code) {
  const u32 xlang = platform::XLanguageFromCode(code);
  return xlang ? engine::Locale::FromXLanguage(xlang).Id() : kNoLocale;
}

struct LangList {
  SettingOption opts[1 + engine::kLocaleCount] = {};
  std::string
      codes[1 + engine::kLocaleCount]; // stable storage for SettingOption::value
  std::string autoText;                // composed, so it is text and not a key
  int count = 0;
  bool builtValid = false; // built from a parsed boot config
  std::string builtCode;
  u32 builtLocale = 0;
};

const char *LocaleKey(u32 locale) {
  return locale < engine::kLocaleCount ? i18n::kLocales[locale].nameKey.data()
                                       : "";
}

const LangList &Langs() {
  static LangList list;
  const std::string cur = bd::cvars::Get().language.Get();
  const u32 uiLocale = i18n::CurrentLocale();
  if (list.builtValid && list.builtCode == cur && list.builtLocale == uiLocale)
    return list;

  const engine::Language language;
  // Before the guest has parsed the boot config there is nothing to narrow
  // by, so offer everything rather than an empty row.
  u32 mask =
      language ? language.AvailableMask() : (1u << engine::kLocaleCount) - 1;
  const u32 curLocale = LocaleOfCode(cur);
  if (curLocale != kNoLocale)
    mask |= 1u << curLocale; // never hide what is already set

  // Auto reports the locale the guest actually latched, so a boot config
  // fallback shows up instead of the language that was asked for.
  const u32 autoLocale =
      language
          ? language.Current().Id()
          : engine::Locale::FromXLanguage(platform::DetectOsXLanguage()).Id();
  list.autoText = i18n::Fmt("settings.gameplay.ui_language.auto",
                            i18n::Text(LocaleKey(autoLocale)));
  list.codes[0] = "auto";
  list.opts[0] = {
      .text = list.autoText.c_str(), .num = 0, .value = list.codes[0].c_str()};
  list.count = 1;

  for (u32 i = 0; i < engine::kLocaleCount; ++i) {
    if (!(mask & (1u << i)))
      continue;
    list.codes[list.count] = engine::Locale(i).CodeLower();
    list.opts[list.count] = {.num = static_cast<double>(i),
                             .value = list.codes[list.count].c_str(),
                             .key = LocaleKey(i)};
    ++list.count;
  }

  list.builtValid = static_cast<bool>(language);
  list.builtCode = cur;
  list.builtLocale = uiLocale;
  return list;
}

// === Voice list (SettingSpecial::VoiceLanguage) ===
// bd_boot.ini's [Voice] section, which BD numbers from one and the game itself
// offers on its load screen alone. The tracks are named by the locale
// names the catalog already carries, so the options hold keys and the list has
// nothing to rebuild when the UI language changes.

struct VoiceList {
  SettingOption opts[engine::kLocaleCount] = {};
  int count = 0;
  int builtCount = -1;
};

const VoiceList &Voices() {
  static VoiceList list;
  const engine::Language language;
  const int voices = std::min(static_cast<int>(language.VoiceCount()),
                              static_cast<int>(engine::kLocaleCount));
  if (list.builtCount == voices)
    return list;

  list.count = 0;
  for (int type = 1; type <= voices; ++type) {
    const u32 voice = language.VoiceLocale(type).Id();
    if (voice >= engine::kLocaleCount)
      continue;
    list.opts[list.count++] = {.num = static_cast<double>(type),
                               .key = LocaleKey(voice)};
  }

  list.builtCount = voices;
  return list;
}

// === Monitor list (SettingSpecial::Monitor) ===
// Numbered the way the SDK's monitor cvar numbers displays: zero is whichever
// one the host would have picked, then its enumeration order from one.

struct MonitorList {
  // The monitor cvar's own ceiling.
  static constexpr int kMaxDisplays = 16;
  SettingOption opts[1 + kMaxDisplays] = {};
  std::string texts[1 + kMaxDisplays]; // stable storage for SettingOption::text
  int count = 0;
  int builtDisplays = -1;
};

const MonitorList &Monitors() {
  static MonitorList list;
  const auto found = REX_INTERFACE(rex::ui::IUISystem)->GetDisplays();
  const int displays = std::min(static_cast<int>(found.size()),
                                MonitorList::kMaxDisplays);
  if (list.builtDisplays == displays)
    return list;

  list.opts[0] = {.num = 0, .key = "opt.auto"};
  list.count = 1;

  for (int i = 1; i <= displays; ++i) {
    const std::string &name = found[static_cast<size_t>(i - 1)].name;
    list.texts[i] = name.empty()
                        ? std::to_string(i)
                        : std::to_string(i) + ": " + name;
    list.opts[i] = {.text = list.texts[i].c_str(),
                    .num = static_cast<double>(i)};
    ++list.count;
  }

  list.builtDisplays = displays;
  return list;
}

// One display leaves the row nothing to choose between, so it grays out the
// way a keybind row does without its mode.
bool SingleDisplay() {
  return REX_INTERFACE(rex::ui::IUISystem)->GetDisplays().size() <= 1;
}

// A write of the value a setting already holds notifies nobody, so the window
// is sized from the display settings again after the display rows change.
void ApplyWindowSize() {
  if (auto *ui = REX_INTERFACE(rex::ui::IUISystem))
    ui->ApplyWindowSize();
}

// === Window size list (SettingSpecial::WindowSize) ===
// The display bounds and a window size are both in the host's window
// coordinates, so the two compare directly whatever the display scale.

int ShownIndex(const SettingRow &s);

const SettingRow *MonitorRow() {
  for (int p = 0; p < kSettingsPageCount; ++p) {
    const SettingsPageTable &table = Table(static_cast<SettingsPage>(p));
    for (int i = 0; i < table.count; ++i)
      if (table.items[i].special == SettingSpecial::Monitor)
        return &table.items[i];
  }
  return nullptr;
}

// The display the Monitor row shows, held or in effect. Auto is the first one
// the host lists, where the window opens.
bool SelectedDisplay(rex::ui::Monitor &out) {
  const auto displays = REX_INTERFACE(rex::ui::IUISystem)->GetDisplays();
  if (displays.empty())
    return false;
  size_t at = 0;
  if (const SettingRow *monitor = MonitorRow()) {
    const MonitorList &list = Monitors();
    const int shown = ShownIndex(*monitor);
    const int number = shown >= 0 && shown < list.count
                           ? static_cast<int>(list.opts[shown].num)
                           : 0;
    if (number >= 1 && number <= static_cast<int>(displays.size()))
      at = static_cast<size_t>(number - 1);
  }
  out = displays[at];
  return out.width > 0 && out.height > 0;
}

struct WindowSizeList {
  static constexpr int kMaxSizes = 16;
  SettingOption opts[kMaxSizes] = {};
  int count = 0;
  u32 builtW = 0, builtH = 0, builtUsableW = 0, builtUsableH = 0;
  bool built = false;
};

constexpr const char *kNativeKey = "opt.native";

// A size lists when it fits the area a window can cover on the display,
// without the taskbar. Native, the display's own size, always lists.
const WindowSizeList &WindowSizes(const SettingRow &s) {
  static WindowSizeList list;
  rex::ui::Monitor display;
  const bool known = SelectedDisplay(display);
  if (list.built && list.builtW == display.width &&
      list.builtH == display.height &&
      list.builtUsableW == display.usable_width &&
      list.builtUsableH == display.usable_height)
    return list;

  const double dw = static_cast<double>(display.width);
  const double dh = static_cast<double>(display.height);
  const double uw = static_cast<double>(display.usable_width);
  const double uh = static_cast<double>(display.usable_height);
  list.count = 0;
  bool native = false;
  for (int i = 0; i < s.count && list.count + 1 < WindowSizeList::kMaxSizes;
       ++i) {
    SettingOption o = s.options[i];
    const bool sized = o.num > 0.0;
    const bool isNative = known && sized && o.num == dw && o.num2 == dh;
    if (known && sized && !isNative && (o.num > uw || o.num2 > uh))
      continue;
    if (isNative) {
      o.key = kNativeKey;
      native = true;
    }
    list.opts[list.count++] = o;
  }
  if (known && !native)
    list.opts[list.count++] = {.num = dw, .key = kNativeKey, .num2 = dh};

  list.builtW = display.width;
  list.builtH = display.height;
  list.builtUsableW = display.usable_width;
  list.builtUsableH = display.usable_height;
  list.built = true;
  return list;
}

// A row's option list. It is static for every row but the two language rows,
// Monitor and Window Size, whose options depend on what the install and the
// host declare.
struct RowOpts {
  const SettingOption *opts;
  int count;
};

RowOpts OptsOf(const SettingRow &s) {
  if (s.special == SettingSpecial::Language) {
    const LangList &l = Langs();
    return {l.opts, l.count};
  }
  if (s.special == SettingSpecial::VoiceLanguage) {
    const VoiceList &v = Voices();
    return {v.opts, v.count};
  }
  if (s.special == SettingSpecial::Monitor) {
    const MonitorList &m = Monitors();
    return {m.opts, m.count};
  }
  if (s.special == SettingSpecial::WindowSize) {
    const WindowSizeList &l = WindowSizes(s);
    return {l.opts, l.count};
  }
  return {s.options, s.count};
}

double CurrentNum(const SettingRow &s) {
  return s.binding.get ? s.binding.get() : 0.0;
}

int IndexForValue(const SettingRow &s, double cur) {
  const RowOpts o = OptsOf(s);
  int best = 0;
  double bestDiff = 1e30;
  for (int i = 0; i < o.count; ++i) {
    double diff = o.opts[i].num - cur;
    if (diff < 0)
      diff = -diff;
    if (diff < bestDiff) {
      bestDiff = diff;
      best = i;
    }
  }
  return best;
}

int IndexForCode(const SettingRow &s, const std::string &code) {
  const u32 locale = LocaleOfCode(code);
  if (locale == kNoLocale)
    return 0; // 'auto', empty, or a code nothing recognizes
  const RowOpts o = OptsOf(s);
  for (int i = 1; i < o.count; ++i)
    if (static_cast<u32>(o.opts[i].num) == locale)
      return i;
  return 0;
}

// Two sizes can share a width, so the height decides between them.
int WindowSizeIndex(const SettingRow &s) {
  auto *ui = REX_INTERFACE(rex::ui::IUISystem);
  if (!ui)
    return 0;
  const double w = ui->GetSettings().window_width.Get();
  const double h = ui->GetSettings().window_height.Get();
  const RowOpts o = OptsOf(s);
  for (int i = 0; i < o.count; ++i)
    if (o.opts[i].num == w && o.opts[i].num2 == h)
      return i;
  return IndexForValue(s, w);
}

int CurrentIndex(const SettingRow &s) {
  if (s.special == SettingSpecial::Language)
    return IndexForCode(s, bd::cvars::Get().language.Get());
  if (s.special == SettingSpecial::WindowSize)
    return WindowSizeIndex(s);
  return IndexForValue(s, CurrentNum(s));
}

bool OptionDisabled(const SettingRow &s, const SettingOption &o) {
  return s.optionDisabled && s.optionDisabled(o);
}

std::string SliderText(const SettingRow &s, double value) {
  char buf[32];
  std::snprintf(buf, sizeof(buf), s.sfmt, value);
  return buf;
}

// Continuous slider rows. The row's own format decides the precision: the
// binding is handed what the formatted text parses back to, so a setter that
// narrows to an integer rounds the way the displayed value does instead of
// truncating.
double SnapSlider(const SettingRow &s, double value) {
  return std::strtod(SliderText(s, value).c_str(), nullptr);
}

bool WriteSlider(const SettingRow &s, double value) {
  return s.binding.set && s.binding.set(SnapSlider(s, value));
}

bool SameSlider(const SettingRow &s, double a, double b) {
  return SliderText(s, a) == SliderText(s, b);
}

// Discrete rows hand the option to the binding.
bool WriteValue(const SettingRow &s, const SettingOption &o) {
  if (s.binding.setPair)
    return s.binding.setPair(o.num, o.num2);
  if (s.binding.setText)
    return s.binding.setText(o.value);
  return s.binding.set && s.binding.set(o.num);
}

// === Held values ===
// A row's value given on its page and not yet applied. Rows are keyed by their
// table entry, which stays put while the visible indices move with the locale.

struct Held {
  SettingsPage page = SettingsPage::Game;
  const SettingRow *row = nullptr;
  int option = 0;  // discrete rows
  double num = 0;  // slider rows
  // A preview row's value from before its first change, which Discard writes
  // back.
  int beforeOption = 0;
  double beforeNum = 0;
};

std::vector<Held> s_held;

// The value each display row had before the last Apply wrote it.
struct DisplayBefore {
  const SettingRow *row = nullptr;
  SettingOption option{};
};

std::vector<DisplayBefore> s_displayBefore;

const Held *HeldOf(const SettingRow &s) {
  for (const Held &h : s_held)
    if (h.row == &s)
      return &h;
  return nullptr;
}

void Release(const SettingRow &s) {
  std::erase_if(s_held, [&](const Held &h) { return h.row == &s; });
}

// A held option stays in range when its list is rebuilt, as the window sizes
// are when the held display changes.
int ShownIndex(const SettingRow &s) {
  const Held *held = HeldOf(s);
  if (held && held->option < OptsOf(s).count)
    return held->option;
  return CurrentIndex(s);
}

double ShownNum(const SettingRow &s) {
  const Held *held = HeldOf(s);
  return held ? held->num : CurrentNum(s);
}

// A value equal to the one in effect releases the hold, so the count of
// pending changes reads what Apply would change.
bool HoldOption(SettingsPage page, const SettingRow &s, int option) {
  const RowOpts o = OptsOf(s);
  if (option < 0 || option >= o.count)
    return false;
  const Held *held = HeldOf(s);
  if (s.commit == RowCommit::Preview) {
    const int before = held ? held->beforeOption : CurrentIndex(s);
    if (!WriteValue(s, o.opts[option]))
      return false;
    Release(s);
    if (option != before)
      s_held.push_back({.page = page,
                        .row = &s,
                        .option = option,
                        .beforeOption = before});
    return true;
  }
  Release(s);
  if (option != CurrentIndex(s))
    s_held.push_back({.page = page, .row = &s, .option = option});
  return true;
}

bool HoldNum(SettingsPage page, const SettingRow &s, double value) {
  value = SnapSlider(s, value);
  const Held *held = HeldOf(s);
  if (s.commit == RowCommit::Preview) {
    const double before = held ? held->beforeNum : CurrentNum(s);
    if (!WriteSlider(s, value))
      return false;
    Release(s);
    if (!SameSlider(s, value, before))
      s_held.push_back(
          {.page = page, .row = &s, .num = value, .beforeNum = before});
    return true;
  }
  Release(s);
  if (!SameSlider(s, value, CurrentNum(s)))
    s_held.push_back({.page = page, .row = &s, .num = value});
  return true;
}

// Writes a preview row's earlier value back.
void Restore(const Held &h) {
  const SettingRow &s = *h.row;
  if (s.commit != RowCommit::Preview)
    return;
  if (s.ui == RowUi::Slider) {
    (void)WriteSlider(s, h.beforeNum);
    return;
  }
  const RowOpts o = OptsOf(s);
  if (h.beforeOption >= 0 && h.beforeOption < o.count)
    (void)WriteValue(s, o.opts[h.beforeOption]);
}

bool HasDefault(const SettingRow &s) {
  return s.ui != RowUi::Action && (s.binding.defaultValue ||
                                   s.special == SettingSpecial::Language);
}

int NextEnabledOption(const SettingRow &s, int cur, int dir) {
  const RowOpts o = OptsOf(s);
  int next = cur;
  for (int i = 0; i < o.count; ++i) {
    next += dir;
    if (s.ui == RowUi::SliderSteps) {
      // Stepped sliders clamp at the ends instead of wrapping.
      if (next < 0 || next >= o.count)
        return cur;
    } else if (next < 0) {
      next = o.count - 1;
    } else if (next >= o.count) {
      next = 0;
    }
    if (!OptionDisabled(s, o.opts[next]))
      return next;
  }
  return cur;
}

std::string BindRowLabel(engine::Action action) {
  return Localized(engine::Describe(action).labelKey);
}

bool SetOverlayBind(const BindEntry &entry, const engine::Source &source,
                    std::string *removed) {
  const OverlayBind &bind = *OverlayOf(entry);
  const int other = OverlayHolding(source, entry.overlay);
  if (!CvarSet(bind.setting, SourceText(&source))) {
    REXBD_WARN("config failed to bind {} to {}", SourceText(&source),
               bind.setting);
    return false;
  }
  REXBD_DEBUG("config {} = {}", bind.setting, SourceText(&source));
  if (other >= 0) {
    CvarSet(kOverlayBinds[other].setting, "");
    NoteRemoved(removed, Localized(kOverlayBinds[other].labelKey));
  }
  engine::Bindings &binds = engine::Bindings::Get();
  for (int i = 0; i < engine::kActionCount; ++i) {
    const auto action = static_cast<engine::Action>(i);
    for (const engine::Source &held : binds.Sources(action)) {
      if (!rex::IsSameInput(held, source))
        continue;
      RemoveSource(action, source);
      NoteRemoved(removed, BindRowLabel(action));
      break;
    }
  }
  return true;
}

bool ClearOverlayBind(const BindEntry &entry) {
  const OverlayBind &bind = *OverlayOf(entry);
  if (!OverlaySource(bind))
    return false;
  REXBD_DEBUG("config {} cleared", bind.setting);
  return CvarSet(bind.setting, "");
}

} // namespace

std::string SettingsPageLabel(SettingsPage page) {
  return Localized(Table(page).label);
}

size_t SettingsCount(SettingsPage page) {
  const auto &table = Table(page);
  size_t n = 0;
  for (int i = 0; i < table.count; ++i)
    n += Shown(table.items[i]) ? 1 : 0;
  return n;
}

int SettingsFindRow(SettingsPage page, const char *label) {
  const auto &table = Table(page);
  int index = 0;
  for (int i = 0; i < table.count; ++i) {
    if (!Shown(table.items[i]))
      continue;
    if (std::strcmp(table.items[i].label, label) == 0)
      return index;
    ++index;
  }
  return -1;
}

size_t SettingsSlotCount(SettingsPage page) {
  return static_cast<size_t>(Slots(page).count);
}

std::string SettingsSlotHeader(SettingsPage page, int slot) {
  const PageSlots &p = Slots(page);
  if (slot < 0 || slot >= p.count || !p.header[slot])
    return "";
  return Localized(p.header[slot]);
}

int SettingsSlotToRow(SettingsPage page, int slot) {
  const PageSlots &p = Slots(page);
  return (slot < 0 || slot >= p.count) ? -1 : p.row[slot];
}

int SettingsRowToSlot(SettingsPage page, int row) {
  const PageSlots &p = Slots(page);
  return (row < 0 || row >= p.rows) ? -1 : p.slot[row];
}

std::string SettingsLabel(SettingsPage page, int index) {
  if (!InRange(page, index))
    return "";
  return Localized(At(page, index).label);
}

std::string SettingsDescription(SettingsPage page, int index) {
  if (!InRange(page, index))
    return "";
  return Localized(At(page, index).desc);
}

void SettingsDisableRestart(bool disable) { s_disableRestart = disable; }

void SettingsInit() {
  s_held.clear();
  s_displayBefore.clear();
  s_restartStarts.clear();
  for (int p = 0; p < kSettingsPageCount; ++p) {
    const SettingsPageTable &table = Table(static_cast<SettingsPage>(p));
    for (int i = 0; i < table.count; ++i) {
      const auto restart = table.items[i].restart;
      if (rex::SettingBase *setting = restart ? restart() : nullptr)
        s_restartStarts.push_back({setting, setting->GetEntry()});
    }
  }
}

bool SettingsRestartPending() {
  return std::ranges::any_of(s_restartStarts, [](const RestartStart &r) {
    return r.setting->GetText() != r.start.text;
  });
}

void SettingsWithdrawRestart() {
  for (const RestartStart &r : s_restartStarts) {
    if (r.setting->GetText() == r.start.text)
      continue;
    // A value the file never held goes back through a reset, to remove its
    // entry from the file again.
    const bool fromDefault = r.start.layer <= rex::SettingLayer::kTitle &&
                             r.start.text == r.setting->GetDefaultText();
    const rex::Result<void> restored =
        fromDefault ? r.setting->Reset()
                    : r.setting->SetText(rex::SettingLayer::kRuntime,
                                         r.start.text);
    if (!restored)
      REXBD_WARN("config could not restore {}: {}", r.setting->GetName(),
                 restored.error().message);
  }
}

void SettingsSetSurface(RowSurface surface) { s_surface = surface; }

std::string SettingsValueText(SettingsPage page, int index) {
  if (!InRange(page, index))
    return "";
  const SettingRow &s = At(page, index);
  if (s.ui == RowUi::Slider)
    return SliderText(s, ShownNum(s));
  if (s.ui == RowUi::Action)
    return "";
  return OptionLabel(s, OptsOf(s).opts[ShownIndex(s)]);
}

int BindEntry::Count() {
  return static_cast<int>(Binds().entries.size());
}

BindEntry BindEntry::At(int slot) {
  const auto &entries = Binds().entries;
  if (slot < 0 || slot >= static_cast<int>(entries.size()))
    return {};
  return entries[static_cast<size_t>(slot)];
}

int BindEntry::GroupCount() { return kBindGroupCount; }

std::string BindEntry::GroupLabel(int group) {
  if (group < 0 || group >= kBindGroupCount)
    return {};
  return Localized(kBindGroups[group].labelKey);
}

int BindEntry::GroupSlot(int group) {
  return Binds().groupSlot[std::clamp(group, 0, kBindGroupCount - 1)];
}

int BindEntry::GroupOf(int slot) {
  int group = 0;
  for (int g = 0; g < kBindGroupCount; ++g)
    if (slot >= Binds().groupSlot[g])
      group = g;
  return group;
}

std::string BindEntry::DeviceLabel(int device) {
  if (device < 0 || device >= kBindDeviceCount)
    return {};
  return Localized(kBindDeviceKeys[device]);
}

std::string BindEntry::Label() const {
  switch (cell) {
  case BindCell::Header:
    return Localized(BindSectionKey(context));
  case BindCell::Button:
    return BindRowLabel(action);
  case BindCell::AxisKey:
    for (const AxisKeyLabel &label : kAxisKeyLabels) {
      if (label.action == action && label.direction == direction)
        return Localized(label.key);
    }
    return i18n::Fmt(kAxisDirectionKeys[direction], BindRowLabel(action));
  case BindCell::Overlay:
    return Localized(OverlayOf(*this)->labelKey);
  default:
    return {};
  }
}

std::string BindEntry::ChipToken(int chip) const {
  if (const OverlayBind *bind = OverlayOf(*this)) {
    const auto source = OverlaySource(*bind);
    return chip == 0 && source ? SourceText(&*source) : std::string();
  }
  const std::vector<engine::Source> sources =
      engine::Bindings::Get().Sources(action);
  if (cell == BindCell::AxisKey && PadChip(chip)) {
    if (chip != kBindPadChip)
      return {};
    for (const engine::Source &source : sources) {
      if (source.type != engine::SourceKind::kPadAxes)
        continue;
      const bool left = source.code == u16(rex::PadAxes::kLeft);
      return std::string(left ? "LStick" : "RStick") +
             kStickDirectionNames[direction];
    }
    return {};
  }
  const int at = ChipSource(*this, chip);
  if (at < 0)
    return {};
  return REX_INTERFACE(rex::hid::IInputSystem)->InputSourceToString(
      sources[static_cast<size_t>(at)]);
}

std::string BindEntry::ChipLegend(int chip) const {
  const std::string token = ChipToken(chip);
  return token.empty() ? std::string() : KeyDisplay(token);
}

bool BindEntry::ChipFixed(int chip) const {
  switch (cell) {
  case BindCell::Button:
    return PadChip(chip) && engine::Describe(action).fixedPad;
  case BindCell::AxisKey:
    return PadChip(chip);
  case BindCell::Overlay:
    return chip != 0;
  default:
    return true;
  }
}

bool BindEntry::ChipAccepts(int chip, const std::string &token) {
  const auto source =
      REX_INTERFACE(rex::hid::IInputSystem)->ParseInputSource(token);
  return source && PadChip(chip) == PadSource(*source);
}

RowUi SettingsRowUi(SettingsPage page, int index) {
  return InRange(page, index) ? At(page, index).ui : RowUi::Buttons;
}

SettingAction SettingsRowAction(SettingsPage page, int index) {
  return InRange(page, index) ? At(page, index).action : SettingAction::None;
}

bool SettingsRestartBound(SettingsPage page, int index) {
  return InRange(page, index) && At(page, index).restart != nullptr;
}

bool SettingsDisabled(SettingsPage page, int index) {
  if (!InRange(page, index))
    return false;
  const SettingRow &s = At(page, index);
  return (s.restart != nullptr && s_disableRestart) ||
         (s.windowedGated && !Windowed()) ||
         (s.special == SettingSpecial::Monitor && SingleDisplay());
}

int SettingsOptionCount(SettingsPage page, int index) {
  return InRange(page, index) ? OptsOf(At(page, index)).count : 0;
}

std::string SettingsOptionText(SettingsPage page, int index, int option) {
  if (!InRange(page, index))
    return "";
  const SettingRow &s = At(page, index);
  const RowOpts o = OptsOf(s);
  if (option < 0 || option >= o.count)
    return "";
  return OptionLabel(s, o.opts[option]);
}

int SettingsSelectedOption(SettingsPage page, int index) {
  if (!InRange(page, index))
    return 0;
  const SettingRow &s = At(page, index);
  if (s.ui == RowUi::Slider || s.ui == RowUi::Action)
    return 0;
  return ShownIndex(s);
}

bool SettingsOptionDisabled(SettingsPage page, int index, int option) {
  if (!InRange(page, index))
    return false;
  const SettingRow &s = At(page, index);
  const RowOpts o = OptsOf(s);
  if (option < 0 || option >= o.count)
    return false;
  return OptionDisabled(s, o.opts[option]);
}

double SettingsSliderFraction(SettingsPage page, int index) {
  if (!InRange(page, index))
    return 0.0;
  const SettingRow &s = At(page, index);
  if (s.ui == RowUi::SliderSteps) {
    const int count = OptsOf(s).count;
    if (count < 2)
      return 0.0;
    return static_cast<double>(ShownIndex(s)) / (count - 1);
  }
  if (s.ui != RowUi::Slider || s.smax <= s.smin)
    return 0.0;
  double f = (ShownNum(s) - s.smin) / (s.smax - s.smin);
  return f < 0.0 ? 0.0 : (f > 1.0 ? 1.0 : f);
}

double SettingsSliderMin(SettingsPage page, int index) {
  if (!InRange(page, index))
    return 0.0;
  const SettingRow &s = At(page, index);
  return s.ui == RowUi::Slider ? s.smin : 0.0;
}

double SettingsSliderMax(SettingsPage page, int index) {
  if (!InRange(page, index))
    return 0.0;
  const SettingRow &s = At(page, index);
  return s.ui == RowUi::Slider ? s.smax : 0.0;
}

bool CycleSetting(SettingsPage page, int index, int dir) {
  if (!InRange(page, index))
    return false;
  const SettingRow &s = At(page, index);
  if (s.ui == RowUi::Action || SettingsDisabled(page, index))
    return false;

  if (s.ui == RowUi::Slider) {
    double cur = ShownNum(s);
    double next = cur + (dir > 0 ? s.sstep : -s.sstep);
    if (next < s.smin)
      next = s.smin;
    else if (next > s.smax)
      next = s.smax;
    if (next == cur)
      return false;
    return HoldNum(page, s, next);
  }

  const int cur = ShownIndex(s);
  const int next = NextEnabledOption(s, cur, dir > 0 ? 1 : -1);
  if (next == cur)
    return false;
  return HoldOption(page, s, next);
}

bool SetSelectedOption(SettingsPage page, int index, int option) {
  if (!InRange(page, index))
    return false;
  const SettingRow &s = At(page, index);
  if (s.ui == RowUi::Slider || s.ui == RowUi::Action ||
      SettingsDisabled(page, index))
    return false;
  const RowOpts o = OptsOf(s);
  if (option < 0 || option >= o.count)
    return false;
  if (OptionDisabled(s, o.opts[option]) || option == ShownIndex(s))
    return false;
  return HoldOption(page, s, option);
}

bool SetSliderValue(SettingsPage page, int index, double value) {
  if (!InRange(page, index))
    return false;
  const SettingRow &s = At(page, index);
  if (s.ui != RowUi::Slider || SettingsDisabled(page, index))
    return false;
  double next = value;
  if (next < s.smin)
    next = s.smin;
  else if (next > s.smax)
    next = s.smax;
  if (SameSlider(s, next, ShownNum(s)))
    return false;
  return HoldNum(page, s, next);
}

bool SettingsPageEditable(SettingsPage page) {
  const SettingsPageTable &table = Table(page);
  for (int i = 0; i < table.count; ++i)
    if (Shown(table.items[i]) && table.items[i].ui != RowUi::Action)
      return true;
  return false;
}

int SettingsPendingCount(SettingsPage page) {
  return static_cast<int>(std::ranges::count_if(
      s_held, [&](const Held &h) { return h.page == page; }));
}

SettingsApplied SettingsApply(SettingsPage page) {
  SettingsApplied out;
  s_displayBefore.clear();
  const SettingsPageTable &table = Table(page);
  for (int i = 0; i < table.count; ++i) {
    const SettingRow &s = table.items[i];
    const Held *held = HeldOf(s);
    if (!held || held->page != page)
      continue;
    const Held h = *held;
    Release(s);
    if (s.commit == RowCommit::Display) {
      const RowOpts o = OptsOf(s);
      s_displayBefore.push_back({.row = &s, .option = o.opts[CurrentIndex(s)]});
      out.display = true;
    }
    if (s.ui == RowUi::Slider) {
      (void)WriteSlider(s, h.num);
    } else {
      const RowOpts o = OptsOf(s);
      if (h.option < o.count)
        (void)WriteValue(s, o.opts[h.option]);
    }
    REXBD_DEBUG("config applied {}", Localized(s.label));
  }
  if (out.display)
    ApplyWindowSize();
  return out;
}

void SettingsDiscard(SettingsPage page) {
  for (const Held &h : s_held)
    if (h.page == page)
      Restore(h);
  std::erase_if(s_held, [&](const Held &h) { return h.page == page; });
}

void SettingsDiscardAll() {
  for (const Held &h : s_held)
    Restore(h);
  s_held.clear();
}

void SettingsResetPage(SettingsPage page) {
  const SettingsPageTable &table = Table(page);
  int index = 0;
  for (int i = 0; i < table.count; ++i) {
    const SettingRow &s = table.items[i];
    if (!Shown(s))
      continue;
    const int row = index++;
    if (!HasDefault(s) || SettingsDisabled(page, row))
      continue;
    if (s.ui == RowUi::Slider) {
      (void)HoldNum(page, s,
                    std::clamp(s.binding.defaultValue(), s.smin, s.smax));
      continue;
    }
    const int option =
        s.special == SettingSpecial::Language
            ? IndexForCode(s, bd::cvars::Get().language.GetDefaultText())
            : IndexForValue(s, s.binding.defaultValue());
    (void)HoldOption(page, s, option);
  }
}

void SettingsKeepDisplay() { s_displayBefore.clear(); }

void SettingsRevertDisplay() {
  for (const DisplayBefore &d : s_displayBefore)
    (void)WriteValue(*d.row, d.option);
  if (!s_displayBefore.empty())
    ApplyWindowSize();
  s_displayBefore.clear();
}

bool BindEntry::SetChip(int chip, const std::string &token,
                        std::string *removed) const {
  if (removed)
    removed->clear();
  if (chip < 0 || chip >= kBindChipCount || ChipFixed(chip))
    return false;

  const auto parsed =
      REX_INTERFACE(rex::hid::IInputSystem)->ParseInputSource(token);
  if (!parsed) {
    REXBD_WARN("config '{}' is not a bindable input", token);
    return false;
  }
  engine::Source source = *parsed;
  if (cell == BindCell::Overlay)
    return SetOverlayBind(*this, source, removed);
  engine::Bindings &binds = engine::Bindings::Get();
  const std::vector<engine::Action> others = binds.Conflicts(action, source);
  if (PadSource(source) &&
      std::ranges::any_of(others, [](engine::Action other) {
        return engine::Describe(other).fixedPad;
      }))
    return false;
  const int overlay = PadSource(source) ? -1 : OverlayHolding(source, -1);
  if (cell == BindCell::AxisKey)
    source.axis_slot = rex::hid::GetAxisSlot(static_cast<u8>(direction),
                                            static_cast<u8>(chip));

  const int at = ChipSource(*this, chip);
  const auto held = binds.Sources(action);
  const std::vector<engine::Source> current(held.begin(), held.end());
  std::vector<engine::Source> updated;
  bool placed = false;
  for (size_t i = 0; i < current.size(); ++i) {
    if (static_cast<int>(i) == at) {
      updated.push_back(source);
      placed = true;
    } else if (!rex::IsSameInput(current[i], source)) {
      updated.push_back(current[i]);
    }
  }
  if (!placed)
    updated.push_back(source);

  if (!binds.SetSources(action, updated)) {
    REXBD_WARN("config failed to bind {} to {}", token,
            engine::ToString(action));
    return false;
  }
  REXBD_DEBUG("config {} chip {} = {}", engine::ToString(action), chip,
           token);
  for (const engine::Action other : others) {
    RemoveSource(other, source);
    NoteRemoved(removed, BindRowLabel(other));
  }
  if (overlay >= 0) {
    const OverlayBind &bind = kOverlayBinds[overlay];
    CvarSet(bind.setting, "");
    NoteRemoved(removed, Localized(bind.labelKey));
  }
  return true;
}

bool BindEntry::ClearChip(int chip) const {
  if (cell == BindCell::Overlay)
    return chip == 0 && ClearOverlayBind(*this);
  const int at = ChipSource(*this, chip);
  if (at < 0 || ChipFixed(chip))
    return false;
  engine::Bindings &binds = engine::Bindings::Get();
  const auto held = binds.Sources(action);
  std::vector<engine::Source> kept(held.begin(), held.end());
  kept.erase(kept.begin() + at);
  REXBD_DEBUG("config {} chip {} cleared", engine::ToString(action), chip);
  return binds.SetSources(action, kept);
}

bool BindEntry::ResetAll() {
  bool any = false;
  for (const BindGroup &group : kBindGroups)
    for (const Ctx context : group.sections)
      any = engine::Bindings::Get().ResetContext(context) || any;
  for (const OverlayBind &bind : kOverlayBinds)
    any = CvarReset(bind.setting) || any;
  return any;
}

} // namespace bd::engine
