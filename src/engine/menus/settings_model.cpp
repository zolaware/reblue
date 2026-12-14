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
#include "engine/menus/settings_rows.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>


#include "engine/text/language.h"
#include "platform/platform.h"

#include <rex/ui/window.h>
#include <rex/module.h>
#include <rex/ui/ui_system.h>

namespace bd::engine {
namespace {

// An empty key stays empty: that is how a row with no hint is spelled.
std::string Localized(const char *key) {
  return (key && *key) ? I18N::Get().Text(key) : std::string();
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
    if (own != key && I18N::Get().HasText(own))
      return I18N::Get().Text(own);
  }
  return I18N::Get().Text(o.key);
}

const SettingsPageTable &Table(SettingsPage page) { return SettingsRowTable(page); }

bool Windowed() {
  auto *ui = REX_UI();
  return !ui || !ui->GetSettings().fullscreen.Get();
}

constexpr u32 kNoLocale = 0xFFFFFFFFu;

// The language setting holds a boot config code, and platform accepts the ISO
// aliases ('en', 'ja', 'ko', 'pt') that BD's own codes do not.
u32 LocaleOfCode(std::string_view code) {
  const u32 xlang = platform::XLanguageFromCode(code);
  return xlang ? engine::Locale::FromXLanguage(xlang).Id() : kNoLocale;
}

const char *LocaleKey(u32 locale) {
  return locale < engine::kLocaleCount ? I18N::kLocales[locale].nameKey.data()
                                       : "";
}

// One display leaves the row nothing to choose between, so it grays out the
// way a keybind row does without its mode.
bool SingleDisplay() {
  return REX_UI()->GetDisplays().size() <= 1;
}

// A write of the value a setting already holds notifies nobody, so the window
// is sized from the display settings again after the display rows change.
void ApplyWindowSize() {
  REX_UI()->ApplyWindowSize();
}

const SettingRow *MonitorRow() {
  for (int p = 0; p < kSettingsPageCount; ++p) {
    const SettingsPageTable &table = Table(static_cast<SettingsPage>(p));
    for (int i = 0; i < table.count; ++i)
      if (table.items[i].special == SettingSpecial::Monitor)
        return &table.items[i];
  }
  return nullptr;
}

constexpr const char *kNativeKey = "opt.native";

double CurrentNum(const SettingRow &s) {
  return s.binding.get ? s.binding.get() : 0.0;
}

bool OptionGrayed(const SettingRow &s, const SettingOption &o) {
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

bool HasDefault(const SettingRow &s) {
  return s.ui != RowUi::Action && (s.binding.defaultValue ||
                                   s.special == SettingSpecial::Language);
}

} // namespace

struct SettingsModel::State {
  // What each restart-bound setting held when the run started.
  struct RestartStart {
    rex::SettingBase *setting;
    rex::SettingEntry start;
  };

  // A page's drawn slots: the section titles its rows name, interleaved with
  // the rows themselves. Rebuilt whenever the locale drops or restores a row or
  // the surface changes, which are the only things that move them.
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

  // The Language row's options. Narrows to the languages BD's boot config
  // declared, which BD only parses once the guest boots.
  struct LangList {
    SettingOption opts[1 + engine::kLocaleCount] = {};
    // stable storage for SettingOption::value
    std::string codes[1 + engine::kLocaleCount];
    std::string autoText; // composed, so it is text and not a key
    int count = 0;
    bool builtValid = false; // built from a parsed boot config
    std::string builtCode;
    u32 builtLocale = 0;
    u32 builtMask = 0;
  };

  // The VoiceLanguage row's options, from bd_boot.ini's [Voice] section, which
  // BD numbers from one and the game itself offers on its load screen alone.
  // The tracks are named by the locale names the catalog carries, so the
  // options hold keys and the list has nothing to rebuild when the UI language
  // changes.
  struct VoiceList {
    SettingOption opts[engine::kLocaleCount] = {};
    int count = 0;
    bool built = false;
    std::array<u32, engine::kLocaleCount> builtLocales = {};
  };

