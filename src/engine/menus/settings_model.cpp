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
#include <array>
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
  rex::ui::IUISystem *ui = platform::UI();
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

constexpr int kBindColumns = 2;

constexpr Ctx kField[] = {Ctx::Field};
constexpr Ctx kBattleAndMechat[] = {Ctx::Battle, Ctx::Mechat};
constexpr Ctx kMenus[] = {Ctx::General, Ctx::CampMenu, Ctx::MapMenu};
constexpr Ctx kConfigMiscSystem[] = {Ctx::Config, Ctx::Misc, Ctx::System};

using BindColumnSpec = std::span<const Ctx>;

constexpr BindColumnSpec kBindPages[][kBindColumns] = {
    {kField, kBattleAndMechat},
    {kMenus, kConfigMiscSystem},
};
static_assert(static_cast<int>(std::size(kBindPages)) == kBindPageCount);

constexpr const char *kBindPageLabelKeys[kBindPageCount] = {
    "settings.binds.tab_exploration", "settings.binds.tab_menus"};

using BindPage = std::array<std::vector<BindEntry>, kBindColumns>;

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
  const auto source = bd::platform::HID().ParseInputSource(text);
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
  return source ? bd::platform::HID().InputSourceToString(*source)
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

const BindPage &BindPageAt(int page) {
  static const auto pages = [] {
    std::array<BindPage, kBindPageCount> out;
    for (int p = 0; p < kBindPageCount; ++p)
      for (int c = 0; c < kBindColumns; ++c)
        for (const Ctx context : kBindPages[p][c])
          AppendBindSection(out[p][c], context);
    return out;
  }();
  return pages[static_cast<size_t>(std::clamp(page, 0, kBindPageCount - 1))];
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

int ChipSource(const BindEntry &entry, int chip) {
  const std::vector<engine::Source> sources =
      engine::Bindings::Get().Sources(entry.action);
  const int count = static_cast<int>(sources.size());
  switch (entry.cell) {
  case BindCell::Button: {
    int keys = 0;
    for (int i = 0; i < count; ++i) {
      const bool pad = PadSource(sources[i]);
      if (chip == kBindPadChip ? pad : (!pad && keys++ == chip))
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
  // GetPending is the code the next start will use. Get stays at the code
  // this run started with.
  const std::string cur = bd::cvars::Get().language.GetPending();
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
  const auto found = platform::UI()->GetDisplays();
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
bool SingleDisplay() { return platform::UI()->GetDisplays().size() <= 1; }

// A row's option list: static for every row but the two language rows and
// Monitor, whose options depend on what the install and the host declare.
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

int CurrentIndex(const SettingRow &s) {
  if (s.special == SettingSpecial::Language) {
    const u32 locale = LocaleOfCode(bd::cvars::Get().language.GetPending());
    if (locale == kNoLocale)
      return 0; // 'auto', empty, or a code nothing recognizes
    const RowOpts o = OptsOf(s);
    for (int i = 1; i < o.count; ++i)
      if (static_cast<u32>(o.opts[i].num) == locale)
        return i;
    return 0;
  }
  return IndexForValue(s, CurrentNum(s));
}

bool OptionDisabled(const SettingRow &s, const SettingOption &o) {
  return s.optionDisabled && s.optionDisabled(o);
}

// Continuous slider rows. The row's own format decides the precision: the
// binding is handed what the formatted text parses back to, so a setter that
// narrows to an integer rounds the way the displayed value does instead of
// truncating.
bool WriteSlider(const SettingRow &s, double value) {
  char buf[32];
  std::snprintf(buf, sizeof(buf), s.sfmt, value);
  return s.binding.set && s.binding.set(std::strtod(buf, nullptr));
}

// Discrete rows hand the option to the binding.
bool WriteValue(const SettingRow &s, const SettingOption &o) {
  if (s.binding.setPair)
    return s.binding.setPair(o.num, o.num2);
  if (s.binding.setText)
    return s.binding.setText(o.value);
  return s.binding.set && s.binding.set(o.num);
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

void SettingsDisableRestartRows(bool disable) { s_disableRestart = disable; }

void SettingsInit() {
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
  if (s.ui == RowUi::Slider) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), s.sfmt, CurrentNum(s));
    return buf;
  }
  if (s.ui == RowUi::Action)
    return "";
  return OptionLabel(s, OptsOf(s).opts[CurrentIndex(s)]);
}

int BindEntry::GridRows() {
  size_t rows = 0;
  for (int page = 0; page < kBindPageCount; ++page)
    for (const auto &column : BindPageAt(page))
      rows = std::max(rows, column.size());
  return static_cast<int>(rows);
}

std::string BindEntry::PageLabel(int page) {
  if (page < 0 || page >= kBindPageCount)
    return {};
  return Localized(kBindPageLabelKeys[page]);
}

BindEntry BindEntry::At(int page, int slot) {
  if (slot < 0)
    return {};
  const auto &column =
      BindPageAt(page)[static_cast<size_t>(slot % kBindColumns)];
  const size_t row = static_cast<size_t>(slot / kBindColumns);
  return row < column.size() ? column[row] : BindEntry{};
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
  if (cell == BindCell::AxisKey && chip == kBindPadChip) {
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
  return bd::platform::HID().InputSourceToString(sources[static_cast<size_t>(at)]);
}

std::string BindEntry::ChipLegend(int chip) const {
  const std::string token = ChipToken(chip);
  return token.empty() ? std::string() : KeyDisplay(token);
}

bool BindEntry::ChipFixed(int chip) const {
  switch (cell) {
  case BindCell::Button:
    return chip == kBindPadChip && engine::Describe(action).fixedPad;
  case BindCell::AxisKey:
    return chip == kBindPadChip;
  case BindCell::Overlay:
    return chip != 0;
  default:
    return true;
  }
}

bool BindEntry::ChipAccepts(int chip, const std::string &token) {
  const auto source = bd::platform::HID().ParseInputSource(token);
  return source && (chip == kBindPadChip) == PadSource(*source);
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

bool SettingsPageHasRestart(SettingsPage page) {
  const SettingsPageTable &table = Table(page);
  for (int i = 0; i < table.count; ++i)
    if (table.items[i].restart != nullptr && Shown(table.items[i]))
      return true;
  return false;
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
  return CurrentIndex(s);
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
    return static_cast<double>(CurrentIndex(s)) / (count - 1);
  }
  if (s.ui != RowUi::Slider || s.smax <= s.smin)
    return 0.0;
  double f = (CurrentNum(s) - s.smin) / (s.smax - s.smin);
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
    double cur = CurrentNum(s);
    double next = cur + (dir > 0 ? s.sstep : -s.sstep);
    if (next < s.smin)
      next = s.smin;
    else if (next > s.smax)
      next = s.smax;
    if (next == cur)
      return false;
    return WriteSlider(s, next);
  }

  const RowOpts o = OptsOf(s);
  const int cur = CurrentIndex(s);
  const int next = NextEnabledOption(s, cur, dir > 0 ? 1 : -1);
  if (next == cur)
    return false;
  return WriteValue(s, o.opts[next]);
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
  if (OptionDisabled(s, o.opts[option]))
    return false;
  return WriteValue(s, o.opts[option]);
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
  return WriteSlider(s, next);
}

bool BindEntry::SetChip(int chip, const std::string &token,
                        std::string *removed) const {
  if (removed)
    removed->clear();
  if (chip < 0 || chip >= kBindChipCount || ChipFixed(chip))
    return false;

  const auto parsed = bd::platform::HID().ParseInputSource(token);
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
  for (const auto &page : kBindPages)
    for (const BindColumnSpec column : page)
      for (const Ctx context : column)
        any = engine::Bindings::Get().ResetContext(context) || any;
  for (const OverlayBind &bind : kOverlayBinds)
    any = CvarReset(bind.setting) || any;
  return any;
}

} // namespace bd::engine
