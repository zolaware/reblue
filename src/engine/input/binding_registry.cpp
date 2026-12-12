#include "engine/input/binding_registry.h"

#include <algorithm>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <rex/input_keys.h>
#include <rex/settings_registry.h>
#include <rex/string/text.h>
#include <rex/module.h>
#include <rex/hid/input_system.h>

#include "core/cvar_table.h"
#include "core/i18n.h"
#include "core/logging.h"
#include "engine/input/button_map.h"
#include "platform/platform.h"

namespace bd::engine {

namespace {

constexpr const char *kControlTypeCvar = "bd.opt_ctl_normal_type";

struct PadKeybind {
  u16 code;
  const char *cvar;
};

constexpr PadKeybind kPadKeybinds[] = {
    {0, "hid.keybind_dpad_up"},          {1, "hid.keybind_dpad_down"},
    {2, "hid.keybind_dpad_left"},        {3, "hid.keybind_dpad_right"},
    {4, "hid.keybind_start"},            {5, "hid.keybind_back"},
    {6, "hid.keybind_lstick_press"},     {7, "hid.keybind_rstick_press"},
    {8, "hid.keybind_a"},                {9, "hid.keybind_b"},
    {10, "hid.keybind_x"},               {11, "hid.keybind_y"},
    {12, "hid.keybind_left_trigger"},    {13, "hid.keybind_right_trigger"},
    {14, "hid.keybind_left_shoulder"},   {15, "hid.keybind_right_shoulder"},
    {16, "hid.keybind_lstick_up"},       {17, "hid.keybind_lstick_down"},
    {18, "hid.keybind_lstick_right"},    {19, "hid.keybind_lstick_left"},
    {20, "hid.keybind_rstick_up"},       {21, "hid.keybind_rstick_down"},
    {22, "hid.keybind_rstick_right"},    {23, "hid.keybind_rstick_left"},
};

std::string OldKeys(int padButton) {
  for (const PadKeybind &bind : kPadKeybinds) {
    if (static_cast<int>(bind.code) == padButton)
      return CvarGet(bind.cvar);
  }
  return {};
}

bool StoredKeys(int padButton) {
  for (const PadKeybind &bind : kPadKeybinds) {
    if (static_cast<int>(bind.code) == padButton)
      return CvarIsSet(bind.cvar);
  }
  return false;
}

bool AnyStoredKeys() {
  for (const PadKeybind &bind : kPadKeybinds) {
    if (CvarIsSet(bind.cvar))
      return true;
  }
  return false;
}

bool MouseSource(const Source &source) {
  if (source.type == SourceKind::kMouseWheel)
    return true;
  if (source.type != SourceKind::kKey)
    return false;
  const auto vk = static_cast<rex::VirtualKey>(source.code);
  return vk == rex::VirtualKey::kLButton ||
         vk == rex::VirtualKey::kRButton ||
         vk == rex::VirtualKey::kMButton ||
         vk == rex::VirtualKey::kXButton1 ||
         vk == rex::VirtualKey::kXButton2;
}

int DefaultPadButton(std::span<const Source> sources) {
  for (const Source &source : sources) {
    if (source.type == SourceKind::kPadButton)
      return static_cast<int>(source.code);
  }
  return -1;
}

constexpr std::string_view kRetiredMouseLook = "MouseXY";

std::string CvarName(Action action) {
  return std::string("bind.") + Describe(action).name;
}

rex::PadAxes ToPadAxes(AxisPair axis) {
  switch (axis) {
  case AxisPair::Left:
    return rex::PadAxes::kLeft;
  case AxisPair::Right:
    return rex::PadAxes::kRight;
  case AxisPair::None:
    break;
  }
  return rex::PadAxes::kNone;
}

// A plain list from a retired cvar, with the same folding of repeats the set
// applies to a bind.
std::vector<Source> ParseOldList(Action action, std::string_view value) {
  std::vector<Source> out;
  size_t pos = 0;
  while (pos <= value.size()) {
    const size_t comma = value.find(',', pos);
    const bool last = comma == std::string_view::npos;
    const std::string_view token = rex::string::Trim(
        value.substr(pos, last ? std::string_view::npos : comma - pos));
    pos = last ? value.size() + 1 : comma + 1;
    if (token.empty() || token == kRetiredMouseLook)
      continue;
    const auto parsed =
        REX_INTERFACE(rex::hid::IInputSystem)->ParseInputSource(token);
    if (!parsed) {
      REXBD_WARN("[input] {} bind token '{}' failed to parse",
                  ToString(action), token);
      continue;
    }
    const bool repeat =
        std::any_of(out.begin(), out.end(), [&](const Source &have) {
          return rex::IsSameInput(have, *parsed);
        });
    if (!repeat)
      out.push_back(*parsed);
  }
  return out;
}

constexpr int kAxisKeyButtons[2][4] = {
    {16, 17, 19, 18},
    {20, 21, 23, 22},
};

bool AxisKeys(AxisPair pair, std::string &out) {
  const int which = static_cast<int>(pair);
  if (which < 0 || which > 1)
    return false;
  out.clear();
  bool stored = false;
  for (const int button : kAxisKeyButtons[which]) {
    const std::string value = OldKeys(button);
    const std::string_view token =
        rex::string::Trim(std::string_view(value).substr(0, value.find(',')));
    if (token.empty())
      return false;
    stored = stored || StoredKeys(button);
    if (!out.empty())
      out += ",";
    out += token;
  }
  return stored;
}

std::string Localized(const char *key) {
  return (key && *key) ? i18n::Text(key) : std::string();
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

Bindings &Bindings::Get() {
  static Bindings instance;
  return instance;
}

void Bindings::Init(rex::hid::IInputSystem &input) {
  input_ = &input;
  for (int i = 0; i < kActionCount; ++i)
    descriptions_[i] = std::string("Inputs bound to the '") +
                       Describe(static_cast<Action>(i)).name + "' action";
}

void Bindings::Register() {
  if (!input_)
    return;
  rex::SettingsRegistry &registry = REX_SETTINGS();
  size_t count = 0;
  for (int i = 0; i < kActionCount; ++i) {
    const auto action = static_cast<Action>(i);
    const std::string name = CvarName(action);
    slot_[i] = -1;
    if (registry.IsAlias(name) || registry.Find(name)) {
      REXBD_ERROR("[input] {} not registered, the name is already taken",
                  name);
      continue;
    }
    const ActionDesc &desc = Describe(action);
    slot_[i] = static_cast<int>(count);
    descs_[count++] = {.name = desc.name,
                       .defaults = desc.defaults,
                       .description = descriptions_[i],
                       .group = static_cast<u32>(desc.context),
                       .axes = ToPadAxes(desc.axis),
                       .conflict_mask = desc.owners,
                       .shares_with = SharedWith(action)};
  }
  set_ = input_->CreateBindingSet(
      std::span<const rex::hid::BindingConfig>(descs_.data(), count), "bind");
  if (auto added = set_->Register(registry); !added) {
    REXBD_ERROR("[input] binds not registered: {}", added.error().message);
    set_.reset();
  }
}

int Bindings::Slot(Action action) const {
  const int i = static_cast<int>(action);
  return set_ && i >= 0 && i < kActionCount ? slot_[i] : -1;
}

void Bindings::Shutdown() {
  if (!set_)
    return;
  set_->Unregister();
  // The set must not outlive the input system, and this singleton does.
  set_.reset();
  for (auto &sources : frame_)
    sources.clear();
  frame_generation_ = 0;
}

void Bindings::Migrate() {
  auto &hid = *REX_INTERFACE(rex::hid::IInputSystem);
  if (migrated_)
    return;

  for (int i = 0; i < kActionCount; ++i) {
    const auto action = static_cast<Action>(i);
    if (Slot(action) >= 0 && CvarIsSet(CvarName(action))) {
      migrated_ = true;
      return;
    }
  }

  int type = 0;
  bool haveType = CvarIsSet(kControlTypeCvar);
  if (haveType) {
    type = bd::cvars::Get().opt_ctl_normal_type.Get();
    haveType = type > 0 && type < ButtonMap::kControlTypes;
  }
  const bool haveKeys = AnyStoredKeys();
  if (!haveType && !haveKeys) {
    migrated_ = true;
    return;
  }

  int rowId[kActionCount];
  bool rowRead = false;
  for (int i = 0; i < kActionCount; ++i) {
    const auto action = static_cast<Action>(i);
    const ActionDesc &desc = Describe(action);
    rowId[i] = -1;
    if (!haveType || desc.context == ActionContext::Mechat || desc.slot < 0 ||
        desc.fixedId >= 0)
      continue;
    rowId[i] = ButtonMap::ShippedId(action, type);
    rowRead = rowRead || rowId[i] >= 0;
  }
  if (haveType && !rowRead)
    return;
  migrated_ = true;

  int seeded = 0;
  for (int i = 0; i < kActionCount; ++i) {
    const auto action = static_cast<Action>(i);
    const ActionDesc &desc = Describe(action);
    if (desc.kind == ActionKind::Dispatched || Slot(action) < 0)
      continue;

    std::string value;
    if (desc.axis != AxisPair::None) {
      if (!AxisKeys(desc.axis, value))
        continue;
      for (const Source &source : Sources(action)) {
        if (source.type != SourceKind::kPadAxes)
          continue;
        const std::string token = hid.InputSourceToString(source);
        if (!token.empty())
          value += "," + token;
      }
    } else {
      const int stock = desc.fixedId >= 0
                            ? int(desc.fixedId)
                            : DefaultPadButton(Sources(action));
      const int chosen = rowId[i] >= 0 ? rowId[i] : stock;
      if (chosen < 0)
        continue;
      if (chosen == stock && !StoredKeys(chosen))
        continue;

      for (const Source &source : ParseOldList(action, OldKeys(chosen))) {
        if (source.type != SourceKind::kKey || MouseSource(source))
          continue;
        const std::string token = hid.InputSourceToString(source);
        if (token.empty())
          continue;
        if (!value.empty())
          value += ",";
        value += token;
      }
      for (const Source &source : Sources(action)) {
        if (source.type == SourceKind::kKey && !MouseSource(source))
          continue;
        Source moved = source;
        if (source.type == SourceKind::kPadButton && int(source.code) == stock)
          moved.code = static_cast<u16>(chosen);
        const std::string token = hid.InputSourceToString(moved);
        if (token.empty())
          continue;
        if (!value.empty())
          value += ",";
        value += token;
      }
    }
    CvarSet(CvarName(action), value);
    ++seeded;
  }
  ReportParseErrors();
  if (!seeded)
    return;

  const std::string from =
      haveType ? "controller type " + std::to_string(type) + " and its keys"
               : "the keys it had bound";
  REXBD_INFO("input profile migrated: {} binds seeded from {}", seeded, from);
}

std::vector<Source> Bindings::Sources(Action action) const {
  const int slot = Slot(action);
  return slot < 0 ? std::vector<Source>() : set_->GetSources(size_t(slot));
}

std::span<const Source> Bindings::FrameSources(Action action) const {
  const int i = static_cast<int>(action);
  return frame_[(i < 0 || i >= kActionCount) ? 0 : size_t(i)];
}

bool Bindings::WheelBound(OwnerMask owners) const {
  for (int i = 0; i < kActionCount; ++i) {
    const Action action = static_cast<Action>(i);
    const ActionDesc &desc = Describe(action);
    if (desc.kind != ActionKind::Mapped || !(desc.owners & owners))
      continue;
    for (const Source &source : frame_[size_t(i)]) {
      if (source.type == SourceKind::kMouseWheel)
        return true;
    }
  }
  return false;
}

void Bindings::Reload() {
  if (!set_)
    return;
  const u32 generation = set_->GetGeneration();
  if (generation == frame_generation_)
    return;
  for (size_t i = 0; i < kActionCount; ++i)
    frame_[i] = Sources(static_cast<Action>(i));
  frame_generation_ = generation;
}

bool Bindings::SetSource(Action action, int slot, const Source &source) {
  const int at = Slot(action);
  if (slot < 0 || at < 0)
    return false;
  const bool ok =
      set_->SetSource(size_t(at), static_cast<size_t>(slot), source);
  ReportParseErrors();
  return ok;
}

bool Bindings::SetSources(Action action, std::span<const Source> sources) {
  const int at = Slot(action);
  if (at < 0)
    return false;
  const bool ok = set_->SetSources(size_t(at), sources);
  ReportParseErrors();
  return ok;
}

bool Bindings::Reset(Action action) {
  const int at = Slot(action);
  if (at < 0)
    return false;
  const bool ok = set_->Reset(size_t(at));
  ReportParseErrors();
  return ok;
}

bool Bindings::ResetContext(ActionContext context) {
  if (!set_)
    return false;
  const bool ok = set_->ResetGroup(static_cast<u32>(context));
  ReportParseErrors();
  return ok;
}

std::vector<Action> Bindings::Conflicts(Action action,
                                        const Source &source) const {
  std::vector<Action> out;
  const int own = Slot(action);
  if (own < 0)
    return out;
  for (const size_t found : set_->FindConflicts(size_t(own), source)) {
    for (int i = 0; i < kActionCount; ++i) {
      if (slot_[i] == int(found)) {
        out.push_back(static_cast<Action>(i));
        break;
      }
    }
  }
  return out;
}

// The retired mouse look token is dropped silently, as it always was.
void Bindings::ReportParseErrors() {
  if (!set_)
    return;
  for (const std::string &msg : set_->TakeParseErrors()) {
    if (msg.find(kRetiredMouseLook) != std::string::npos)
      continue;
    REXBD_WARN("[input] {}", msg);
  }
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
