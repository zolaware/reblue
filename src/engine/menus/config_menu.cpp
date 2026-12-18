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
#include "core/mem.h"
#include "engine/achievements/achievements.h"
#include "engine/d2anime/anime_mouse.h"
#include "engine/d2anime/d2anime.h"
#include "engine/input/binding_registry.h"
#include "engine/input/input_sources.h"
#include "engine/menus/config_layout.h"
#include "engine/menus/config_menu_data.h"
#include "engine/menus/settings_model.h"
#include "engine/menus/title_task.h"
#include "engine/sound/sfx.h"
#include "engine/task.h"
#include "engine/text/game_text.h"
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
        {State::ConfirmResetCheats, InputOwner::Config, nullptr, false, true,
         &ConfigMenu::NoMenu,
         &ConfigMenu::ExitConfirm, &ConfigMenu::EnterConfirmResetCheats, nullptr,
         &ConfigMenu::HandleConfirmResetCheats},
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

void ConfigMenu::ResetInteraction() {
  reboot_accepted_ = false;
  Cursor().Reset();
  reorder_origin_ = -1;
  capture_slot_ = -1;
  conflict_shown_ = false;
}

void ConfigMenu::ResetMenus() {
  Menu(kBindMenu).SetVerticalOnly(false);
  for (MenuEntries &entries : entries_)
    entries.Reset();
  filled_ = false;
}

