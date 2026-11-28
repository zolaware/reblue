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

#include "core/settings_model.h"
#include "engine/d2anime/d2anime.h"
#include "engine/input/actions.h"
#include "installer/language_job.h"

#include <array>
#include <initializer_list>
#include <string>
#include <vector>

#include <rex/ppc/recompiled_code.h>
#include <rex/ppc/context.h>
#include <rex/types.h>

struct PPCContext;

namespace bd::engine {

class ConfigMenu {
public:
  // Which host is showing the menu. The in-game surface drops the sections that
  // only make sense before a save is loaded, and every restart-bound row with
  // them.
  enum class Surface { Title, InGame };

  enum class State {
    Init,
    Section,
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
  bool IsClosing() const { return state_ == State::Closing; }
  // True once the screen is up and drawing, which is when a fade held over
  // the load can start lifting.
  bool IsOnScreen() const { return active_ && task_ && task_.IsVisible(); }
  bool WantsRestart() const { return wants_restart_; }

  u32 TaskAddr() const { return task_.Address(); }

  static constexpr size_t kFooterCaps = 5;

private:
  void Mount();
  static void Unmount();
  void FlushSettings();
  void MarkSettingsDirty(bool restartBound);

  // Footer prompts for a state, as i18n catalog keys. A null key hides its
  // button, B has no visibility variable of its own, so a null there leaves
  // the standing label alone.
  struct FooterLabels {
    const char *a = nullptr;
    const char *b = nullptr;
    const char *x = nullptr;
    const char *y = nullptr;
    const char *back = nullptr;
    Action xBind = Action::Count;
    Action yBind = Action::Count;
    Action backBind = Action::Count;
    bool prompts = true;
  };

  void Transition(State next);
  void EnforceActiveFlags();
  void ActivateOnly(AnimeMenu *target);
  // Shows exactly the named lists and hides every other one.
  void ShowOnly(std::initializer_list<AnimeMenu *> visible);
  // Shows the lists the current state calls for.
  void ApplyVisibility();
  void SetHeaders(const std::string &sections, const std::string &mods,
                  const std::string &details);
  // transition block clears alongside the row description.
  void SetKeybindChrome(const char *hintKey);
  void SetFooter(const FooterLabels &f);
  // The state a sidebar row leads to.
  State SectionState(int cursor) const;
  // The state whose list is on screen: the one this menu is in, or, from the
  // sidebar, the one the highlighted row previews.
  State ContentState() const;
  // The list that state shows, which the sidebar puts up beside itself so the
  // highlighted section can be read before it is entered.
  AnimeMenu *ContentMenu();
  // Points the preview at a sidebar row, on every cursor move.
  void SyncPreview(int cursor);
  // Hands focus to whichever of the sidebar and the list beside it the pointer
  // is over, so a click hits the row under it rather than the cursor some
  // other list is holding. True when the focus moved.
  bool PointerHop();
  void HandleSection();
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
  bool SkipBindSpacer();
  BindEntry BindAt(int slot) const {
    return BindGridEntry(bind_page_, slot);
  }
  int FirstBindSlot() const;
  void ShowBindPage(int page);
  bool HandleBindTabs();
  void HandleKeybindCapture();
  void HandleReorder();
  void HandleConfirmDelete();
  void HandleConfirmReboot();
  void HandleConfirmResetBinds();

  AnimeMenu *SectionMenu();
  AnimeMenu *ModsMenu();
  AnimeMenu *DLCMenu();
  AnimeMenu *LanguagesMenu();
  AnimeMenu *AchvMenu();
  AnimeMenu *SettingsMenu();
  AnimeMenu *BindsMenu();
  AnimeMenu *ModsIfAny();
  AnimeMenu *DLCIfAny();
  AnimeMenu *LanguagesIfAny();
  AnimeMenu *NoMenu();

  void ExitSection();
  void ExitModList();
  void ExitDLCList();
  void ExitLangList();
  void ExitConfirm();
  void ExitNotice();
  void ExitAchvList();
  void ExitSettings();
  void ExitKeybinds();

  void EnterSection();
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
  void EnterClosing();

  void RefreshSection();
  void RefreshModList();
  void RefreshReorder();
  void RefreshDLCList();
  void RefreshLangList();
  void RefreshLangJob();
  void RefreshLangNotice();
  void RefreshAchvList();
  void RefreshSettings();
  void RefreshKeybinds();

