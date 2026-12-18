/**
 * @file    engine/menus/config_menu.h
 * @brief   Config menu - camp pattern state machine for the mod/DLC manager.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include "engine/menus/settings_model.h"
#include "engine/d2anime/d2anime.h"
#include "engine/input/actions.h"
#include "engine/input/binding_registry.h"
#include "engine/text/language.h"

#include <array>
#include <chrono>
#include <initializer_list>
#include <string>
#include <vector>

#include <rex/ppc/recompiled_code.h>
#include <rex/ppc/context.h>
#include <rex/types.h>

struct PPCContext;

namespace bd::engine {

// The host counterpart of Camp::Config::MainTask. One layout holds every list,
// and each screen the menu shows is a state.
class ConfigMenu final : public HostMainTask {
public:
  // Which host is showing the menu. The in-game surface drops the sections that
  // only make sense before a save is loaded, and every restart-bound row with
  // them.
  enum class Surface { Title, InGame };

  enum class State {
    Init,
    Section,
    Extras,
    ModList,
    DLCList,
    LangList,
    LangAdd,
    LangPick,
    LangJob,
    LangNotice,
    AchvList,
    Settings,
    Keybinds,
    KeybindCapture,
    Reorder,
    ConfirmDelete,
    ConfirmReboot,
    ConfirmResetBinds,
    ConfirmResetCheats,
    ConfirmLeave,
    ConfirmDisplay,
    Closing,
    Count,
  };

  // 'parentUpdate' is the host hook's original, which Update runs at the point
  // the engine drives its AnimeMenu updates. It differs per surface, so the
  // menu takes it rather than naming one host's symbol.
  void Create(Task parent, Surface surface, PPCFunc *parentUpdate);
  void Destroy();
  // Close for a host that keeps the task between opens: persists what Destroy
  // persists and rewinds the state machine, while the task and its discovered
  // menus stay loaded and hidden so the next open skips the load entirely.
  void Dismiss();
  void Update(PPCContext &ctx);
  // Discovers the menus and puts the screen up, without taking a frame's
  // input. True once it is drawing, which lets a host that has to hide
  // something else do it on the same frame this one appears.
  bool Prime();
  bool IsActive() const { return active_; }
  bool IsClosing() const { return Current() == State::Closing; }
  // True once the screen is up and drawing, which is when a fade held over
  // the load can start lifting.
  bool IsOnScreen() const {
    return active_ && Screen() && Screen().IsVisible();
  }

  u32 TaskAddr() const { return Screen().Address(); }

  // Releases every value a settings page holds and reverts a display change
  // that waits on its prompt. Touches no engine memory, so a host whose task
  // tree is gone can call it.
  void DiscardSettings();

  // After the title unloaded. Releases the task and popup handles without
  // killing them, unmounts the layout and returns to the startup state.
  void Reset();

private:
  State Current() const { return static_cast<State>(CurrentState()); }
  D2AnimeTask Screen() const { return Layout(0); }

  void PreUpdate() override;
  void Step() override;

  void Mount();
  static void Unmount();
  // Reads again what the menu reads when it opens, after content was
  // installed or removed: the mod catalog, the mod previews, the languages
  // and the content packs.
  void ReloadContent();
  // True when a restart-bound row differs from the value the run started
  // with.
  bool RestartPending() const;

  // Footer prompts for a state, as i18n catalog keys. A null key hides its
  // button, B has no visibility variable of its own, so a null there leaves
  // the standing label alone.
  struct FooterLabels {
    const char *a = nullptr;
    const char *b = nullptr;
    const char *x = nullptr;
    const char *y = nullptr;
    const char *back = nullptr;
    Action aBind = Action::Confirm;
    Action xBind = Action::Count;
    Action yBind = Action::Count;
    Action backBind = Action::Count;
    bool prompts = true;
  };

  // The lists of the layout, in the order of the menu table Create loads.
  // kNoMenu names none.
  enum MenuId : size_t {
    kSectionMenu,
    kExtrasMenu,
    kModMenu,
    kDLCMenu,
    kLangMenu,
    kAchvMenu,
    kBindMenu,
    kSettingsMenu,
    kMenuCount = kSettingsMenu + kSettingsPageCount,
    kNoMenu = kMenuCount,
  };

  void Transition(State next);
  void EnforceActiveFlags();
  void ActivateOnly(MenuId target);
  // Shows exactly the named lists and hides every other one.
  void ShowOnly(std::initializer_list<MenuId> visible);
  // Shows the lists the current state calls for.
  void ApplyVisibility();
  void SetDetailsHeader(const std::string &details);
  // The catalog key of the screen a state shows below a page, or null for a
  // page of its own.
  static const char *ScreenKey(State state);
  // Writes the path of the screen on show where the page name sits.
  void UpdateBreadcrumb();
  // transition block clears alongside the row description.
  void SetKeybindChrome(const char *hintKey);
  void SetFooter(const FooterLabels &f);
  // Lays the shown footer prompts out left to right.
  void PlaceFooter();
  // The state a sidebar row leads to.
  State SectionState(int cursor) const;
  // The list an Extras side list row leads to.
  static State ExtrasState(int cursor);
  // The state whose list is on screen: the one this menu is in, or, from the
  // sidebar, the one the highlighted row previews.
  State ContentState() const;
  // The list that state shows, which the sidebar puts up beside itself so the
  // highlighted section can be read before it is entered.
  MenuId ContentMenu();
  // Points the preview at a sidebar row, on every cursor move.
  void SyncPreview(int cursor);
  // A click on the sidebar or the list beside it, whichever is not focused,
  // moves focus there and is spent. True when the focus moved.
  bool PointerHop();
  void HandleSection();
  void HandleExtras();
  void HandleModlist();
  void HandleDLCList();
  void HandleLangList();
  void HandleLangAdd();
  void HandleLangPick();
  void HandleLangJob();
  void HandleLangNotice();
  void HandleAchvlist();
  void HandleSettings();
  // Sets the row's value from where the pointer sits along it: the button it
  // is over, or the position it names on a slider track. True when the pointer
  // was on a control, so a click that missed one does nothing.
  bool SetRowFromPointer(int row, f32 x, bool dragging);
  // Repeat step for a held direction on a bar row, or 0.
  int HeldStep(int cursor);
  void HandleKeybinds();
  // Steps the cursor off a section title in the direction it was moving, and
  // around the end of the list.
  bool SkipBindHeader();
  BindEntry BindAt(int slot) const { return BindEntry::At(slot); }
  int FirstBindSlot() const;
  // Puts the group's first section title at the top of the list, with the
  // cursor on its first row.
  void JumpToBindGroup(int group);
  // The jump entries and the keys that step through them. True when one took
  // the input.
  bool HandleBindGroups();
  void HandleKeybindCapture();
  void HandleReorder();
  void HandleConfirmDelete();
  void HandleConfirmReboot();
  void HandleConfirmResetBinds();
  void HandleConfirmResetCheats();
  void HandleConfirmLeave();
  void HandleConfirmDisplay();
  // Save, Apply and Reset Page, on a page of rows that hold values. True when
  // one was taken.
  bool HandlePageCommands();
  // Applies the page, and with save writes the config file. A display change
  // goes through the keep or revert prompt before the menu moves to next.
  void CommitSettings(bool save, State next);
  // Leaves the page for the sidebar, selecting slot, or staying on the row it
  // holds for -1. A page with held values asks first.
  void LeaveSettings(int slot);
  void FinishLeave();

  MenuId SectionMenu();
  MenuId ExtrasMenu();
  MenuId ModsMenu();
  MenuId DLCMenu();
  MenuId LanguagesMenu();
  MenuId AchvMenu();
  MenuId SettingsMenu();
  MenuId BindsMenu();
  MenuId ModsIfAny();
  MenuId DLCIfAny();
  MenuId LanguagesIfAny();
  MenuId NoMenu();

  void ExitSection();
  void ExitExtras();
  void ExitModList();
  void ExitDLCList();
  void ExitLangList();
  void ExitConfirm();
  void ExitNotice();
  void ExitAchvList();
  void ExitSettings();
  void ExitKeybinds();

  void EnterSection();
  void EnterExtras();
  void EnterModList();
  void EnterDLCList();
  void EnterLangList();
  void EnterLangAdd();
  void EnterLangPick();
  void EnterLangJob();
  void EnterLangNotice();
  void EnterAchvList();
  void EnterSettings();
  void EnterKeybinds();
  void EnterKeybindCapture();
  void EnterReorder();
  void EnterConfirmDelete();
  void EnterConfirmReboot();
  void EnterConfirmResetBinds();
  void EnterConfirmResetCheats();
  void EnterConfirmLeave();
  void EnterConfirmDisplay();
  void EnterClosing();

  void RefreshSection();
  void RefreshExtras();
  void RefreshModList();
  void RefreshReorder();
  void RefreshDLCList();
  void RefreshLangList();
  void RefreshLangJob();
  void RefreshLangNotice();
  void RefreshAchvList();
  void RefreshSettings();
  void RefreshKeybinds();
  void RefreshConfirmDisplay();
  // The description panel's restart and pending lines, and whether the panel
  // shows at all, for the selected row.
  void UpdateDescPanel();

  struct StateRow {
    State state;
    InputOwner owner;
    MenuId (ConfigMenu::*shown)();
    bool sidebar;
    bool keepShown;
    MenuId (ConfigMenu::*active)();
    void (ConfigMenu::*exit)();
    void (ConfigMenu::*enter)();
    void (ConfigMenu::*refresh)();
    void (ConfigMenu::*handle)();
  };
  static constexpr std::array<StateRow, size_t(State::Count)> BuildStates();
  static const std::array<StateRow, size_t(State::Count)> kStates;

  void UpdateDetailPanel(int cursor);
  void UpdateDLCDetail(int cursor);
  // The detail of the DLC or the pack a slot of the DLC list holds.
  void UpdateContentDetail(int slot);
  // Steps the DLC list's cursor off the section title before the packs in the
  // direction it was moving. True when it moved.
  bool SkipContentBreak();
  // Writes a detail panel's name, its description wrapped to descLines and
  // the facts under it, and blanks what is left over.
  void SetPanel(const char *panel, const std::string &head,
                const std::string &desc, int descLines,
                std::initializer_list<std::string> info);
  // The detail panel of the list on show, for the row its cursor holds.
  void ShowListDetail(State list);
  // The caption row over the list on show, hidden for a list without one, and
  // the notice in place of the rows of an empty list.
  void UpdateCaptions();
  void UpdateLanguageDetail(int index);
  // The feature lines of a language in the DLC panel, hidden for -1.
  void ShowLanguageFeatures(int index);
  // The install progress line under a language's features, empty to hide.
  void SetLanguageProgress(const std::string &text);
  void UpdatePackDetail(int index);
  // The lists Extras opens, which back out to its side list.
  static bool OpensFromExtras(State state);
  // The states that show the Extras side list in the sidebar's place.
  static bool UnderExtras(State state);
  // Fills the Extras overview tiles with the live counts and shows them, or
  // hides them.
  void ShowExtrasOverview(bool show);
  // Shows the list a side list row leads to, on every cursor move.
  void SyncExtrasPreview(int cursor);
  // Row visuals of the list on show, which a preview refreshes as an entered
  // list does.
  void RefreshListVisuals(State list);
  void ShowLanguageNotice(const std::string &text);
  void HideDetailPanel();
  void HideDLCDetail();
  void UpdateFooter();
  void SetRowDesc(const std::string &text);
  void UpdateAchvDetail(int cursor);
  void UpdateSettingsRowDesc(int slot);
  // Names the entries of the sidebar and the Extras side list.
  void FillSideLists();
  void RefreshModVisuals();
  void RefreshDLCVisuals();
  void RefreshLangVisuals();
  void RefreshAchvVisuals();
  // Puts a settings page's rows into its list's entries.
  void FillSettingsPage(SettingsPage page);
  void RefreshSettingsVisuals();
  void RefreshKeybindVisuals();
  bool DiscoverMenus();
  void ResetMenus();
  void ResetInteraction();
  AnimeMenu CurrentSettingsList();

  Surface surface_ = Surface::Title;
  PPCFunc *parent_update_ = nullptr;
  bool active_ = false;
  // Whether the lists hold their entries.
  bool filled_ = false;
  std::array<MenuEntries, kMenuCount> entries_;
  bool dirty_ = false;
  bool reboot_accepted_ = false;

  SettingsPage settings_page_ = SettingsPage::Game;
  int capture_slot_ = -1;
  int capture_chip_ = -1;
  int last_bind_slot_ = 0;
  // The chip the cursor is on, the keyboard's two and then the controller's.
  int bind_chip_ = 0;
  std::string conflict_label_;
  bool conflict_shown_ = false;
  int last_settings_slot_ = 0;
  int last_content_slot_ = 0;
  // The sidebar row a leave prompt selects once answered, or -1.
  int leave_slot_ = -1;
  // Where the display prompt goes once answered, and whether the change it
  // keeps or reverts was saved to the config file.
  State after_display_ = State::Settings;
  bool display_saved_ = false;
  std::chrono::steady_clock::time_point display_deadline_{};
  static constexpr std::chrono::seconds kDisplayKeepTime{15};
  // Held-direction auto-repeat on bar rows, counted in menu frames: a short
  // delay so a tap still moves one step, then a step every other frame.
  static constexpr int kHeldRepeatDelay = 18;
  static constexpr int kHeldRepeatInterval = 2;
  int held_dir_ = 0;
  int held_frames_ = 0;
  // List slot a pointer drag has latched onto, or -1.
  int drag_row_ = -1;
  int reorder_origin_ = -1;
  int delete_index_ = -1;
  enum class DeleteKind { Mod, DLC, Language };
  static const char *DeleteKindName(DeleteKind kind);
  DeleteKind delete_kind_ = DeleteKind::Mod;
  std::string lang_prompt_;
  std::string lang_notice_;
  int lang_pick_ = 0;
  std::vector<bool> lang_accept_;
  std::string notice_source_;
  std::vector<std::string> notice_wrapped_;
};

} // namespace bd::engine
