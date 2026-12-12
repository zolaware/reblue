/**
 * @file    engine/menus/config_menu.cpp
 * @brief   ConfigMenu lifecycle, menu discovery and state machine.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "engine/menus/config_menu.h"
#include "core/cvar_table.h"
#include "core/i18n.h"
#include "core/logging.h"
#include "core/memory_helpers.h"
#include "engine/menus/settings_model.h"
#include "engine/achievements/achievements.h"
#include "engine/d2anime/anime_mouse.h"
#include "engine/d2anime/d2anime.h"
#include "engine/input/binding_registry.h"
#include "engine/input/input_sources.h"
#include "engine/sfx.h"
#include "engine/glyph_set.h"
#include "engine/menus/config_layout.h"
#include "engine/menus/config_menu_data.h"
#include "engine/menus/title_task.h"
#include "engine/task.h"
#include "platform/platform.h"

#include <algorithm>
#include <chrono>

#include <rex/app/app.h>
#include <rex/ppc/call.h>
#include <rex/string/text.h>
#include <rex/ppc/hook.h>
#include <rex/types.h>
#include <rex/hid/input_system.h>

namespace bd::engine {

namespace {

static_assert(ConfigMenu::kFooterCaps ==
              std::size(ConfigLayout::kFooterGlyphs));

constexpr const char *kBreadcrumbSeparator = "/";

// The list each Extras side list row leads to, in ConfigLayout::kExtrasKeys
// order.
constexpr ConfigMenu::State kExtrasLists[] = {
    ConfigMenu::State::ModList, ConfigMenu::State::DLCList,
    ConfigMenu::State::AchvList, ConfigMenu::State::LangList};
static_assert(static_cast<int>(std::size(kExtrasLists)) ==
              ConfigLayout::kExtrasCount);

void OpenList(AnimeMenu menu) {
  menu.SetActive(true);
  menu.AttachCursor();
}

template <class Rows> constexpr bool RowsInOrder(const Rows &rows) {
  for (size_t i = 0; i < rows.size(); ++i)
    if (rows[i].state != ConfigMenu::State(i))
      return false;
  return true;
}

} // namespace

constexpr std::array<ConfigMenu::StateRow, size_t(ConfigMenu::State::Count)>
ConfigMenu::BuildStates() {
  return {{
        {State::Init, InputOwner::Config, nullptr, false, true, nullptr, nullptr, nullptr,
         nullptr, nullptr},
        {State::Section, InputOwner::Config, &ConfigMenu::ContentMenu, true, false,
         &ConfigMenu::SectionMenu, &ConfigMenu::ExitSection,
         &ConfigMenu::EnterSection, &ConfigMenu::RefreshSection,
         &ConfigMenu::HandleSection},
        {State::Extras, InputOwner::Config, &ConfigMenu::ContentMenu, true,
         false, &ConfigMenu::ExtrasMenu, &ConfigMenu::ExitExtras,
         &ConfigMenu::EnterExtras, &ConfigMenu::RefreshExtras,
         &ConfigMenu::HandleExtras},
        {State::ModList, InputOwner::ConfigMods, &ConfigMenu::ModsMenu, true, false,
         &ConfigMenu::ModsIfAny, &ConfigMenu::ExitModList,
         &ConfigMenu::EnterModList, &ConfigMenu::RefreshModList,
         &ConfigMenu::HandleModlist},
        {State::DLCList, InputOwner::ConfigDLC, &ConfigMenu::DLCMenu, true, false,
         &ConfigMenu::DLCIfAny, &ConfigMenu::ExitDLCList,
         &ConfigMenu::EnterDLCList, &ConfigMenu::RefreshDLCList,
         &ConfigMenu::HandleDLCList},
        {State::LangList, InputOwner::ConfigLanguages, &ConfigMenu::LanguagesMenu, true, false,
         &ConfigMenu::LanguagesIfAny, &ConfigMenu::ExitLangList,
         &ConfigMenu::EnterLangList, &ConfigMenu::RefreshLangList,
         &ConfigMenu::HandleLangList},
        {State::LangAdd, InputOwner::Config, &ConfigMenu::LanguagesMenu, true,
         false, &ConfigMenu::NoMenu, &ConfigMenu::ExitConfirm,
         &ConfigMenu::EnterLangAdd, nullptr, &ConfigMenu::HandleLangAdd},
        {State::LangPick, InputOwner::Config, &ConfigMenu::LanguagesMenu, true,
         false, &ConfigMenu::NoMenu, &ConfigMenu::ExitConfirm,
         &ConfigMenu::EnterLangPick, nullptr, &ConfigMenu::HandleLangPick},
        {State::LangJob, InputOwner::Config, &ConfigMenu::LanguagesMenu, true,
         false, &ConfigMenu::NoMenu, &ConfigMenu::ExitNotice,
         &ConfigMenu::EnterLangJob, &ConfigMenu::RefreshLangJob,
         &ConfigMenu::HandleLangJob},
        {State::LangNotice, InputOwner::Config, &ConfigMenu::LanguagesMenu,
         true, false, &ConfigMenu::NoMenu, &ConfigMenu::ExitNotice,
         &ConfigMenu::EnterLangNotice, &ConfigMenu::RefreshLangNotice,
         &ConfigMenu::HandleLangNotice},
        {State::AchvList, InputOwner::Config, &ConfigMenu::AchvMenu, true, false,
         &ConfigMenu::AchvMenu, &ConfigMenu::ExitAchvList,
         &ConfigMenu::EnterAchvList, &ConfigMenu::RefreshAchvList,
         &ConfigMenu::HandleAchvlist},
        {State::Settings, InputOwner::Config, &ConfigMenu::SettingsMenu, true, false,
         &ConfigMenu::SettingsMenu, &ConfigMenu::ExitSettings,
         &ConfigMenu::EnterSettings, &ConfigMenu::RefreshSettings,
         &ConfigMenu::HandleSettings},
        {State::Keybinds, InputOwner::ConfigBinds, &ConfigMenu::BindsMenu, false, false,
         &ConfigMenu::BindsMenu, &ConfigMenu::ExitKeybinds,
         &ConfigMenu::EnterKeybinds, &ConfigMenu::RefreshKeybinds,
         &ConfigMenu::HandleKeybinds},
        {State::KeybindCapture, InputOwner::Capture, &ConfigMenu::BindsMenu, false, false,
         &ConfigMenu::NoMenu, &ConfigMenu::ExitKeybinds,
         &ConfigMenu::EnterKeybindCapture, &ConfigMenu::RefreshKeybinds,
         &ConfigMenu::HandleKeybindCapture},
        {State::Reorder, InputOwner::Config, &ConfigMenu::ModsMenu, true, false,
         &ConfigMenu::ModsIfAny, nullptr, &ConfigMenu::EnterReorder,
         &ConfigMenu::RefreshReorder, &ConfigMenu::HandleReorder},
        {State::ConfirmDelete, InputOwner::Config, nullptr, false, true,
         &ConfigMenu::NoMenu,
         &ConfigMenu::ExitConfirm, &ConfigMenu::EnterConfirmDelete, nullptr,
         &ConfigMenu::HandleConfirmDelete},
        {State::ConfirmReboot, InputOwner::Config, nullptr, false, true,
         &ConfigMenu::NoMenu,
         &ConfigMenu::ExitConfirm, &ConfigMenu::EnterConfirmReboot, nullptr,
         &ConfigMenu::HandleConfirmReboot},
        {State::ConfirmResetBinds, InputOwner::Config, nullptr, false, true,
         &ConfigMenu::NoMenu,
         &ConfigMenu::ExitConfirm, &ConfigMenu::EnterConfirmResetBinds, nullptr,
         &ConfigMenu::HandleConfirmResetBinds},
        {State::ConfirmLeave, InputOwner::Config, nullptr, false, true,
         &ConfigMenu::NoMenu, &ConfigMenu::ExitConfirm,
         &ConfigMenu::EnterConfirmLeave, nullptr,
         &ConfigMenu::HandleConfirmLeave},
        {State::ConfirmDisplay, InputOwner::Config, nullptr, false, true,
         &ConfigMenu::NoMenu, &ConfigMenu::ExitConfirm,
         &ConfigMenu::EnterConfirmDisplay, &ConfigMenu::RefreshConfirmDisplay,
         &ConfigMenu::HandleConfirmDisplay},
        {State::Closing, InputOwner::Config, nullptr, false, true, nullptr,
         nullptr, &ConfigMenu::EnterClosing, nullptr, nullptr},
  }};
}

const std::array<ConfigMenu::StateRow, size_t(ConfigMenu::State::Count)>
    ConfigMenu::kStates = [] {
      constexpr auto rows = BuildStates();
      static_assert(RowsInOrder(rows));
      return rows;
    }();

std::array<AnimeMenu *, ConfigMenu::kMenuCount> ConfigMenu::Menus() {
  std::array<AnimeMenu *, kMenuCount> all = {
      &section_menu_,  &extras_menu_,   &modlist_menu_,
      &dlclist_menu_,  &langlist_menu_, &achvlist_menu_,
      &bind_menu_};
  for (int p = 0; p < kSettingsPageCount; ++p)
    all[kFixedMenus + p] = &settings_menus_[p];
  return all;
}

void ConfigMenu::ResetInteraction() {
  wants_restart_ = false;
  reboot_accepted_ = false;
  cursor_.Reset();
  reorder_origin_ = -1;
  capture_slot_ = -1;
  conflict_shown_ = false;
}

void ConfigMenu::ResetMenus() {
  bind_menu_.SetVerticalOnly(false);
  for (auto *m : Menus())
    *m = AnimeMenu();
}

bool ConfigMenu::MenusReady() {
  for (auto *m : Menus())
    if (!*m)
      return false;
  return true;
}

void ConfigMenu::ShowOnly(std::initializer_list<AnimeMenu *> visible) {
  for (auto *m : Menus())
    m->SetVisibleAndPlay(std::find(visible.begin(), visible.end(), m) !=
                         visible.end());
}

const char *ConfigMenu::DeleteKindName(DeleteKind kind) {
  switch (kind) {
  case DeleteKind::DLC:
    return "dlc";
  case DeleteKind::Language:
    return "language";
  default:
    return "mod";
  }
}

ConfigMenu::State ConfigMenu::SectionState(int cursor) const {
  if (cursor < 0 || cursor >= GetLayout().SectionCount())
    return State::Section;
  return cursor == static_cast<int>(SettingsPage::Extras) ? State::Extras
                                                          : State::Settings;
}

ConfigMenu::State ConfigMenu::ExtrasState(int cursor) {
  return cursor >= 0 && cursor < ConfigLayout::kExtrasCount
             ? kExtrasLists[cursor]
             : kExtrasLists[0];
}

int ConfigMenu::ExtrasRow(State list) {
  for (int row = 0; row < ConfigLayout::kExtrasCount; ++row)
    if (kExtrasLists[row] == list)
      return row;
  return 0;
}

bool ConfigMenu::OpensFromExtras(State state) {
  switch (state) {
  case State::ModList:
  case State::DLCList:
  case State::LangList:
  case State::AchvList:
    return true;
  default:
    return false;
  }
}

bool ConfigMenu::UnderExtras(State state) {
  switch (state) {
  case State::Extras:
  case State::Reorder:
  case State::LangAdd:
  case State::LangPick:
  case State::LangJob:
  case State::LangNotice:
    return true;
  default:
    return OpensFromExtras(state);
  }
}

// A list Extras opens can be the first state of a rebuilt menu, so it puts
// both side lists on its row rather than trusting the way it came in.
void ConfigMenu::HoldExtras(State list) {
  section_menu_.SetCursorIndex(static_cast<int>(SettingsPage::Extras));
  extras_menu_.SetCursorIndex(ExtrasRow(list));
}

ConfigMenu::State ConfigMenu::ContentState() const {
  switch (state_) {
  case State::Section:
    return SectionState(section_menu_.CursorIndex());
  case State::Extras:
    return ExtrasState(extras_menu_.CursorIndex());
  default:
    return state_;
  }
}

AnimeMenu *ConfigMenu::ContentMenu() {
  switch (ContentState()) {
  case State::Settings:
    return &CurrentSettingsList();
  case State::ModList:
  case State::Reorder:
    return &modlist_menu_;
  case State::DLCList:
    return &dlclist_menu_;
  case State::LangList:
  case State::LangAdd:
  case State::LangPick:
  case State::LangJob:
  case State::LangNotice:
    return &langlist_menu_;
  case State::AchvList:
    return &achvlist_menu_;
  default:
    return nullptr;
  }
}

// A settings page is picked here rather than on entry, so the sidebar shows the
// page it is standing on and A only has to hand it the focus.
void ConfigMenu::SyncPreview(int cursor) {
  const State next = SectionState(cursor);
  if (next == State::Settings)
    settings_page_ = static_cast<SettingsPage>(cursor);

  ApplyVisibility();
  SetDetailsHeader("");
  UpdateBreadcrumb();
  ShowExtrasOverview(next == State::Extras);
  UpdateCaptions();
}

// The one place that decides which lists a state shows. The settings pages keep
// the sidebar beside them, mirroring the mod and DLC views.
void ConfigMenu::ApplyVisibility() {
  const StateRow &row = kStates[static_cast<size_t>(state_)];
  if (row.keepShown)
    return;

  AnimeMenu *list = (this->*row.shown)();
  AnimeMenu *side = UnderExtras(state_) ? &extras_menu_ : &section_menu_;
  if (row.sidebar)
    ShowOnly({side, list});
  else
    ShowOnly({list});
}

AnimeMenu *ConfigMenu::SectionMenu() { return &section_menu_; }
AnimeMenu *ConfigMenu::ExtrasMenu() { return &extras_menu_; }
AnimeMenu *ConfigMenu::ModsMenu() { return &modlist_menu_; }
AnimeMenu *ConfigMenu::DLCMenu() { return &dlclist_menu_; }
AnimeMenu *ConfigMenu::LanguagesMenu() { return &langlist_menu_; }
AnimeMenu *ConfigMenu::AchvMenu() { return &achvlist_menu_; }
AnimeMenu *ConfigMenu::SettingsMenu() { return &CurrentSettingsList(); }
AnimeMenu *ConfigMenu::BindsMenu() { return &bind_menu_; }
AnimeMenu *ConfigMenu::NoMenu() { return nullptr; }

AnimeMenu *ConfigMenu::ModsIfAny() {
  return vfs::VFS::Get().Mods().Count() > 0 ? &modlist_menu_ : nullptr;
}

AnimeMenu *ConfigMenu::DLCIfAny() {
  return ContentRowCount() > 0 ? &dlclist_menu_ : nullptr;
}

AnimeMenu *ConfigMenu::LanguagesIfAny() {
  return LanguageCount() > 0 ? &langlist_menu_ : nullptr;
}

void ConfigMenu::ActivateOnly(AnimeMenu *target) {
  for (auto *m : Menus())
    m->SetActive(m == target);
}

void ConfigMenu::SetDetailsHeader(const std::string &details) {
  GetLayout().hdrDetails.set(details);
}

const char *ConfigMenu::ScreenKey(State state) {
  switch (state) {
  case State::ModList:
  case State::Reorder:
    return "menu.header.mods";
  case State::DLCList:
    return "menu.header.addons";
  case State::LangList:
  case State::LangAdd:
  case State::LangPick:
  case State::LangJob:
  case State::LangNotice:
    return "menu.header.languages";
  case State::AchvList:
    return "menu.header.achievements";
  case State::Keybinds:
  case State::KeybindCapture:
    return "settings.controls.bindings.label";
  default:
    return nullptr;
  }
}

// A popup keeps the screen it opened over, and with it that screen's path.
void ConfigMenu::UpdateBreadcrumb() {
  if (kStates[static_cast<size_t>(state_)].keepShown)
    return;
  SettingsModel &model = SettingsModel::Get();
  const State content = ContentState();
  std::string parent, screen;
  if (const char *screenKey = ScreenKey(content)) {
    parent = model.PageLabel(
        content == State::Keybinds || content == State::KeybindCapture
            ? SettingsPage::Controls
            : SettingsPage::Extras);
    screen = i18n::Text(screenKey);
  } else if (content == State::Settings) {
    screen = model.PageLabel(settings_page_);
  } else if (content == State::Extras) {
    screen = model.PageLabel(SettingsPage::Extras);
  }

  const auto width = [](const std::string &text) {
    return static_cast<double>(
        AnimeData::TextWidth(rex::string::ToUTF16(text), kCrumbFontW));
  };
  auto &layout = GetLayout();
  layout.crumbParent.set(parent);
  layout.crumbScreen.set(screen);
  if (parent.empty()) {
    layout.crumbSep.set("");
    layout.crumbSepX.set(0.0);
    layout.crumbScreenX.set(0.0);
    return;
  }
  const double sepX = width(parent) + kCrumbSpace;
  layout.crumbSep.set(kBreadcrumbSeparator);
  layout.crumbSepX.set(sepX);
  layout.crumbScreenX.set(sepX + width(kBreadcrumbSeparator) + kCrumbSpace);
}

void ConfigMenu::SetKeybindChrome(const char *hintKey) {
  auto &layout = GetLayout();
  layout.kbNotice.set(conflict_shown_ ? i18n::Fmt("menu.hint.conflict",
                                                  conflict_label_.c_str())
                                       : std::string());
  layout.kbHint.set(hintKey ? i18n::Text(hintKey) : std::string());
  layout.kbChromeVis.set(1.0);
}

void ConfigMenu::SetFooter(const FooterLabels &f) {
  auto &layout = GetLayout();
  const auto prompt = [](vString &label, vFloat &vis, const char *key) {
    label.set(key ? i18n::Text(key) : std::string());
    vis.set(key ? 1.0 : -1.0);
  };
  prompt(layout.ftrA, layout.ftrAVis, f.a);
  prompt(layout.ftrX, layout.ftrXVis, f.x);
  prompt(layout.ftrY, layout.ftrYVis, f.y);
  prompt(layout.ftrBack, layout.ftrBackVis, f.back);
  layout.ftrBVis.set(f.prompts ? 1.0 : -1.0);
  const std::array<Action, kFooterCaps> binds = {
      f.aBind, Action::Cancel, f.xBind, f.yBind, f.backBind};
  if (binds != footer_binds_) {
    footer_binds_ = binds;
    glyph_gen_ = 0;
  }
  if (f.b)
    layout.ftrB.set(i18n::Text(f.b));
  PlaceFooter();
}

// Every screen orders the prompts the same way, the primary action, the two
// secondary ones, Back, and the page action. A hidden prompt leaves no gap.
void ConfigMenu::PlaceFooter() {
  auto &layout = GetLayout();
  const struct {
    const vFloat &vis;
    const vString &label;
    vFloat &x;
  } order[] = {{layout.ftrAVis, layout.ftrA, layout.ftrAX},
               {layout.ftrXVis, layout.ftrX, layout.ftrXX},
               {layout.ftrYVis, layout.ftrY, layout.ftrYX},
               {layout.ftrBVis, layout.ftrB, layout.ftrBX},
               {layout.ftrBackVis, layout.ftrBack, layout.ftrBackX}};

  const auto width = [](const std::string &text, int fontW) {
    return static_cast<double>(
        AnimeData::TextWidth(rex::string::ToUTF16(text), fontW));
  };
  double used = 0.0;
  int shown = 0;
  for (const auto &p : order) {
    if (p.vis.value() <= 0.0)
      continue;
    used += kFooterLabelStep + width(p.label.value(), kFooterFontW);
    ++shown;
  }
  const double limit = kScreenW - VersionFootnote::kMargin -
                       width(VersionFootnote::Text(), VersionFootnote::kFontW) -
                       kFooterFootnoteGap;
  double gap = kFooterGap;
  if (shown > 1 && kFooterStartX + used + (shown - 1) * gap > limit)
    gap = std::max<double>(kFooterMinGap, (limit - kFooterStartX - used) /
                                              (shown - 1));

  double x = 0.0;
  for (const auto &p : order) {
    if (p.vis.value() <= 0.0)
      continue;
    p.x.set(x);
    x += kFooterLabelStep + width(p.label.value(), kFooterFontW) + gap;
  }
}

void ConfigMenu::Create(Task parent, Surface surface, PPCFunc *parentUpdate) {
  // Before the CSV is generated: its defaults are baked from the catalog.
  i18n::SyncLocale();

  state_ = State::Init;
  surface_ = surface;
  parent_update_ = parentUpdate;
  active_ = false;
  dirty_ = false;
  ResetInteraction();
  capture_chip_ = -1;
  last_bind_slot_ = 0;
  settings_page_ = SettingsPage::Game;
  glyph_gen_ = 0;
  ResetMenus();

  Mount();
  task_ = D2AnimeTask::Load(parent, ConfigLayoutPath().c_str(),
                            D2AnimeTask::Reveal::Held);
  if (!task_) {
    REXBD_ERROR("config LoadAsync failed");
    Unmount();
    active_ = false;
    return;
  }

  // A previous life's popup died with its parent's task tree, the handle must
  // not carry into this one.
  confirm_popup_.Reset();
  notice_popup_.Reset();

  // TaskBase__ctor sets the structural parent. The notification link is what
  // TitleTask__OnChildComplete fires on, so only the title surface wires it:
  // in-game the parent is the camp task, whose notify slot is not ours to
  // take.
  if (surface == Surface::Title) {
    TitleTask(parent.Address()).SetChild(task_);
    task_.SetNotifyParent(parent);
  }

  active_ = true;

  // Section titles are entries of the settings lists, so the pointer has to be
  // told not to park on one. Cleared in Destroy, since the filter outlives the
  // menu otherwise.
  MenuMouse::Get().SetRowFilter([this](u32 listVA, int index) {
    if (bind_menu_.Address() == listVA)
      return BindAt(index).Bindable();
    if (dlclist_menu_.Address() == listVA)
      return index != ContentBreakSlot();
    for (int p = 0; p < kSettingsPageCount; ++p) {
      if (settings_menus_[p].Address() != listVA)
        continue;
      return SettingsModel::Get().SlotToRow(static_cast<SettingsPage>(p),
                                            index) >= 0;
    }
    return true;
  });
  REXBD_DEBUG("config child task at 0x{:08X}", task_.Address());
}

void ConfigMenu::DiscardSettings() {
  SettingsModel &model = SettingsModel::Get();
  if (state_ == State::ConfirmDisplay) {
    model.RevertDisplay();
    if (display_saved_)
      bd::cvars::Get().Flush();
  }
  model.DiscardAll();
  leave_slot_ = -1;
}

void ConfigMenu::Destroy() {
  const bool restart = reboot_accepted_;
  MenuMouse::Get().SetRowFilter(nullptr);
  installer::LanguageJob::Get().Cancel();
  DiscardSettings();

  if (dirty_) {
    SaveAndReload();
    dirty_ = false;
  }

  // Leaving without an accepted restart puts the restart rows back to their
  // startup values. A menu rebuild is not a way out.
  if (!wants_restart_ && !reboot_accepted_ && RestartPending())
    SettingsModel::Get().WithdrawRestart();

  bd::cvars::Get().Flush();

  task_.Kill();
  // A live popup is a child of task_ and dies with it, so drop the handle
  // without Kill() so no DEAD flag write reaches freed engine memory later.
  confirm_popup_.Reset();
  notice_popup_.Reset();
  ResetMenus();

  if (!wants_restart_)
    resume_state_ = State::Section;

  state_ = State::Init;
  active_ = false;
  ResetInteraction();

  Unmount();

  REXBD_DEBUG("config destroyed");
  if (restart)
    rex::app::RequestTitleRestart();
}

void ConfigMenu::Reset() {
  task_ = D2AnimeTask();
  confirm_popup_.Reset();
  notice_popup_.Reset();
  ResetMenus();
  state_ = State::Init;
  resume_state_ = State::Section;
  active_ = false;
  dirty_ = false;
  ResetInteraction();
  held_dir_ = 0;
  held_frames_ = 0;
  drag_row_ = -1;
  leave_slot_ = -1;
  Unmount();
}

bool ConfigMenu::RestartPending() const {
  return SettingsModel::Get().RestartPending();
}

void ConfigMenu::Dismiss() {
  DiscardSettings();
  bd::cvars::Get().Flush();

  // A forced close can reach here from any state, popup up and a list active.
  confirm_popup_.Kill();
  notice_popup_.Kill();
  for (auto *m : Menus())
    m->SetActive(false);
  if (task_)
    task_.SetVisibleAndPlay(false);

  state_ = State::Init;
  resume_state_ = State::Section;
  ResetInteraction();
  held_dir_ = 0;
  held_frames_ = 0;
  drag_row_ = -1;

  REXBD_DEBUG("config dismissed");
}

AnimeMenu &ConfigMenu::CurrentSettingsList() {
  int page = static_cast<int>(settings_page_);
  if (page < 0 || page >= kSettingsPageCount)
    page = 0;
  return settings_menus_[page];
}

bool ConfigMenu::DiscoverMenus() {
  if (MenusReady())
    return true;
  if (!task_ || !task_.IsReady())
    return false;

  section_menu_ = task_.FindMenu(GetLayout().sectionMenu.name);
  extras_menu_ = task_.FindMenu(GetLayout().extrasMenu.name);
  modlist_menu_ = task_.FindMenu(GetLayout().modList.name);
  dlclist_menu_ = task_.FindMenu(GetLayout().dlcList.name);
  langlist_menu_ = task_.FindMenu(GetLayout().langList.name);
  achvlist_menu_ = task_.FindMenu(GetLayout().achvList.name);
  for (int p = 0; p < kSettingsPageCount; ++p)
    settings_menus_[p] = task_.FindMenu(ConfigLayout::kSettingsListNames[p]);
  bind_menu_ = task_.FindMenu(GetLayout().bindList.name);

  if (!MenusReady()) {
    ResetMenus();
    return false;
  }

  bind_menu_.SetVerticalOnly(true);
  bind_menu_.SeedEntries(static_cast<size_t>(BindEntry::Count()));
  modlist_menu_.SeedEntries(vfs::VFS::Get().Mods().Count());
  dlclist_menu_.SeedEntries(ContentRowCount());
  langlist_menu_.SeedEntries(LanguageCount());
  achvlist_menu_.SeedEntries(Achievements::Get().Rows().size());
  for (int p = 0; p < kSettingsPageCount; ++p)
    settings_menus_[p].SeedEntries(
        SettingsModel::Get().SlotCount(static_cast<SettingsPage>(p)));

  REXBD_DEBUG("config discovered menus: section=0x{:08X} modlist=0x{:08X} "
           "dlclist=0x{:08X} ({}mods, {}dlc)",
           section_menu_.Address(), modlist_menu_.Address(),
           dlclist_menu_.Address(), vfs::VFS::Get().Mods().Count(), vfs::VFS::Get().DLC().Count());

  return true;
}

void ConfigMenu::Transition(State next) {
    if (state_ != State::Init) {
        if (next == State::Closing ||
            (state_ != State::Section && next == State::Section) ||
            (state_ == State::Keybinds && next == State::Settings) ||
            (OpensFromExtras(state_) && next == State::Extras) ||
            (state_ == State::KeybindCapture && next == State::Keybinds) ||
            (state_ == State::Reorder && next == State::ModList)) {
            SoundEffect::Play(SoundEffect::kCancel);
        }
        else if (state_ == State::Section && next != State::Section && next != State::Closing) {
            SoundEffect::Play(SoundEffect::kOpen);
        }
        else if (next == State::Keybinds ||
            next == State::KeybindCapture || next == State::Reorder ||
            next == State::ConfirmDelete || next == State::ConfirmReboot ||
            next == State::ConfirmResetBinds || next == State::ConfirmLeave ||
            next == State::ConfirmDisplay || next == State::LangAdd ||
            next == State::LangPick ||
            (state_ == State::Extras && OpensFromExtras(next))) {
            SoundEffect::Play(SoundEffect::kOpen);
        }
    }
  
  if (const auto exit = kStates[static_cast<size_t>(state_)].exit)
    (this->*exit)();

  state_ = next;
  cursor_.Reset();
  held_dir_ = 0;
  held_frames_ = 0;
  drag_row_ = -1;

  auto &layout = GetLayout();
  layout.title.set(i18n::Text(surface_ == Surface::InGame ? "menu.title_ingame"
                                                          : "menu.title"));
  layout.restartNote.set(i18n::Text(surface_ == Surface::InGame
                                        ? "menu.restart_note_ingame"
                                        : "menu.restart_note"));
  layout.restartVis.set(-1.0);
  layout.descVis.set(-1.0);
  layout.rowDesc.set("");
  layout.kbHint.set("");
  layout.kbNotice.set("");
  layout.kbChromeVis.set(-1.0);
  layout.pendingVis.set(-1.0);
  layout.promptNoteVis.set(-1.0);
  layout.extrasVis.set(-1.0);

  ApplyVisibility();

  if (const auto enter = kStates[static_cast<size_t>(state_)].enter)
    (this->*enter)();
  UpdateBreadcrumb();
  UpdateCaptions();

  layout.SyncVars(task_.AnimeData());
  UpdateFooter();
}

void ConfigMenu::ExitSection() { section_menu_.SetActive(false); }

void ConfigMenu::ExitExtras() { extras_menu_.SetActive(false); }

void ConfigMenu::ExitModList() {
  modlist_menu_.SetActive(false);
  HideDetailPanel();
}

void ConfigMenu::ExitDLCList() {
  dlclist_menu_.SetActive(false);
  HideDLCDetail();
}

void ConfigMenu::ExitLangList() { langlist_menu_.SetActive(false); }

void ConfigMenu::ExitConfirm() { confirm_popup_.Kill(); }

void ConfigMenu::ExitNotice() { notice_popup_.Kill(); }

void ConfigMenu::ExitAchvList() { achvlist_menu_.SetActive(false); }

void ConfigMenu::ExitSettings() { CurrentSettingsList().SetActive(false); }

void ConfigMenu::ExitKeybinds() { bind_menu_.SetActive(false); }

void ConfigMenu::EnterSection() {
  OpenList(section_menu_);
  HideDetailPanel();
  HideDLCDetail();
  SyncPreview(section_menu_.CursorIndex());
  PopulateNames();
  REXBD_DEBUG("config state -> SECTION");
}

void ConfigMenu::EnterExtras() {
  section_menu_.SetCursorIndex(static_cast<int>(SettingsPage::Extras));
  OpenList(extras_menu_);
  SyncExtrasPreview(extras_menu_.CursorIndex());
  PopulateNames();
  REXBD_DEBUG("config state -> EXTRAS");
}

// The list stands beside the side list as an entered one does, with the
// detail panel of the row it was left on.
void ConfigMenu::SyncExtrasPreview(int cursor) {
  ApplyVisibility();
  ShowListDetail(ExtrasState(cursor));
  SetDetailsHeader("");
  UpdateBreadcrumb();
  UpdateCaptions();
}

void ConfigMenu::RefreshListVisuals(State list) {
  switch (list) {
  case State::ModList:
    RefreshModVisuals();
    break;
  case State::DLCList:
    RefreshDLCVisuals();
    break;
  case State::AchvList:
    RefreshAchvVisuals();
    break;
  case State::LangList:
    RefreshLangVisuals();
    break;
  default:
    break;
  }
}

void ConfigMenu::EnterModList() {
  HoldExtras(State::ModList);
  HideDLCDetail();
  if (vfs::VFS::Get().Mods().Count() == 0) {
    modlist_menu_.SetActive(false);
    HideDetailPanel();
    SetDetailsHeader("");
  } else {
    OpenList(modlist_menu_);
    RefreshModVisuals();
    SetDetailsHeader("");
  }
  PopulateNames();
  REXBD_DEBUG("config state -> MODLIST");
}

void ConfigMenu::EnterDLCList() {
  HoldExtras(State::DLCList);
  HideDetailPanel();
  // Re-scanned on the way in, whichever way in it was.
  vfs::VFS::Get().DLC().Reload();
  if (ContentRowCount() == 0) {
    dlclist_menu_.SetActive(false);
    HideDLCDetail();
    SetDetailsHeader("");
  } else {
    OpenList(dlclist_menu_);
    // A list with no DLC opens on the section title, so it starts on the
    // first pack.
    if (dlclist_menu_.CursorIndex() == ContentBreakSlot())
      dlclist_menu_.SetCursorIndex(ContentBreakSlot() + 1);
    last_content_slot_ = dlclist_menu_.CursorIndex();
    RefreshDLCVisuals();
    SetDetailsHeader("");
  }
  PopulateNames();
  REXBD_DEBUG("config state -> DLCLIST");
}

void ConfigMenu::EnterLangList() {
  HoldExtras(State::LangList);
  HideDetailPanel();
  HideDLCDetail();
  if (LanguageCount() == 0) {
    langlist_menu_.SetActive(false);
    SetDetailsHeader("");
  } else {
    OpenList(langlist_menu_);
    SetDetailsHeader("");
  }
  PopulateNames();
  UpdateLanguageDetail(langlist_menu_.CursorIndex());
  REXBD_DEBUG("config state -> LANGLIST ({} installed)", LanguageCount());
}

void ConfigMenu::EnterLangAdd() {
  const bool first = lang_prompt_.empty();
  const std::string q1 =
      first ? i18n::Text("menu.language.add_ask")
            : i18n::Fmt("menu.language.missing_discs", lang_prompt_);
  const std::string q2 = first ? i18n::Text("menu.language.add_discs")
                               : i18n::Text("menu.language.missing_ask");
  confirm_popup_.Create(task_, q1.c_str(), q2.c_str(), "", nullptr, nullptr, 0);
  ActivateOnly(nullptr);
  REXBD_DEBUG("config state -> LANGADD (missing \"{}\")", lang_prompt_);
}

void ConfigMenu::EnterLangPick() {
  auto &job = installer::LanguageJob::Get();
  const int offers = static_cast<int>(job.OfferCount());
  const bool movies = lang_pick_ >= offers;
  const std::string q1 =
      movies ? i18n::Text("menu.language.movies_ask")
             : i18n::Fmt("menu.language.add_one", job.OfferName(lang_pick_));
  const std::string q2 =
      movies ? job.OfferMovies() : job.OfferKinds(lang_pick_);
  confirm_popup_.Create(task_, q1.c_str(), q2.c_str(), "", nullptr, nullptr, 0);
  ActivateOnly(nullptr);
  REXBD_DEBUG("config state -> LANGPICK ({} of {})", lang_pick_, offers);
}

void ConfigMenu::EnterLangJob() {
  SetDetailsHeader("");
  ActivateOnly(nullptr);
  REXBD_DEBUG("config state -> LANGJOB");
}

void ConfigMenu::EnterLangNotice() {
  SetLanguageProgress(std::string());
  ShowLanguageNotice(lang_notice_);
  ActivateOnly(nullptr);
  REXBD_DEBUG("config state -> LANGNOTICE (\"{}\")", lang_notice_);
}

void ConfigMenu::EnterAchvList() {
  HoldExtras(State::AchvList);
  Achievements::Get().Reload();
  OpenList(achvlist_menu_);
  HideDetailPanel();
  UpdateAchvDetail(achvlist_menu_.CursorIndex());
  RefreshAchvVisuals();
  const AchievementSummary s = Achievements::Get().Summary();
  SetDetailsHeader(Achievements::Get().SummaryLine());
  PopulateNames();
  REXBD_DEBUG("config state -> ACHVLIST ({}/{})", s.unlocked, s.total);
}

void ConfigMenu::EnterSettings() {
  SettingsModel &model = SettingsModel::Get();
  OpenList(CurrentSettingsList());
  // Slot zero is the first section's title, so a page opens on the row under
  // it rather than on a line it cannot act on. A page re-entered keeps where
  // it was left, so the cursor moves only when it sits on a title.
  const int first = model.RowToSlot(settings_page_, 0);
  if (CurrentSettingsList() &&
      model.SlotToRow(settings_page_, CurrentSettingsList().CursorIndex()) <
          0 &&
      first >= 0)
    CurrentSettingsList().SetCursorIndex(first);
  last_settings_slot_ = CurrentSettingsList().CursorIndex();
  HideDetailPanel();
  HideDLCDetail();
  RefreshSettingsVisuals();
  UpdateDescPanel();
  SetDetailsHeader("");
  REXBD_DEBUG("config state -> SETTINGS ({})",
              model.PageLabel(settings_page_));
}

void ConfigMenu::EnterKeybinds() {
  OpenList(bind_menu_);
  if (bind_menu_ && !BindAt(bind_menu_.CursorIndex()).Bindable())
    bind_menu_.SetCursorIndex(FirstBindSlot());
  last_bind_slot_ = bind_menu_.CursorIndex();
  HideDetailPanel();
  HideDLCDetail();
  RefreshKeybindVisuals();
  SetDetailsHeader("");
  SetKeybindChrome(nullptr);
  REXBD_DEBUG("config state -> KEYBINDS");
}

void ConfigMenu::EnterKeybindCapture() {
  RefreshKeybindVisuals();
  SetKeybindChrome(capture_chip_ >= kBindPadChip ? "menu.hint.capture_pad"
                                                 : "menu.hint.capture");
  REXBD_DEBUG("config state -> KEYBIND_CAPTURE ({} chip {})",
              BindAt(capture_slot_).Label(), capture_chip_);
}

void ConfigMenu::EnterReorder() {
  reorder_origin_ = modlist_menu_.CursorIndex();
  HideDetailPanel();
  SetDetailsHeader("");
  REXBD_DEBUG("config state -> REORDER, origin={}", reorder_origin_);
}

void ConfigMenu::EnterConfirmDelete() {
  std::string name;
  switch (delete_kind_) {
  case DeleteKind::DLC: {
    auto &dlc = vfs::VFS::Get().DLC();
    if (delete_index_ >= 0 && delete_index_ < static_cast<int>(dlc.Count()))
      name = dlc.At(static_cast<size_t>(delete_index_)).display_name;
    break;
  }
  case DeleteKind::Language:
    name = LanguageName(delete_index_);
    break;
  case DeleteKind::Mod:
    name = vfs::VFS::Get().Mods().At(static_cast<size_t>(delete_index_)).name;
    break;
  }
  confirm_popup_.Create(task_, i18n::Fmt("menu.confirm.delete", name).c_str(),
                        i18n::Text("menu.confirm.undone").c_str());
  ActivateOnly(nullptr);
  REXBD_DEBUG("config state -> CONFIRM_DELETE ({}[{}] \"{}\")",
              DeleteKindName(delete_kind_), delete_index_, name);
}

void ConfigMenu::EnterConfirmReboot() {
  confirm_popup_.Create(task_, i18n::Text("menu.confirm.restart").c_str());
  ActivateOnly(nullptr);
  REXBD_DEBUG("config state -> CONFIRM_REBOOT");
}

void ConfigMenu::EnterConfirmResetBinds() {
  // The list stays up behind the popup, so its section panels and titles,
  // which every transition clears, have to be put back with it.
  SetKeybindChrome(nullptr);
  confirm_popup_.Create(task_, i18n::Text("menu.confirm.reset_binds").c_str(),
                        i18n::Text("menu.confirm.undone").c_str());
  ActivateOnly(nullptr);
  REXBD_DEBUG("config state -> CONFIRM_RESET_BINDS");
}

void ConfigMenu::EnterConfirmLeave() {
  confirm_popup_.Create(task_, i18n::Text("menu.confirm.leave").c_str(), "",
                        "", i18n::Text("menu.confirm.leave_save").c_str(),
                        i18n::Text("menu.confirm.leave_discard").c_str(), 0);
  ActivateOnly(nullptr);
  REXBD_DEBUG("config state -> CONFIRM_LEAVE ({} pending)",
              SettingsModel::Get().PendingCount(settings_page_));
}

void ConfigMenu::EnterConfirmDisplay() {
  display_deadline_ = std::chrono::steady_clock::now() + kDisplayKeepTime;
  confirm_popup_.Create(task_, i18n::Text("menu.confirm.keep_display").c_str(),
                        "", "", i18n::Text("menu.confirm.keep").c_str(),
                        i18n::Text("menu.confirm.revert").c_str(), 1);
  ActivateOnly(nullptr);
  RefreshConfirmDisplay();
  REXBD_DEBUG("config state -> CONFIRM_DISPLAY");
}

void ConfigMenu::EnterClosing() { REXBD_DEBUG("config state -> CLOSING"); }

// Re-applied every frame: engine async init can reset the active flags.
void ConfigMenu::EnforceActiveFlags() {
  if (const auto active = kStates[static_cast<size_t>(state_)].active)
    ActivateOnly((this->*active)());
}

bool ConfigMenu::Prime() {
  if (state_ == State::Init) {
    if (DiscoverMenus()) {
      State resume = resume_state_;
      resume_state_ = State::Section;
      Transition(resume);
    }
  }

  // Shown only once every menu is found, and re-shown if the camp scene's
  // async init clears the flag: each menu widget is a child task with a
  // visible flag of its own, so a cleared parent leaves them drawing alone.
  const bool ready = task_ && MenusReady();
  if (task_ && task_.IsVisible() != ready) {
    task_.SetVisibleAndPlay(ready);
    // The engine's own show puts every menu on the task back up, keybind rows
    // included, so the state's set goes back on top of it.
    if (ready)
      ApplyVisibility();
  }
  return ready;
}

// Called from the TitleTask_Update hook.
void ConfigMenu::Update(PPCContext &ctx) {
  Prime();

  // The footer caps live in the layout's own vars (see kFooterGlyphs), so a
  // rebind made on the keybind page reaches this very screen's footer.
  if (task_ && MenusReady()) {
    if (Glyphs::Get().Changed(glyph_gen_)) {
      const Glyphs &glyphs = Glyphs::Get();
      for (size_t i = 0; i < kFooterCaps; ++i) {
        const FooterCap &cap = ConfigLayout::kFooterGlyphs[i];
        glyphs.PushChordCap(task_, cap.posVar, cap.uv, footer_binds_[i]);
      }
    }
  }

  // Must run before the host update drives the AnimeMenu updates.
  if (MenusReady())
    EnforceActiveFlags();

  // The parent update takes the task in r3, which is still what this hook was
  // handed.
  rex::ppc::HostToGuestCall<void>(parent_update_, ctx.r3.u32);

  if (state_ == State::Init || state_ == State::Closing)
    return;

  // Engine resets template names on rebuild, so re-apply every frame.
  PopulateNames();

  // Row visuals go in every frame (engine async init clears them), while the
  // detail panels and the row description follow the cursor and so are only
  // rebuilt when it moves.
  if (const auto refresh = kStates[static_cast<size_t>(state_)].refresh)
    (this->*refresh)();

  GetLayout().SyncVars(task_.AnimeData());

  if (state_ == State::Keybinds || state_ == State::KeybindCapture) {
    rex::EnumSet<rex::PadInput> buttons;
    for (u16 id = 0; id < static_cast<u16>(rex::PadInput::kCount); ++id) {
      if (InputSources::Get().Active(
              Source{.type = SourceKind::kPadButton, .code = id}))
        buttons |= {static_cast<rex::PadInput>(id)};
    }
    bd::platform::KeyCapture::Get().SetPadButtons(buttons);
  }

  // Ahead of the handlers, so a click on the list beside the focused one moves
  // focus and is not read as a confirm.
  PointerHop();

  if (const auto handle = kStates[static_cast<size_t>(state_)].handle)
    (this->*handle)();

  MenuMouse::Get().MarkInputOwned(kStates[static_cast<size_t>(state_)].owner);
}

void ConfigMenu::RefreshSection() {
  // The sidebar's own cursor drives the preview, so the pad and the pointer
  // both reach it through the one path.
  cursor_.Poll(section_menu_, [&](int c) { SyncPreview(c); });
  if (ContentState() == State::Settings)
    RefreshSettingsVisuals();
}

void ConfigMenu::RefreshExtras() {
  cursor_.Poll(extras_menu_, [&](int c) { SyncExtrasPreview(c); });
  RefreshListVisuals(ContentState());
}

void ConfigMenu::RefreshModList() {
  RefreshModVisuals();
  cursor_.Poll(modlist_menu_, vfs::VFS::Get().Mods().Count(),
               [&](int c) { UpdateDetailPanel(c); });
}

void ConfigMenu::RefreshReorder() { RefreshModVisuals(); }

void ConfigMenu::RefreshDLCList() {
  RefreshDLCVisuals();
  cursor_.Poll(dlclist_menu_, ContentRowCount(), [&](int c) {
    UpdateContentDetail(c);
    UpdateFooter();
  });
}

void ConfigMenu::RefreshLangList() {
  RefreshLangVisuals();
  cursor_.Poll(langlist_menu_, LanguageCount(), [&](int c) {
    UpdateLanguageDetail(c);
    UpdateFooter();
  });
}

void ConfigMenu::RefreshLangJob() {
  RefreshLangVisuals();
  ShowLanguageNotice(installer::LanguageJob::Get().Status());
  const int percent = installer::LanguageJob::Get().Percent();
  SetLanguageProgress(percent >= 0
                          ? i18n::Fmt("menu.language.progress", percent)
                          : std::string());
}

void ConfigMenu::RefreshLangNotice() {
  RefreshLangVisuals();
  ShowLanguageNotice(lang_notice_);
}

void ConfigMenu::RefreshAchvList() {
  RefreshAchvVisuals();
  cursor_.Poll(achvlist_menu_, [&](int c) { UpdateAchvDetail(c); });
}

void ConfigMenu::RefreshSettings() {
  RefreshSettingsVisuals();
  cursor_.Poll(CurrentSettingsList(), [&](int slot) {
    UpdateSettingsRowDesc(slot);
    UpdateFooter();
  });
  UpdateDescPanel();
}

void ConfigMenu::RefreshKeybinds() { RefreshKeybindVisuals(); }

void ConfigMenu::RefreshConfirmDisplay() {
  RefreshSettingsVisuals();
  const auto left = std::chrono::ceil<std::chrono::seconds>(
      display_deadline_ - std::chrono::steady_clock::now());
  const auto seconds = std::max<i64>(left.count(), 0);
  auto &layout = GetLayout();
  layout.promptNote.set(seconds == 1
                            ? i18n::Text("menu.display_revert_one")
                            : i18n::Fmt("menu.display_revert", seconds));
  layout.promptNoteVis.set(1.0);
}

} // namespace bd::engine