  struct StateRow {
    State state;
    InputOwner owner;
    AnimeMenu *(ConfigMenu::*shown)();
    bool sidebar;
    bool keepShown;
    AnimeMenu *(ConfigMenu::*active)();
    void (ConfigMenu::*exit)();
    void (ConfigMenu::*enter)();
    void (ConfigMenu::*refresh)();
    void (ConfigMenu::*handle)();
  };
  static constexpr std::array<StateRow, size_t(State::Count)> BuildStates();
  static const std::array<StateRow, size_t(State::Count)> kStates;

  void UpdateDetailPanel(int cursor);
  void UpdateDLCDetail(int cursor);
  void SetPanelLines(const char *varPrefix, const std::string &text,
                     int lineCount);
  void UpdateLanguageDetail(int index);
  void ShowLanguageNotice(const std::string &text);
  void HideDetailPanel();
  void HideDLCDetail();
  void UpdateFooter();
  void SetRowDesc(const std::string &text);
  void UpdateAchvRowDesc(int cursor);
  void UpdateSettingsRowDesc(int slot);
  void PopulateNames();
  void RefreshModVisuals();
  void RefreshDLCVisuals();
  void RefreshAchvVisuals();
  void RefreshSettingsVisuals();
  void RefreshKeybindVisuals();
  bool DiscoverMenus();
  bool MenusReady();
  void ResetMenus();
  void ResetInteraction();
  AnimeMenu &CurrentSettingsList();

  static constexpr size_t kFixedMenus = 6;
  static constexpr size_t kMenuCount = kSettingsSectionCount + kFixedMenus;
  std::array<AnimeMenu *, kMenuCount> Menus();

  State state_ = State::Init;
  Surface surface_ = Surface::Title;
  PPCFunc *parent_update_ = nullptr;
  bool active_ = false;
  bool dirty_ = false;
  bool settings_dirty_ = false;
  bool settings_restart_dirty_ = false;
  bool wants_restart_ = false;
  // Survives the Destroy/Create menu restart cycle, consumed on first
  // transition of the rebuilt task.
  State resume_state_ = State::Section;

  D2AnimeTask task_;
  // Last glyph generation pushed into the cap vars (see kFooterGlyphs).
  u32 glyph_gen_ = 0;
  std::array<Action, kFooterCaps> footer_binds_{};
  AnimeMenu section_menu_;
  AnimeMenu modlist_menu_;
  AnimeMenu dlclist_menu_;
  AnimeMenu langlist_menu_;
  AnimeMenu achvlist_menu_;
  AnimeMenu bind_menu_;
  AnimeMenu settings_menus_[kSettingsSectionCount];

  SettingsPage settings_page_ = SettingsPage::Gameplay;
  int capture_slot_ = -1;
  int capture_chip_ = -1;
  int last_bind_slot_ = 0;
  int bind_chip_ = 0;
  int bind_page_ = 0;
  std::string conflict_label_;
  bool conflict_shown_ = false;
  int last_settings_slot_ = 0;
  // Held-direction auto-repeat on bar rows, counted in menu frames: a short
  // delay so a tap still moves one step, then a step every other frame.
  static constexpr int kHeldRepeatDelay = 18;
  static constexpr int kHeldRepeatInterval = 2;
  int held_dir_ = 0;
  int held_frames_ = 0;
  // List slot a pointer drag has latched onto, or -1.
  int drag_row_ = -1;
  // Set when a cancel hands the sidebar back with the pointer still over the
  // list it left, so PointerHop does not immediately walk back in. Cleared the
  // moment the pointer is off that list.
  bool hop_blocked_ = false;
  // Shared by every list: a transition resets it, so the panels below the
  // cursor always rebuild for the list being entered.
  D2AnimeCursor cursor_;
  int reorder_origin_ = -1;
  int delete_index_ = -1;
  enum class DeleteKind { Mod, DLC, Language };
  static const char *DeleteKindName(DeleteKind kind);
  DeleteKind delete_kind_ = DeleteKind::Mod;
  std::string lang_prompt_;
  std::string lang_notice_;
  int lang_pick_ = 0;
  std::vector<bool> lang_accept_;
  SysMesConfirm confirm_popup_;
  SysMesNotice notice_popup_;
  std::string notice_source_;
  std::vector<std::string> notice_wrapped_;
};

} // namespace bd::engine