  // The Monitor row's options, numbered the way the SDK's monitor cvar numbers
  // displays: zero is whichever one the host would have picked, then its
  // enumeration order from one.
  struct MonitorList {
    // The monitor cvar's own ceiling.
    static constexpr int kMaxDisplays = 16;
    SettingOption opts[1 + kMaxDisplays] = {};
    // stable storage for SettingOption::text
    std::string texts[1 + kMaxDisplays];
    int count = 0;
    int builtDisplays = -1;
  };

  // The WindowSize row's options. The display bounds and a window size are both
  // in the host's window coordinates, so the two compare directly whatever the
  // display scale.
  struct WindowSizeList {
    static constexpr int kMaxSizes = 16;
    SettingOption opts[kMaxSizes] = {};
    int count = 0;
    u32 builtW = 0, builtH = 0, builtUsableW = 0, builtUsableH = 0;
    bool built = false;
  };

  // A row's option list. It is static for every row but the two language rows,
  // Monitor and Window Size, whose options depend on what the install and the
  // host declare.
  struct RowOpts {
    const SettingOption *opts;
    int count;
  };

  // A row's value given on its page and not yet applied. Rows are keyed by
  // their table entry, which stays put while the visible indices move with the
  // locale.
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

  // The value each display row had before the last Apply wrote it.
  struct DisplayBefore {
    const SettingRow *row = nullptr;
    SettingOption option{};
  };

  bool restartDisabled = false;
  RowSurface surface = RowSurface::Title;
  std::vector<RestartStart> restartStarts;
  std::vector<Held> held;
  std::vector<DisplayBefore> displayBefore;
  PageSlots slots[kSettingsPageCount];
  LangList langs;
  VoiceList voices;
  MonitorList monitors;
  WindowSizeList windowSizes;

  bool Shown(const SettingRow &s) const {
    return (s.surface == RowSurface::Both || s.surface == surface) &&
           (!s.hidden || !s.hidden());
  }

  size_t Count(SettingsPage page) const {
    const auto &table = Table(page);
    size_t n = 0;
    for (int i = 0; i < table.count; ++i)
      n += Shown(table.items[i]) ? 1 : 0;
    return n;
  }