void ConfigMenu::ShowOnly(std::initializer_list<MenuId> visible) {
  for (size_t id = 0; id < kMenuCount; ++id)
    Menu(MenuId(id)).SetVisibleAndPlay(
        std::find(visible.begin(), visible.end(), id) != visible.end());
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

ConfigMenu::State ConfigMenu::ContentState() const {
  switch (Current()) {
  case State::Section:
    return SectionState(Menu(kSectionMenu).CursorIndex());
  case State::Extras:
    return ExtrasState(Menu(kExtrasMenu).CursorIndex());
  default:
    return Current();
  }
}

ConfigMenu::MenuId ConfigMenu::ContentMenu() {
  switch (ContentState()) {
  case State::Settings:
    return SettingsMenu();
  case State::ModList:
  case State::Reorder:
    return kModMenu;
  case State::DLCList:
    return kDLCMenu;
  case State::LangList:
  case State::LangAdd:
  case State::LangPick:
  case State::LangJob:
  case State::LangNotice:
    return kLangMenu;
  case State::AchvList:
    return kAchvMenu;
  default:
    return kNoMenu;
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
  const StateRow &row = kStates[CurrentState()];
  if (row.keepShown)
    return;

  const MenuId list = (this->*row.shown)();
  const MenuId side = UnderExtras(Current()) ? kExtrasMenu : kSectionMenu;
  if (row.sidebar)
    ShowOnly({side, list});
  else
    ShowOnly({list});
}

ConfigMenu::MenuId ConfigMenu::SectionMenu() { return kSectionMenu; }
ConfigMenu::MenuId ConfigMenu::ExtrasMenu() { return kExtrasMenu; }
ConfigMenu::MenuId ConfigMenu::ModsMenu() { return kModMenu; }
ConfigMenu::MenuId ConfigMenu::DLCMenu() { return kDLCMenu; }
ConfigMenu::MenuId ConfigMenu::LanguagesMenu() { return kLangMenu; }
ConfigMenu::MenuId ConfigMenu::AchvMenu() { return kAchvMenu; }
ConfigMenu::MenuId ConfigMenu::BindsMenu() { return kBindMenu; }
ConfigMenu::MenuId ConfigMenu::NoMenu() { return kNoMenu; }

ConfigMenu::MenuId ConfigMenu::SettingsMenu() {
  int page = static_cast<int>(settings_page_);
  if (page < 0 || page >= kSettingsPageCount)
    page = 0;
  return MenuId(kSettingsMenu + page);
}

ConfigMenu::MenuId ConfigMenu::ModsIfAny() {
  return vfs::VFS::Get().Mods().Count() > 0 ? kModMenu : kNoMenu;
}

ConfigMenu::MenuId ConfigMenu::DLCIfAny() {
  return ContentRowCount() > 0 ? kDLCMenu : kNoMenu;
}

ConfigMenu::MenuId ConfigMenu::LanguagesIfAny() {
  return LanguageCount() > 0 ? kLangMenu : kNoMenu;
}

void ConfigMenu::ActivateOnly(MenuId target) {
  for (size_t id = 0; id < kMenuCount; ++id)
    Menu(MenuId(id)).SetActive(id == target);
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
  if (kStates[CurrentState()].keepShown)
    return;
  SettingsModel &model = SettingsModel::Get();
  const State content = ContentState();
  std::string parent, screen;
  if (const char *screenKey = ScreenKey(content)) {
    parent = model.PageLabel(
        content == State::Keybinds || content == State::KeybindCapture
            ? SettingsPage::Controls
            : SettingsPage::Extras);
    screen = I18N::Get().Text(screenKey);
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
  layout.kbNotice.set(conflict_shown_ ? I18N::Get().Fmt("menu.hint.conflict",
                                                        conflict_label_.c_str())
                                      : std::string());
  layout.kbHint.set(hintKey ? I18N::Get().Text(hintKey) : std::string());
  layout.kbChromeVis.set(1.0);
}

void ConfigMenu::SetFooter(const FooterLabels &f) {
  auto &layout = GetLayout();
  const auto prompt = [](vString &label, vFloat &vis, const char *key) {
    label.set(key ? I18N::Get().Text(key) : std::string());
    vis.set(key ? 1.0 : -1.0);
  };
  prompt(layout.ftrA, layout.ftrAVis, f.a);
  prompt(layout.ftrX, layout.ftrXVis, f.x);
  prompt(layout.ftrY, layout.ftrYVis, f.y);
  prompt(layout.ftrBack, layout.ftrBackVis, f.back);
  layout.ftrBVis.set(f.prompts ? 1.0 : -1.0);
  HostFtrTask &footer = layout.footer;
  footer.SetAction(ConfigLayout::kFooterA, f.aBind);
  footer.SetAction(ConfigLayout::kFooterX, f.xBind);
  footer.SetAction(ConfigLayout::kFooterB, Action::Cancel);
  footer.SetAction(ConfigLayout::kFooterY, f.yBind);
  footer.SetAction(ConfigLayout::kFooterBack, f.backBind);
  if (f.b)
    layout.ftrB.set(I18N::Get().Text(f.b));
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
  GameText::Get().SyncLocale();

  SetState(State::Init);
  surface_ = surface;
  parent_update_ = parentUpdate;
  active_ = false;
  dirty_ = false;
  ResetInteraction();
  capture_chip_ = -1;
  last_bind_slot_ = 0;
  settings_page_ = SettingsPage::Game;
  GetLayout().footer.Reset();
  ResetMenus();

  Mount();
  // The table names one list per settings page, in MenuId order.
  static_assert(kMenuCount == kSettingsMenu + 7);
  const ConfigLayout &layout = GetLayout();
  if (!Load(parent, {ConfigLayoutPath().c_str()},
            {{0, layout.sectionMenu.name},
             {0, layout.extrasMenu.name},
             {0, layout.modList.name},
             {0, layout.dlcList.name},
             {0, layout.langList.name},
             {0, layout.achvList.name},
             {0, layout.bindList.name},
             {0, ConfigLayout::kSettingsListNames[0]},
             {0, ConfigLayout::kSettingsListNames[1]},
             {0, ConfigLayout::kSettingsListNames[2]},
             {0, ConfigLayout::kSettingsListNames[3]},
             {0, ConfigLayout::kSettingsListNames[4]},
             {0, ConfigLayout::kSettingsListNames[5]},
             {0, ConfigLayout::kSettingsListNames[6]}})) {
    REXBD_ERROR("config LoadAsync failed");
    Unmount();
    active_ = false;
    return;
  }

  // A previous life's popup died with its parent's task tree, the handle must
  // not carry into this one.
  ConfirmPopup().Reset();
  NoticePopup().Reset();

  // TaskBase__ctor sets the structural parent. The notification link is what
  // TitleTask__OnChildComplete fires on, so only the title surface wires it:
  // in-game the parent is the camp task, whose notify slot is not ours to
  // take.
  if (surface == Surface::Title) {
    D2AnimeTask screen = Screen();
    TitleTask(parent.Address()).SetChild(screen);
    screen.SetNotifyParent(parent);
  }

  active_ = true;

  // Section titles are entries of the settings lists, so the pointer has to be
  // told not to park on one. Cleared in Destroy, since the filter outlives the
  // menu otherwise.
  MenuMouse::Get().SetRowFilter([this](u32 listVA, int index) {
    if (Menu(kBindMenu).Address() == listVA)
      return BindAt(index).Bindable();
    if (Menu(kDLCMenu).Address() == listVA)
      return index != ContentBreakSlot();
    for (int p = 0; p < kSettingsPageCount; ++p) {
      if (Menu(MenuId(kSettingsMenu + p)).Address() != listVA)
        continue;
      return SettingsModel::Get().SlotToRow(static_cast<SettingsPage>(p),
                                            index) >= 0;
    }
    return true;
  });
  REXBD_DEBUG("config child task at 0x{:08X}", Screen().Address());
}

void ConfigMenu::DiscardSettings() {
  SettingsModel &model = SettingsModel::Get();
  if (Current() == State::ConfirmDisplay) {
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
  LanguageJob::Get().Cancel();
  DiscardSettings();

  if (dirty_) {
    SaveAndReload();
    dirty_ = false;
  }

  // Leaving without an accepted restart puts the restart rows back to their
  // startup values.
  if (!reboot_accepted_ && RestartPending())
    SettingsModel::Get().WithdrawRestart();

  bd::cvars::Get().Flush();

  // A live popup is a child of the screen and dies with it. Reset the handle
  // without Kill() to prevent a DEAD flag write into freed engine memory.
  ConfirmPopup().Reset();
  NoticePopup().Reset();
  ResetMenus();
  Close();

  SetState(State::Init);
  active_ = false;
  ResetInteraction();

  Unmount();

  REXBD_DEBUG("config destroyed");
  if (restart)
    rex::app::RequestTitleRestart();
}

void ConfigMenu::Reset() {
  ResetMenus();
  HostMainTask::Reset();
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
  ActivateOnly(kNoMenu);
  Hide();

  SetState(State::Init);
  ResetInteraction();
  held_dir_ = 0;
  held_frames_ = 0;
  drag_row_ = -1;

  REXBD_DEBUG("config dismissed");
}

AnimeMenu ConfigMenu::CurrentSettingsList() { return Menu(SettingsMenu()); }

bool ConfigMenu::DiscoverMenus() {
  if (!IsReady() && Init() != InitStatus::Ready)
    return false;
  if (filled_)
    return true;
  for (size_t id = 0; id < kMenuCount; ++id)
    if (!Menu(MenuId(id)).RowsInitialized())
      return false;

  Menu(kBindMenu).SetVerticalOnly(true);
  for (int p = 0; p < kSettingsPageCount; ++p)
    FillSettingsPage(static_cast<SettingsPage>(p));
  FillSideLists();
  // The in-game surface has no Extras page.
  if (surface_ == Surface::Title) {
    RefreshModVisuals();
    RefreshDLCVisuals();
    RefreshLangVisuals();
    RefreshAchvVisuals();
  }
  RefreshKeybindVisuals();
  filled_ = true;

  REXBD_DEBUG("config discovered menus: section=0x{:08X} modlist=0x{:08X} "
              "dlclist=0x{:08X} ({}mods, {}dlc)",
              Menu(kSectionMenu).Address(), Menu(kModMenu).Address(),
              Menu(kDLCMenu).Address(), vfs::VFS::Get().Mods().Count(),
              vfs::VFS::Get().DLC().Count());

  return true;
}

void ConfigMenu::Transition(State next) {
    if (Current() != State::Init) {
        if (next == State::Closing ||
            (Current() != State::Section && next == State::Section) ||
            (Current() == State::Keybinds && next == State::Settings) ||
            (OpensFromExtras(Current()) && next == State::Extras) ||
            (Current() == State::KeybindCapture && next == State::Keybinds) ||
            (Current() == State::Reorder && next == State::ModList)) {
            SoundEffect::Play(SoundEffect::kCancel);
        }
        else if (Current() == State::Section && next != State::Section &&
                 next != State::Closing) {
            SoundEffect::Play(SoundEffect::kOpen);
        }
        else if (next == State::Keybinds ||
            next == State::KeybindCapture || next == State::Reorder ||
            next == State::ConfirmDelete || next == State::ConfirmReboot ||
            next == State::ConfirmResetBinds ||
            next == State::ConfirmResetCheats ||
            next == State::ConfirmLeave ||
            next == State::ConfirmDisplay || next == State::LangAdd ||
            next == State::LangPick ||
            (Current() == State::Extras && OpensFromExtras(next))) {
            SoundEffect::Play(SoundEffect::kOpen);
        }
    }
  
  if (const auto exit = kStates[CurrentState()].exit)
    (this->*exit)();

  SetState(next);
  Cursor().Reset();
  held_dir_ = 0;
  held_frames_ = 0;
  drag_row_ = -1;

  auto &layout = GetLayout();
  layout.title.set(I18N::Get().Text(
      surface_ == Surface::InGame ? "menu.title_ingame" : "menu.title"));
  layout.restartNote.set(I18N::Get().Text(surface_ == Surface::InGame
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

  if (const auto enter = kStates[CurrentState()].enter)
    (this->*enter)();
  UpdateBreadcrumb();
  UpdateCaptions();

  layout.SyncVars(Screen().AnimeData());
  UpdateFooter();
}

void ConfigMenu::ExitSection() { Menu(kSectionMenu).SetActive(false); }

void ConfigMenu::ExitExtras() { Menu(kExtrasMenu).SetActive(false); }

void ConfigMenu::ExitModList() {
  Menu(kModMenu).SetActive(false);
  HideDetailPanel();
}

void ConfigMenu::ExitDLCList() {
  Menu(kDLCMenu).SetActive(false);
  HideDLCDetail();
}

void ConfigMenu::ExitLangList() { Menu(kLangMenu).SetActive(false); }

void ConfigMenu::ExitConfirm() { ConfirmPopup().Kill(); }

void ConfigMenu::ExitNotice() { NoticePopup().Kill(); }

void ConfigMenu::ExitAchvList() { Menu(kAchvMenu).SetActive(false); }

void ConfigMenu::ExitSettings() { CurrentSettingsList().SetActive(false); }

void ConfigMenu::ExitKeybinds() { Menu(kBindMenu).SetActive(false); }

void ConfigMenu::EnterSection() {
  OpenList(Menu(kSectionMenu));
  HideDetailPanel();
  HideDLCDetail();
  SyncPreview(Menu(kSectionMenu).CursorIndex());
  REXBD_DEBUG("config state -> SECTION");
}

void ConfigMenu::EnterExtras() {
  Menu(kSectionMenu).SetCursorIndex(static_cast<int>(SettingsPage::Extras));
  OpenList(Menu(kExtrasMenu));
  SyncExtrasPreview(Menu(kExtrasMenu).CursorIndex());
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
  HideDLCDetail();
  if (vfs::VFS::Get().Mods().Count() == 0) {
    Menu(kModMenu).SetActive(false);
    HideDetailPanel();
  } else {
    OpenList(Menu(kModMenu));
  }
  SetDetailsHeader("");
  RefreshModVisuals();
  REXBD_DEBUG("config state -> MODLIST");
}

void ConfigMenu::EnterDLCList() {
  HideDetailPanel();
  // Re-scanned on the way in, whichever way in it was.
  vfs::VFS::Get().DLC().Reload();
  RefreshDLCVisuals();
  if (ContentRowCount() == 0) {
    Menu(kDLCMenu).SetActive(false);
    HideDLCDetail();
    SetDetailsHeader("");
  } else {
    AnimeMenu list = Menu(kDLCMenu);
    OpenList(list);
    // A list with no DLC opens on the section title, so it starts on the
    // first pack.
    if (list.CursorIndex() == ContentBreakSlot())
      list.SetCursorIndex(ContentBreakSlot() + 1);
    last_content_slot_ = list.CursorIndex();
    SetDetailsHeader("");
  }
  REXBD_DEBUG("config state -> DLCLIST");
}

void ConfigMenu::EnterLangList() {
  HideDetailPanel();
  HideDLCDetail();
  if (LanguageCount() == 0) {
    Menu(kLangMenu).SetActive(false);
    SetDetailsHeader("");
  } else {
    OpenList(Menu(kLangMenu));
    SetDetailsHeader("");
  }
  RefreshLangVisuals();
  UpdateLanguageDetail(Menu(kLangMenu).CursorIndex());
  REXBD_DEBUG("config state -> LANGLIST ({} installed)", LanguageCount());
}

void ConfigMenu::EnterLangAdd() {
  const bool first = lang_prompt_.empty();
  const std::string q1 =
      first ? I18N::Get().Text("menu.language.add_ask")
            : I18N::Get().Fmt("menu.language.missing_discs", lang_prompt_);
  const std::string q2 = first ? I18N::Get().Text("menu.language.add_discs")
                               : I18N::Get().Text("menu.language.missing_ask");
  ConfirmPopup().Create(Screen(), q1.c_str(), q2.c_str(), "", nullptr,
                        nullptr, 0);
  ActivateOnly(kNoMenu);
  REXBD_DEBUG("config state -> LANGADD (missing \"{}\")", lang_prompt_);
}

void ConfigMenu::EnterLangPick() {
  auto &job = LanguageJob::Get();
  const int offers = static_cast<int>(job.OfferCount());
  const bool movies = lang_pick_ >= offers;
  const std::string q1 = movies ? I18N::Get().Text("menu.language.movies_ask")
                                : I18N::Get().Fmt("menu.language.add_one",
                                                  job.OfferName(lang_pick_));
  const std::string q2 =
      movies ? job.OfferMovies() : job.OfferKinds(lang_pick_);
  ConfirmPopup().Create(Screen(), q1.c_str(), q2.c_str(), "", nullptr,
                        nullptr, 0);
  ActivateOnly(kNoMenu);
  REXBD_DEBUG("config state -> LANGPICK ({} of {})", lang_pick_, offers);
}

void ConfigMenu::EnterLangJob() {
  SetDetailsHeader("");
  ActivateOnly(kNoMenu);
  REXBD_DEBUG("config state -> LANGJOB");
}

void ConfigMenu::EnterLangNotice() {
  SetLanguageProgress(std::string());
  ShowLanguageNotice(lang_notice_);
  ActivateOnly(kNoMenu);
  REXBD_DEBUG("config state -> LANGNOTICE (\"{}\")", lang_notice_);
}

void ConfigMenu::EnterAchvList() {
  Achievements::Get().Reload();
  OpenList(Menu(kAchvMenu));
  HideDetailPanel();
  UpdateAchvDetail(Menu(kAchvMenu).CursorIndex());
  RefreshAchvVisuals();
  const AchievementSummary s = Achievements::Get().Summary();
  SetDetailsHeader(Achievements::Get().SummaryLine());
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
  AnimeMenu list = Menu(kBindMenu);
  OpenList(list);
  if (list && !BindAt(list.CursorIndex()).Bindable())
    list.SetCursorIndex(FirstBindSlot());
  last_bind_slot_ = list.CursorIndex();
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
  reorder_origin_ = Menu(kModMenu).CursorIndex();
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
  ConfirmPopup().Create(Screen(),
                        I18N::Get().Fmt("menu.confirm.delete", name).c_str(),
                        I18N::Get().Text("menu.confirm.undone").c_str());
  ActivateOnly(kNoMenu);
  REXBD_DEBUG("config state -> CONFIRM_DELETE ({}[{}] \"{}\")",
              DeleteKindName(delete_kind_), delete_index_, name);
}

void ConfigMenu::EnterConfirmReboot() {
  ConfirmPopup().Create(Screen(),
                        I18N::Get().Text("menu.confirm.restart").c_str());
  ActivateOnly(kNoMenu);
  REXBD_DEBUG("config state -> CONFIRM_REBOOT");
}

void ConfigMenu::EnterConfirmResetBinds() {
  // The list stays up behind the popup, so its section panels and titles,
  // which every transition clears, have to be put back with it.
  SetKeybindChrome(nullptr);
  ConfirmPopup().Create(Screen(),
                        I18N::Get().Text("menu.confirm.reset_binds").c_str(),
                        I18N::Get().Text("menu.confirm.undone").c_str());
  ActivateOnly(kNoMenu);
  REXBD_DEBUG("config state -> CONFIRM_RESET_BINDS");
}

void ConfigMenu::EnterConfirmResetCheats() {
  // No "cannot be undone" line: every cheat can simply be switched back on,
  // so the question stands alone.
  ConfirmPopup().Create(Screen(),
                        I18N::Get().Text("menu.confirm.reset_cheats").c_str());
  ActivateOnly(kNoMenu);
  REXBD_DEBUG("config state -> CONFIRM_RESET_CHEATS");
}

void ConfigMenu::EnterConfirmLeave() {
  ConfirmPopup().Create(
      Screen(), I18N::Get().Text("menu.confirm.leave").c_str(), "", "",
      I18N::Get().Text("menu.confirm.leave_save").c_str(),
      I18N::Get().Text("menu.confirm.leave_discard").c_str(), 0);
  ActivateOnly(kNoMenu);
  REXBD_DEBUG("config state -> CONFIRM_LEAVE ({} pending)",
              SettingsModel::Get().PendingCount(settings_page_));
}

void ConfigMenu::EnterConfirmDisplay() {
  display_deadline_ = std::chrono::steady_clock::now() + kDisplayKeepTime;
  ConfirmPopup().Create(Screen(),
                        I18N::Get().Text("menu.confirm.keep_display").c_str(),
                        "", "", I18N::Get().Text("menu.confirm.keep").c_str(),
                        I18N::Get().Text("menu.confirm.revert").c_str(), 1);
  ActivateOnly(kNoMenu);
  RefreshConfirmDisplay();
  REXBD_DEBUG("config state -> CONFIRM_DISPLAY");
}

void ConfigMenu::EnterClosing() { REXBD_DEBUG("config state -> CLOSING"); }

// Re-applied every frame: engine async init can reset the active flags.
void ConfigMenu::EnforceActiveFlags() {
  if (const auto active = kStates[CurrentState()].active)
    ActivateOnly((this->*active)());
}

bool ConfigMenu::Prime() {
  if (Current() == State::Init) {
    if (DiscoverMenus())
      Transition(State::Section);
  }

  // Shown only once every menu is found, and re-shown if the camp scene's
  // async init clears the flag: each menu widget is a child task with a
  // visible flag of its own, so a cleared parent leaves them drawing alone.
  D2AnimeTask screen = Screen();
  const bool ready = screen && IsReady() && filled_;
  if (screen && screen.IsVisible() != ready) {
    screen.SetVisibleAndPlay(ready);
    // The engine's own show puts every menu on the task back up, keybind rows
    // included, so the state's set goes back on top of it.
    if (ready)
      ApplyVisibility();
  }
  return ready;
}

// Called from the host's update hook.
void ConfigMenu::Update(PPCContext &ctx) {
  // The parent update takes the task this hook received in r3.
  HostMainTask::Update(
      [&] { rex::ppc::HostToGuestCall<void>(parent_update_, ctx.r3.u32); });
}

void ConfigMenu::PreUpdate() {
  Prime();

  // The footer caps live in the layout's own vars, so a rebind made on the
  // keybind page reaches this screen's own footer.
  D2AnimeTask screen = Screen();
  if (screen && IsReady())
    GetLayout().footer.Update(screen);

  // Must run before the host update drives the AnimeMenu updates.
  if (IsReady())
    EnforceActiveFlags();
}

void ConfigMenu::Step() {
  if (Current() == State::Init || Current() == State::Closing)
    return;

  // The rows are stated every frame and reach the engine where they changed,
  // while the detail panels and the row description follow the cursor and so
  // are only rebuilt when it moves.
  if (const auto refresh = kStates[CurrentState()].refresh)
    (this->*refresh)();

  GetLayout().SyncVars(Screen().AnimeData());

  if (Current() == State::Keybinds || Current() == State::KeybindCapture) {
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

  if (const auto handle = kStates[CurrentState()].handle)
    (this->*handle)();

  // A second rebuild after the handlers shows an entry changed this frame
  // without waiting for the next parent update.
  for (int id = 0; id < kMenuCount; ++id)
    Menu(MenuId(id)).RebuildVisibleItems();

  MenuMouse::Get().MarkInputOwned(kStates[CurrentState()].owner);
}

void ConfigMenu::RefreshSection() {
  // The sidebar's own cursor drives the preview, so the pad and the pointer
  // both reach it through the one path.
  Cursor().Poll(Menu(kSectionMenu), [&](int c) { SyncPreview(c); });
  if (ContentState() == State::Settings)
    RefreshSettingsVisuals();
}

void ConfigMenu::RefreshExtras() {
  Cursor().Poll(Menu(kExtrasMenu), [&](int c) { SyncExtrasPreview(c); });
  RefreshListVisuals(ContentState());
}

void ConfigMenu::RefreshModList() {
  RefreshModVisuals();
  Cursor().Poll(Menu(kModMenu), vfs::VFS::Get().Mods().Count(),
               [&](int c) { UpdateDetailPanel(c); });
}

void ConfigMenu::RefreshReorder() { RefreshModVisuals(); }

void ConfigMenu::RefreshDLCList() {
  RefreshDLCVisuals();
  Cursor().Poll(Menu(kDLCMenu), ContentRowCount(), [&](int c) {
    UpdateContentDetail(c);
    UpdateFooter();
  });
}

void ConfigMenu::RefreshLangList() {
  RefreshLangVisuals();
  Cursor().Poll(Menu(kLangMenu), LanguageCount(), [&](int c) {
    UpdateLanguageDetail(c);
    UpdateFooter();
  });
}

void ConfigMenu::RefreshLangJob() {
  RefreshLangVisuals();
  ShowLanguageNotice(LanguageJob::Get().Status());
  const int percent = LanguageJob::Get().Percent();
  SetLanguageProgress(percent >= 0
                          ? I18N::Get().Fmt("menu.language.progress", percent)
                          : std::string());
}

void ConfigMenu::RefreshLangNotice() {
  RefreshLangVisuals();
  ShowLanguageNotice(lang_notice_);
}

void ConfigMenu::RefreshAchvList() {
  RefreshAchvVisuals();
  Cursor().Poll(Menu(kAchvMenu), [&](int c) { UpdateAchvDetail(c); });
}

void ConfigMenu::RefreshSettings() {
  RefreshSettingsVisuals();
  Cursor().Poll(CurrentSettingsList(), [&](int slot) {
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
                            ? I18N::Get().Text("menu.display_revert_one")
                            : I18N::Get().Fmt("menu.display_revert", seconds));
  layout.promptNoteVis.set(1.0);
}

} // namespace bd::engine