  // An index is a position among the rows this disc has, so a locale-dropped
  // row is not merely skipped by callers, it is not addressable at all.
  const SettingRow *Find(SettingsPage page, int index) const {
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

  const PageSlots &Slots(SettingsPage page) {
    PageSlots &p = slots[static_cast<int>(page)];
    const SettingsPageTable &table = Table(page);
    const int rows = static_cast<int>(Count(page));
    if (p.rows == rows && p.surface == surface)
      return p;

    p.count = 0;
    const char *open = nullptr;
    int row = 0;
    for (int i = 0; i < table.count && p.count + 1 < PageSlots::kMaxSlots;
         ++i) {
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
    p.surface = surface;
    return p;
  }

  const LangList &Langs() {
    LangList &list = langs;
    const std::string cur = bd::cvars::Get().language.Get();
    const u32 uiLocale = I18N::Get().Locale();
    const engine::Language language;
    const u32 available = language.AvailableMask();
    if (list.builtValid && list.builtCode == cur &&
        list.builtLocale == uiLocale && list.builtMask == available)
      return list;

    // Before the guest has parsed the boot config there is nothing to narrow
    // by, so offer everything rather than an empty row.
    u32 mask = language ? available : (1u << engine::kLocaleCount) - 1;
    const u32 curLocale = LocaleOfCode(cur);
    if (curLocale != kNoLocale)
      mask |= 1u << curLocale; // never hide what is already set

    // Auto reports the locale the guest latched, so a boot config
    // fallback shows up instead of the language that was asked for.
    const u32 autoLocale =
        language
            ? language.Current().Id()
            : engine::Locale::FromXLanguage(platform::DetectOsXLanguage()).Id();
    list.autoText = I18N::Get().Fmt("settings.gameplay.ui_language.auto",
                                    I18N::Get().Text(LocaleKey(autoLocale)));
    list.codes[0] = "auto";
    list.opts[0] = {.text = list.autoText.c_str(),
                    .num = 0,
                    .value = list.codes[0].c_str()};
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
    list.builtMask = available;
    return list;
  }

  const VoiceList &Voices() {
    VoiceList &list = voices;
    const engine::Language language;
    const int count = std::min(static_cast<int>(language.VoiceCount()),
                               static_cast<int>(engine::kLocaleCount));
    std::array<u32, engine::kLocaleCount> locales;
    locales.fill(engine::kLocaleCount);
    for (int type = 1; type <= count; ++type)
      locales[static_cast<size_t>(type - 1)] = language.VoiceLocale(type).Id();
    if (list.built && list.builtLocales == locales)
      return list;

    list.count = 0;
    for (int type = 1; type <= count; ++type) {
      const u32 voice = locales[static_cast<size_t>(type - 1)];
      if (voice >= engine::kLocaleCount)
        continue;
      list.opts[list.count++] = {.num = static_cast<double>(type),
                                 .key = LocaleKey(voice)};
    }

    list.built = true;
    list.builtLocales = locales;
    return list;
  }

  const MonitorList &Monitors() {
    MonitorList &list = monitors;
    const auto found = REX_UI()->GetDisplays();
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

  // The display the Monitor row shows, held or in effect. Auto is the first
  // one the host lists, where the window opens.
  bool SelectedDisplay(rex::ui::Monitor &out) {
    const auto displays = REX_UI()->GetDisplays();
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

  // A size lists when it fits the area a window can cover on the display,
  // without the taskbar. Native, the display's own size, always lists.
  const WindowSizeList &WindowSizes(const SettingRow &s) {
    WindowSizeList &list = windowSizes;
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
    const rex::ui::UISettings &settings =
        REX_UI()->GetSettings();
    const double w = settings.window_width.Get();
    const double h = settings.window_height.Get();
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

  const Held *HeldOf(const SettingRow &s) const {
    for (const Held &h : held)
      if (h.row == &s)
        return &h;
    return nullptr;
  }

  void Release(const SettingRow &s) {
    std::erase_if(held, [&](const Held &h) { return h.row == &s; });
  }

  // A held option stays in range when its list is rebuilt, as the window sizes
  // are when the held display changes.
  int ShownIndex(const SettingRow &s) {
    const Held *h = HeldOf(s);
    if (h && h->option < OptsOf(s).count)
      return h->option;
    return CurrentIndex(s);
  }

  double ShownNum(const SettingRow &s) const {
    const Held *h = HeldOf(s);
    return h ? h->num : CurrentNum(s);
  }

  // A value equal to the one in effect releases the hold, so the count of
  // pending changes reads what Apply would change.
  bool HoldOption(SettingsPage page, const SettingRow &s, int option) {
    const RowOpts o = OptsOf(s);
    if (option < 0 || option >= o.count)
      return false;
    const Held *h = HeldOf(s);
    if (s.commit == RowCommit::Preview) {
      const int before = h ? h->beforeOption : CurrentIndex(s);
      if (!WriteValue(s, o.opts[option]))
        return false;
      Release(s);
      if (option != before)
        held.push_back({.page = page,
                        .row = &s,
                        .option = option,
                        .beforeOption = before});
      return true;
    }
    Release(s);
    if (option != CurrentIndex(s))
      held.push_back({.page = page, .row = &s, .option = option});
    return true;
  }

  bool HoldNum(SettingsPage page, const SettingRow &s, double value) {
    value = SnapSlider(s, value);
    const Held *h = HeldOf(s);
    if (s.commit == RowCommit::Preview) {
      const double before = h ? h->beforeNum : CurrentNum(s);
      if (!WriteSlider(s, value))
        return false;
      Release(s);
      if (!SameSlider(s, value, before))
        held.push_back(
            {.page = page, .row = &s, .num = value, .beforeNum = before});
      return true;
    }
    Release(s);
    if (!SameSlider(s, value, CurrentNum(s)))
      held.push_back({.page = page, .row = &s, .num = value});
    return true;
  }

  // Writes a preview row's earlier value back.
  void Restore(const Held &h) {
    const SettingRow &s = *h.row;
    if (s.commit != RowCommit::Preview)
      return;
    if (s.ui == engine::RowUi::Slider) {
      (void)WriteSlider(s, h.beforeNum);
      return;
    }
    const RowOpts o = OptsOf(s);
    if (h.beforeOption >= 0 && h.beforeOption < o.count)
      (void)WriteValue(s, o.opts[h.beforeOption]);
  }

  int NextEnabledOption(const SettingRow &s, int cur, int dir) {
    const RowOpts o = OptsOf(s);
    int next = cur;
    for (int i = 0; i < o.count; ++i) {
      next += dir;
      if (s.ui == engine::RowUi::SliderSteps) {
        // Stepped sliders clamp at the ends instead of wrapping.
        if (next < 0 || next >= o.count)
          return cur;
      } else if (next < 0) {
        next = o.count - 1;
      } else if (next >= o.count) {
        next = 0;
      }
      if (!OptionGrayed(s, o.opts[next]))
        return next;
    }
    return cur;
  }

  bool Disabled(const SettingRow &s) const {
    return (s.restart != nullptr && restartDisabled) ||
           (s.windowedGated && !Windowed()) ||
           (s.special == SettingSpecial::Monitor && SingleDisplay());
  }
};

SettingsModel::SettingsModel() : state_(std::make_unique<State>()) {}

SettingsModel::~SettingsModel() = default;

SettingsModel &SettingsModel::Get() {
  static SettingsModel model;
  return model;
}

void SettingsModel::Init() {
  State &st = *state_;
  st.held.clear();
  st.displayBefore.clear();
  st.restartStarts.clear();
  for (int p = 0; p < kSettingsPageCount; ++p) {
    const SettingsPageTable &table = Table(static_cast<SettingsPage>(p));
    for (int i = 0; i < table.count; ++i) {
      const auto restart = table.items[i].restart;
      if (rex::SettingBase *setting = restart ? restart() : nullptr)
        st.restartStarts.push_back({setting, setting->GetEntry()});
    }
  }
}

std::string SettingsModel::PageLabel(SettingsPage page) const {
  return Localized(Table(page).label);
}

bool SettingsModel::PageEditable(SettingsPage page) const {
  const SettingsPageTable &table = Table(page);
  for (int i = 0; i < table.count; ++i)
    if (state_->Shown(table.items[i]) &&
        table.items[i].ui != engine::RowUi::Action)
      return true;
  return false;
}

int SettingsModel::PendingCount(SettingsPage page) const {
  return static_cast<int>(std::ranges::count_if(
      state_->held, [&](const State::Held &h) { return h.page == page; }));
}

size_t SettingsModel::Count(SettingsPage page) const {
  return state_->Count(page);
}

std::string SettingsModel::Label(SettingsPage page, int index) const {
  const SettingRow *s = state_->Find(page, index);
  return s ? Localized(s->label) : "";
}

std::string SettingsModel::Description(SettingsPage page, int index) const {
  const SettingRow *s = state_->Find(page, index);
  return s ? Localized(s->desc) : "";
}

int SettingsModel::FindRow(SettingsPage page, const char *label) const {
  const auto &table = Table(page);
  int index = 0;
  for (int i = 0; i < table.count; ++i) {
    if (!state_->Shown(table.items[i]))
      continue;
    if (std::strcmp(table.items[i].label, label) == 0)
      return index;
    ++index;
  }
  return -1;
}

size_t SettingsModel::SlotCount(SettingsPage page) const {
  return static_cast<size_t>(state_->Slots(page).count);
}

std::string SettingsModel::SlotHeader(SettingsPage page, int slot) const {
  const State::PageSlots &p = state_->Slots(page);
  if (slot < 0 || slot >= p.count || !p.header[slot])
    return "";
  return Localized(p.header[slot]);
}

int SettingsModel::SlotToRow(SettingsPage page, int slot) const {
  const State::PageSlots &p = state_->Slots(page);
  return (slot < 0 || slot >= p.count) ? -1 : p.row[slot];
}

int SettingsModel::RowToSlot(SettingsPage page, int row) const {
  const State::PageSlots &p = state_->Slots(page);
  return (row < 0 || row >= p.rows) ? -1 : p.slot[row];
}

bool SettingsModel::RestartPending() const {
  return std::ranges::any_of(
      state_->restartStarts, [](const State::RestartStart &r) {
        return r.setting->GetText() != r.start.text;
      });
}

void SettingsModel::WithdrawRestart() {
  for (const State::RestartStart &r : state_->restartStarts) {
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

void SettingsModel::SetRestartDisabled(bool disabled) {
  state_->restartDisabled = disabled;
}

void SettingsModel::SetSurface(RowSurface surface) {
  state_->surface = surface;
}

std::string SettingsModel::ValueText(SettingsPage page, int index) const {
  State &st = *state_;
  const SettingRow *s = st.Find(page, index);
  if (!s)
    return "";
  if (s->ui == engine::RowUi::Slider)
    return SliderText(*s, st.ShownNum(*s));
  if (s->ui == engine::RowUi::Action)
    return "";
  return OptionLabel(*s, st.OptsOf(*s).opts[st.ShownIndex(*s)]);
}

bool SettingsModel::RestartBound(SettingsPage page, int index) const {
  const SettingRow *s = state_->Find(page, index);
  return s && s->restart != nullptr;
}

engine::RowUi SettingsModel::RowUi(SettingsPage page, int index) const {
  const SettingRow *s = state_->Find(page, index);
  return s ? s->ui : engine::RowUi::Buttons;
}

SettingAction SettingsModel::RowAction(SettingsPage page, int index) const {
  const SettingRow *s = state_->Find(page, index);
  return s ? s->action : SettingAction::None;
}

bool SettingsModel::Disabled(SettingsPage page, int index) const {
  const SettingRow *s = state_->Find(page, index);
  return s && state_->Disabled(*s);
}

int SettingsModel::OptionCount(SettingsPage page, int index) const {
  const SettingRow *s = state_->Find(page, index);
  return s ? state_->OptsOf(*s).count : 0;
}

std::string SettingsModel::OptionText(SettingsPage page, int index,
                                      int option) const {
  const SettingRow *s = state_->Find(page, index);
  if (!s)
    return "";
  const State::RowOpts o = state_->OptsOf(*s);
  if (option < 0 || option >= o.count)
    return "";
  return OptionLabel(*s, o.opts[option]);
}

int SettingsModel::SelectedOption(SettingsPage page, int index) const {
  const SettingRow *s = state_->Find(page, index);
  if (!s)
    return 0;
  if (s->ui == engine::RowUi::Slider || s->ui == engine::RowUi::Action)
    return 0;
  return state_->ShownIndex(*s);
}

bool SettingsModel::OptionDisabled(SettingsPage page, int index,
                                   int option) const {
  const SettingRow *s = state_->Find(page, index);
  if (!s)
    return false;
  const State::RowOpts o = state_->OptsOf(*s);
  if (option < 0 || option >= o.count)
    return false;
  return OptionGrayed(*s, o.opts[option]);
}

double SettingsModel::SliderFraction(SettingsPage page, int index) const {
  State &st = *state_;
  const SettingRow *s = st.Find(page, index);
  if (!s)
    return 0.0;
  if (s->ui == engine::RowUi::SliderSteps) {
    const int count = st.OptsOf(*s).count;
    if (count < 2)
      return 0.0;
    return static_cast<double>(st.ShownIndex(*s)) / (count - 1);
  }
  if (s->ui != engine::RowUi::Slider || s->smax <= s->smin)
    return 0.0;
  double f = (st.ShownNum(*s) - s->smin) / (s->smax - s->smin);
  return f < 0.0 ? 0.0 : (f > 1.0 ? 1.0 : f);
}

double SettingsModel::SliderMin(SettingsPage page, int index) const {
  const SettingRow *s = state_->Find(page, index);
  return s && s->ui == engine::RowUi::Slider ? s->smin : 0.0;
}

double SettingsModel::SliderMax(SettingsPage page, int index) const {
  const SettingRow *s = state_->Find(page, index);
  return s && s->ui == engine::RowUi::Slider ? s->smax : 0.0;
}

bool SettingsModel::Cycle(SettingsPage page, int index, int dir) {
  State &st = *state_;
  const SettingRow *row = st.Find(page, index);
  if (!row)
    return false;
  const SettingRow &s = *row;
  if (s.ui == engine::RowUi::Action || st.Disabled(s))
    return false;

  if (s.ui == engine::RowUi::Slider) {
    double cur = st.ShownNum(s);
    double next = cur + (dir > 0 ? s.sstep : -s.sstep);
    if (next < s.smin)
      next = s.smin;
    else if (next > s.smax)
      next = s.smax;
    if (next == cur)
      return false;
    return st.HoldNum(page, s, next);
  }

  const int cur = st.ShownIndex(s);
  const int next = st.NextEnabledOption(s, cur, dir > 0 ? 1 : -1);
  if (next == cur)
    return false;
  return st.HoldOption(page, s, next);
}

bool SettingsModel::SetSelectedOption(SettingsPage page, int index,
                                      int option) {
  State &st = *state_;
  const SettingRow *row = st.Find(page, index);
  if (!row)
    return false;
  const SettingRow &s = *row;
  if (s.ui == engine::RowUi::Slider || s.ui == engine::RowUi::Action ||
      st.Disabled(s))
    return false;
  const State::RowOpts o = st.OptsOf(s);
  if (option < 0 || option >= o.count)
    return false;
  if (OptionGrayed(s, o.opts[option]) || option == st.ShownIndex(s))
    return false;
  return st.HoldOption(page, s, option);
}

bool SettingsModel::SetSliderValue(SettingsPage page, int index,
                                   double value) {
  State &st = *state_;
  const SettingRow *row = st.Find(page, index);
  if (!row)
    return false;
  const SettingRow &s = *row;
  if (s.ui != engine::RowUi::Slider || st.Disabled(s))
    return false;
  double next = value;
  if (next < s.smin)
    next = s.smin;
  else if (next > s.smax)
    next = s.smax;
  if (SameSlider(s, next, st.ShownNum(s)))
    return false;
  return st.HoldNum(page, s, next);
}

SettingsApplied SettingsModel::Apply(SettingsPage page) {
  State &st = *state_;
  SettingsApplied out;
  st.displayBefore.clear();
  const SettingsPageTable &table = Table(page);
  for (int i = 0; i < table.count; ++i) {
    const SettingRow &s = table.items[i];
    const State::Held *held = st.HeldOf(s);
    if (!held || held->page != page)
      continue;
    const State::Held h = *held;
    st.Release(s);
    if (s.commit == RowCommit::Display) {
      const State::RowOpts o = st.OptsOf(s);
      st.displayBefore.push_back(
          {.row = &s, .option = o.opts[st.CurrentIndex(s)]});
      out.display = true;
    }
    if (s.ui == engine::RowUi::Slider) {
      (void)WriteSlider(s, h.num);
    } else {
      const State::RowOpts o = st.OptsOf(s);
      if (h.option < o.count)
        (void)WriteValue(s, o.opts[h.option]);
    }
    REXBD_DEBUG("config applied {}", Localized(s.label));
  }
  if (out.display)
    ApplyWindowSize();
  return out;
}

void SettingsModel::Discard(SettingsPage page) {
  State &st = *state_;
  for (const State::Held &h : st.held)
    if (h.page == page)
      st.Restore(h);
  std::erase_if(st.held,
                [&](const State::Held &h) { return h.page == page; });
}

void SettingsModel::DiscardAll() {
  State &st = *state_;
  for (const State::Held &h : st.held)
    st.Restore(h);
  st.held.clear();
}

void SettingsModel::ResetPage(SettingsPage page) {
  State &st = *state_;
  const SettingsPageTable &table = Table(page);
  for (int i = 0; i < table.count; ++i) {
    const SettingRow &s = table.items[i];
    if (!st.Shown(s) || !HasDefault(s) || st.Disabled(s))
      continue;
    if (s.ui == engine::RowUi::Slider) {
      (void)st.HoldNum(page, s,
                       std::clamp(s.binding.defaultValue(), s.smin, s.smax));
      continue;
    }
    const int option =
        s.special == SettingSpecial::Language
            ? st.IndexForCode(s, bd::cvars::Get().language.GetDefaultText())
            : st.IndexForValue(s, s.binding.defaultValue());
    (void)st.HoldOption(page, s, option);
  }
}

void SettingsModel::KeepDisplay() { state_->displayBefore.clear(); }

void SettingsModel::RevertDisplay() {
  State &st = *state_;
  for (const State::DisplayBefore &d : st.displayBefore)
    (void)WriteValue(*d.row, d.option);
  if (!st.displayBefore.empty())
    ApplyWindowSize();
  st.displayBefore.clear();
}

} // namespace bd::engine
