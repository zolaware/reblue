/**
 * @file    engine/menus/config_menu_input.cpp
 * @brief   ConfigMenu per-state input handling.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "engine/menus/config_menu.h"
#include "core/i18n.h"
#include "core/logging.h"
#include "engine/menus/settings_model.h"
#include "engine/d2anime/anime_mouse.h"
#include "engine/d2anime/d2anime.h"
#include "engine/sfx.h"
#include "engine/game_options.h"
#include "engine/glyph_set.h"
#include "engine/input/binding_registry.h"
#include "engine/input/input_sources.h"
#include "engine/menus/config_layout.h"
#include "engine/menus/config_menu_data.h"
#include "platform/platform.h"

#include <algorithm>
#include <cstdlib>
#include <string>
#include <utility>

#include <rex/types.h>

namespace bd::engine {

namespace {

int SelectableChip(const BindEntry &entry, int chip, int step) {
  for (int c = chip; c >= 0 && c < kBindChipCount; c += step) {
    if (!entry.ChipFixed(c))
      return c;
  }
  return -1;
}

bool LeftButtonDown() {
  return InputSources::Get().Active(
      Source{.type = SourceKind::kKey,
             .code = static_cast<u16>(rex::VirtualKey::kLButton)});
}

int SettleChip(const BindEntry &entry, int chip) {
  if (const int down = SelectableChip(entry, chip, -1); down >= 0)
    return down;
  const int up = SelectableChip(entry, chip, 1);
  return up >= 0 ? up : 0;
}

} // namespace

// The pointer, not the cursor, says which list a click is meant for. Without
// this the sidebar and the list beside it disagree the moment the mouse crosses
// between them, and a click hits whichever row the other one was holding.
bool ConfigMenu::PointerHop() {
  // A slider being swept off the left of its row is still that row's drag,
  // not a reach for the sidebar.
  if (drag_row_ >= 0 || !MenuMouse::Get().MouseHasCursor()) {
    hop_blocked_ = false;
    return false;
  }

  int row = -1;
  f32 x = 0.0f;
  switch (state_) {
  case State::Section: {
    AnimeMenu *content = ContentMenu();
    if (!content || !content->PointerRowX(row, x)) {
      hop_blocked_ = false;
      return false;
    }
    if (hop_blocked_)
      return false;
    Transition(ContentState());
    return true;
  }
  case State::Settings:
  case State::ModList:
  case State::DLCList:
  case State::LangList:
  case State::AchvList:
    if (!section_menu_.PointerRowX(row, x))
      return false;
    // Straight onto the row under the pointer, so the preview it opens is the
    // one being pointed at rather than the one the sidebar last held.
    section_menu_.SetCursorIndex(row);
    Transition(State::Section);
    return true;
  default:
    // A carried mod and a capture are holding the frame for something else.
    return false;
  }
}

void ConfigMenu::HandleSection() {
  if (CheckAction(Action::Confirm)) {
    const State next = SectionState(section_menu_.CursorIndex());
    if (next != State::Section)
      Transition(next);
    return;
  }

  if (CheckAction(Action::Cancel)) {
    if (DlcChanged() || installer::LanguageJob::Get().Changed() || settings_restart_dirty_)
      Transition(State::ConfirmReboot);
    else
      Transition(State::Closing);
  }
}

// Read-only, so B is the only input the list takes.
void ConfigMenu::HandleAchvlist() {
  if (CheckAction(Action::Cancel))
    Transition(State::Section);
}

// A bar row sweeps while a direction is held. bdInputCheckButton is edge-gated,
// so without this a long press moves one step and stops.
int ConfigMenu::HeldStep(int cursor) {
  const int held = ButtonHeld(Button::Left)    ? -1
                   : ButtonHeld(Button::Right) ? 1
                                               : 0;
  if (held != held_dir_) {
    held_dir_ = held;
    held_frames_ = 0;
    return 0;
  }
  if (!held)
    return 0;

  ++held_frames_;
  const auto ui = SettingsRowUi(settings_page_, cursor);
  if (ui != RowUi::Slider && ui != RowUi::SliderSteps)
    return 0;
  if (held_frames_ < kHeldRepeatDelay)
    return 0;
  return (held_frames_ - kHeldRepeatDelay) % kHeldRepeatInterval == 0 ? held
                                                                     : 0;
}

// The pointer names a value rather than a direction: an option button sets the
// option it is, and a point along a slider track sets the value it stands for.
bool ConfigMenu::SetRowFromPointer(int row, f32 x, bool dragging) {
    const auto page = settings_page_;
    if (row < 0 || row >= static_cast<int>(SettingsCount(page)))
        return false;

    if (SettingsDisabled(page, row)) {
        if (!dragging)
            sfx::Play(sfx::kDisabled);
        return false;
    }

    const auto ui = SettingsRowUi(page, row);
    bool changed = false;
    bool playSound = false;

    if (ui == RowUi::Slider || ui == RowUi::SliderSteps) {
        double fraction = 0.0;
        if (!SettingItemTemplate::SliderFractionAt(x, dragging, fraction))
            return false;

        if (ui == RowUi::Slider) {
            const double oldFrac = SettingsSliderFraction(page, row);
            const double lo = SettingsSliderMin(page, row);
            const double hi = SettingsSliderMax(page, row);
            changed = SetSliderValue(page, row, lo + fraction * (hi - lo));

            if (changed) {
                constexpr int kAudioSteps = 10;
                const int oldStep = static_cast<int>(oldFrac * kAudioSteps + 0.5);
                const int newStep = static_cast<int>(fraction * kAudioSteps + 0.5);
                if (oldStep != newStep) {
                    playSound = true;
                }
            }
        }
        else {
            const int count = SettingsOptionCount(page, row);
            const double oldFrac = SettingsSliderFraction(page, row);
            const int oldOption = static_cast<int>(oldFrac * (count - 1) + 0.5);
            const int targetOption = static_cast<int>(fraction * (count - 1) + 0.5);

            changed = count > 1 && SetSelectedOption(page, row, targetOption);
            if (changed && targetOption != oldOption) {
                playSound = true;
            }
        }
    }
    else if (ui == RowUi::Buttons) {
        if (dragging)
            return false;
        const int option =
            SettingItemTemplate::ButtonAt(x, SettingsOptionCount(page, row));
        if (option < 0)
            return false;
        changed = SetSelectedOption(page, row, option);
        if (changed) {
            playSound = true;
        }
    }
    else {
        return false;
    }

    if (changed) {
        if (playSound)
            sfx::Play(sfx::kCursor);

        MarkSettingsDirty(SettingsRestartBound(page, row));
    }
    return true;
}

void ConfigMenu::HandleSettings() {
  const auto page = settings_page_;
  const int slot = CurrentSettingsList().CursorIndex();

  // Section titles are entries like any other, since the engine bounds the
  // cursor by the entry count alone, so step over one in the direction the
  // cursor was traveling. The pointer stands down, as it does on the keybind
  // screen's spacer band: hover parks wherever the mouse is.
  if (SettingsSlotToRow(page, slot) < 0) {
    // A pointer parked on a title leaves the cursor there, so the way back out
    // has to be answered before the nudge returns.
    if (CheckAction(Action::Cancel)) {
      Transition(State::Section);
      return;
    }
    if (!MenuMouse::Get().MouseHasCursor()) {
      const int slots = static_cast<int>(SettingsSlotCount(page));
      const int to = last_settings_slot_ <= slot ? slot + 1 : slot - 1;
      if (to >= 0 && to < slots)
        CurrentSettingsList().SetCursorIndex(to);
    }
    return;
  }
  last_settings_slot_ = slot;

  const int cursor = SettingsSlotToRow(page, slot);

  int dir = 0;
  if (CheckButton(Button::Left))
    dir = -1;
  else if (CheckButton(Button::Right))
    dir = 1;

  const int repeat = HeldStep(cursor);
  if (dir == 0)
    dir = repeat;

  if (dir != 0) {
    if (SettingsDisabled(page, cursor) && repeat == 0)
      sfx::Play(sfx::kDisabled);

    if (CycleSetting(page, cursor, dir)) {
      sfx::Play(sfx::kCursor);
      MarkSettingsDirty(SettingsRestartBound(page, cursor));
    }
    return;
  }

  // A latched slider follows the pointer for as long as confirm is held, so a
  // bar is dragged rather than clicked one position at a time. It keeps the
  // row it started on: the bands are 34px and a drag along one would otherwise
  // fall off it.
  const bool pointer = MenuMouse::Get().MouseHasCursor();
  const bool confirmDown = CheckAction(Action::Confirm);
  if (drag_row_ >= 0) {
    f32 x = 0.0f;
    if (pointer && ActionHeld(Action::Confirm) &&
        CurrentSettingsList().RowPointerX(drag_row_, x)) {
      SetRowFromPointer(SettingsSlotToRow(page, drag_row_), x, true);
      return;
    }
    drag_row_ = -1;
  }

  if (confirmDown) {
    // The row under the pointer, not the one the cursor holds: hover keeps the
    // two together a frame later than the click, and a click off every row is
    // spent on nothing.
    int hitSlot = slot;
    f32 x = 0.0f;
    if (pointer && !CurrentSettingsList().PointerRowX(hitSlot, x))
      return;
    const int row = SettingsSlotToRow(page, hitSlot);
    if (row < 0)
      return;

    if (SettingsRowUi(page, row) == RowUi::Action) {
      if (SettingsDisabled(page, row)) {
          sfx::Play(sfx::kDisabled);
          return;
      }
      if (SettingsRowAction(page, row) == SettingAction::Keybinds) {
        bind_chip_ = Glyphs::Get().Resolved() == GlyphSet::Keyboard
                         ? 0
                         : kBindPadChip;
        Transition(State::Keybinds);
      }
      return;
    }

    // A click acts on the control under it and on nothing else, so missing one
    // does nothing at all. A press that reports no pointer is a pad press, and
    // steps the row forward the way Right does.
    if (pointer) {
      if (SetRowFromPointer(row, x, false)) {
        const auto ui = SettingsRowUi(page, row);
        if (ui == RowUi::Slider || ui == RowUi::SliderSteps)
          drag_row_ = hitSlot;
      }
      return;
    }

    const auto ui = SettingsRowUi(page, row);
    if (ui == RowUi::Slider || ui == RowUi::SliderSteps) {
        return;
    }

    if (SettingsDisabled(page, row)) {
        sfx::Play(sfx::kDisabled);
        return;
    }

    if (CycleSetting(page, row, 1)) {
      sfx::Play(sfx::kOpen);
      MarkSettingsDirty(SettingsRestartBound(page, row));
    }
    return;
  }

  if (CheckAction(Action::Cancel))
    Transition(State::Section);
}

int ConfigMenu::FirstBindSlot() const {
  const int slots = BindEntry::GridRows() * kBindGridCols;
  for (int col = 0; col < kBindGridCols; ++col)
    for (int slot = col; slot < slots; slot += kBindGridCols)
      if (BindAt(slot).Bindable())
        return slot;
  return 0;
}

void ConfigMenu::ShowBindPage(int page) {
  if (page == bind_page_ || page < 0 || page >= kBindPageCount)
    return;
  bind_page_ = page;
  bind_menu_.SetCursorIndex(FirstBindSlot());
  last_bind_slot_ = bind_menu_.CursorIndex();
  conflict_shown_ = false;
  sfx::Play(sfx::kCursor);
  RefreshKeybindVisuals();
  SetKeybindChrome(nullptr);
  GetLayout().SyncVars(task_.AnimeData());
}

bool ConfigMenu::HandleBindTabs() {
  if (CheckAction(Action::PrevPage)) {
    ShowBindPage((bind_page_ + kBindPageCount - 1) % kBindPageCount);
    return true;
  }
  if (CheckAction(Action::NextPage)) {
    ShowBindPage((bind_page_ + 1) % kBindPageCount);
    return true;
  }
  f32 x = 0.0f, y = 0.0f;
  if (!MenuMouse::Get().MouseHasCursor() || !MenuMouse::CursorInMenuSpace(x, y))
    return false;
  const int tab = ConfigLayout::BindTabAt(x, y);
  if (tab < 0 || !CheckAction(Action::Confirm))
    return false;
  ShowBindPage(tab);
  return true;
}

bool ConfigMenu::SkipBindSpacer() {
  const int slot = bind_menu_.CursorIndex();
  if (BindAt(slot).Bindable())
    return false;

  const int slots = BindEntry::GridRows() * kBindGridCols;
  const int delta = slot - last_bind_slot_;
  int to = -1;
  if (delta != 0 && delta % kBindGridCols == 0) {
    int step = delta > 0 ? kBindGridCols : -kBindGridCols;
    if (std::abs(delta) > kBindGridCols)
      step = -step;
    for (int s = slot + step; s >= 0 && s < slots && to < 0; s += step)
      if (BindAt(s).Bindable())
        to = s;
  } else {
    for (int d = kBindGridCols; d < slots && to < 0; d += kBindGridCols) {
      if (slot - d >= 0 && BindAt(slot - d).Bindable())
        to = slot - d;
      else if (slot + d < slots && BindAt(slot + d).Bindable())
        to = slot + d;
    }
  }
  if (to < 0)
    to = last_bind_slot_;
  bind_menu_.SetCursorIndex(to);
  last_bind_slot_ = to;
  return true;
}

void ConfigMenu::HandleKeybinds() {
  AnimeMenu &list = bind_menu_;
  const int step = CheckAction(Action::NavRight)  ? 1
                   : CheckAction(Action::NavLeft) ? -1
                                                  : 0;
  if (step != 0)
    MenuMouse::Get().SetMouseHasCursor(false);
  const bool pointer = MenuMouse::Get().MouseHasCursor();

  int cursor = list.CursorIndex();
  if (const BindEntry at = BindAt(cursor); at.Bindable()) {
    last_bind_slot_ = cursor;
    bind_chip_ = SettleChip(at, bind_chip_);
  } else if (!pointer && SkipBindSpacer()) {
    return;
  }

  if (const BindEntry at = BindAt(cursor); step != 0 && at.Bindable()) {
    const int chip = SelectableChip(at, bind_chip_ + step, step);
    const int target = cursor + step;
    if (chip >= 0) {
      bind_chip_ = chip;
      sfx::Play(sfx::kCursor);
    } else if ((cursor % kBindGridCols == 0) == (step > 0) &&
               BindAt(target).Bindable()) {
      list.SetCursorIndex(target);
      cursor = target;
      last_bind_slot_ = target;
      bind_chip_ = SettleChip(BindAt(target), step > 0 ? 0 : kBindPadChip);
      sfx::Play(sfx::kCursor);
    }
  }

  const BindEntry current = BindAt(cursor);

  int hoverRow = -1, hoverChip = -1;
  f32 hoverX = 0.0f;
  if (pointer && list.PointerRowX(hoverRow, hoverX))
    hoverChip = KeybindItemTemplate::ChipAt(hoverX);
  const BindEntry hovered = BindAt(hoverRow);
  const bool hovering = hovered.Bindable() && hoverChip >= 0;
  if (hovering && !hovered.ChipFixed(hoverChip))
    bind_chip_ = hoverChip;

  if (HandleBindTabs())
    return;

  if (CheckAction(Action::Confirm)) {
    if (pointer && !hovering && LeftButtonDown())
      return;
    const int slot = hovering ? hoverRow : cursor;
    const int chip = hovering ? hoverChip : bind_chip_;
    const BindEntry entry = BindAt(slot);
    if (!entry.Bindable())
      return;
    if (entry.ChipFixed(chip)) {
      sfx::Play(sfx::kDisabled);
      return;
    }
    capture_slot_ = slot;
    capture_chip_ = chip;
    conflict_shown_ = false;
    bd::platform::KeyCapture::Get().Begin();
    Transition(State::KeybindCapture);
    return;
  }

  if (CheckAction(Action::ClearBinding)) {
    const BindEntry &entry = hovering ? hovered : current;
    const int chip = hovering ? hoverChip : bind_chip_;
    if (entry.Bindable() && entry.ClearChip(chip))
      MarkSettingsDirty(false);
    return;
  }

  if (CheckAction(Action::ResetDefaults)) {
    Transition(State::ConfirmResetBinds);
    return;
  }

  if (CheckAction(Action::Cancel))
    Transition(State::Settings);
}

void ConfigMenu::HandleModlist() {
  if (CheckAction(Action::Confirm) && vfs::VFS::Get().Mods().Count() > 0) {
    Transition(State::Reorder);
    return;
  }

  if (CheckAction(Action::ToggleContent) && vfs::VFS::Get().Mods().Count() > 0) {
    const int cursor = modlist_menu_.CursorIndex();
    FlipMod(cursor);
    dirty_ = true;
    REXBD_DEBUG("config toggled mod[{}]", cursor);
    return;
  }

  if (CheckAction(Action::DeleteContent) && vfs::VFS::Get().Mods().Count() > 0) {
    delete_index_ = modlist_menu_.CursorIndex();
    delete_kind_ = DeleteKind::Mod;
    Transition(State::ConfirmDelete);
    return;
  }

  if (CheckAction(Action::InstallContent)) {
    if (InstallMod()) {
      // Same as DLC install: list structure is baked into the generated CSV,
      // so a count change needs a menu restart. Destroy() saves and reloads.
      dirty_ = true;
      resume_state_ = State::ModList;
      wants_restart_ = true;
      Transition(State::Closing);
    }
    return;
  }

  if (CheckAction(Action::Cancel))
    Transition(State::Section);
}

void ConfigMenu::HandleDLCList() {
  if (CheckAction(Action::ToggleContent) && vfs::VFS::Get().DLC().Count() > 0) {
    const int cursor = dlclist_menu_.CursorIndex();
    ToggleDLC(cursor);
    RefreshDLCVisuals();
    REXBD_DEBUG("config toggled dlc[{}]", cursor);
    return;
  }

  if (CheckAction(Action::DeleteContent) && vfs::VFS::Get().DLC().Count() > 0) {
    delete_index_ = dlclist_menu_.CursorIndex();
    delete_kind_ = DeleteKind::DLC;
    Transition(State::ConfirmDelete);
    return;
  }

  if (CheckAction(Action::InstallContent)) {
    if (InstallDLC()) {
      // Row count and item template are baked into the generated CSV at task
      // load, so a count change requires a menu restart to pick them up.
      resume_state_ = State::DLCList;
      wants_restart_ = true;
      Transition(State::Closing);
    }
    return;
  }

  if (CheckAction(Action::Cancel))
    Transition(State::Section);
}

void ConfigMenu::HandleLangList() {
#ifdef REBLUE_BUILD_INSTALLER
  if (CheckAction(Action::DeleteContent)) {
    const int cursor = langlist_menu_.CursorIndex();
    if (cursor >= 0 && cursor < static_cast<int>(LanguageCount()) &&
        LanguageRemovable(cursor)) {
      delete_index_ = cursor;
      delete_kind_ = DeleteKind::Language;
      Transition(State::ConfirmDelete);
    }
    return;
  }

  if (CheckAction(Action::InstallContent)) {
    lang_prompt_.clear();
    Transition(State::LangAdd);
    return;
  }
#endif

  if (CheckAction(Action::Cancel))
    Transition(State::Section);
}

void ConfigMenu::HandleLangAdd() {
  if (!confirm_popup_.Poll())
    return;

  if (!confirm_popup_.Confirmed()) {
    confirm_popup_.Kill();
    installer::LanguageJob::Get().ClearSources();
    Transition(State::LangList);
    return;
  }

  confirm_popup_.Kill();

  std::string detail;
  auto &job = installer::LanguageJob::Get();
  switch (job.AddSources(detail)) {
  case installer::LanguageAddResult::Picked:
    lang_pick_ = 0;
    lang_accept_.assign(job.OfferCount(), false);
    Transition(State::LangPick);
    break;
  case installer::LanguageAddResult::Missing:
    lang_prompt_ = detail;
    Transition(State::LangAdd);
    break;
  case installer::LanguageAddResult::Canceled:
    Transition(State::LangList);
    break;
  case installer::LanguageAddResult::NothingNew:
    lang_notice_ = i18n::Text("menu.language.nothing_new");
    Transition(State::LangNotice);
    break;
  case installer::LanguageAddResult::Failed:
    lang_notice_ = i18n::Fmt("menu.language.failed", detail);
    Transition(State::LangNotice);
    break;
  }
}

void ConfigMenu::HandleLangPick() {
  if (!confirm_popup_.Poll())
    return;

  const bool yes = confirm_popup_.Confirmed();
  const bool canceled = confirm_popup_.Canceled();
  confirm_popup_.Kill();

  auto &job = installer::LanguageJob::Get();
  if (canceled) {
    job.ClearSources();
    REXBD_DEBUG("config language add canceled at question {}", lang_pick_);
    Transition(State::LangList);
    return;
  }

  const int offers = static_cast<int>(job.OfferCount());
  if (lang_pick_ < offers) {
    lang_accept_[static_cast<size_t>(lang_pick_)] = yes;
    ++lang_pick_;
    Transition(State::LangPick);
    return;
  }

  bool any = yes;
  for (bool on : lang_accept_)
    any = any || on;

  if (!any) {
    job.ClearSources();
    lang_notice_ = i18n::Text("menu.language.nothing_new");
    Transition(State::LangNotice);
    return;
  }

  std::string detail;
  if (!job.Start(lang_accept_, yes, detail)) {
    lang_notice_ = i18n::Fmt("menu.language.failed", detail);
    Transition(State::LangNotice);
    return;
  }

  Transition(State::LangJob);
}

void ConfigMenu::HandleLangJob() {
  std::string error;
  auto &job = installer::LanguageJob::Get();
  switch (job.Poll(error)) {
  case installer::LanguageJobOutcome::Running:
    if (CheckAction(Action::Cancel) && job.Cancelable())
      job.RequestCancel();
    break;
  case installer::LanguageJobOutcome::Canceled:
    Transition(State::LangList);
    break;
  case installer::LanguageJobOutcome::Failed:
    lang_notice_ = i18n::Fmt("menu.language.failed", error);
    Transition(State::LangNotice);
    break;
  case installer::LanguageJobOutcome::Done:
    resume_state_ = State::LangList;
    wants_restart_ = true;
    Transition(State::Closing);
    break;
  }
}

void ConfigMenu::HandleLangNotice() {
  if (CheckAction(Action::Confirm) || CheckAction(Action::Cancel))
    Transition(State::LangList);
}

void ConfigMenu::HandleKeybindCapture() {
  const std::string token = bd::platform::KeyCapture::Get().Poll();
  if (!token.empty()) {
    const BindEntry entry = BindAt(capture_slot_);
    std::string conflict;
    if (!BindEntry::ChipAccepts(capture_chip_, token)) {
      sfx::Play(sfx::kDisabled);
    } else if (entry.SetChip(capture_chip_, token, &conflict)) {
      MarkSettingsDirty(false);
      conflict_shown_ = !conflict.empty();
      conflict_label_ = std::move(conflict);
    }
    capture_slot_ = -1;
    capture_chip_ = -1;
    Transition(State::Keybinds);
    return;
  }

  if (bd::platform::KeyCapture::Get().WasCanceled()) {
    capture_slot_ = -1;
    capture_chip_ = -1;
    Transition(State::Keybinds);
    REXBD_DEBUG("config rebind canceled");
  }
}

void ConfigMenu::HandleReorder() {
  const int cursor = modlist_menu_.CursorIndex();

  if (cursor != reorder_origin_) {
    ReorderMod(reorder_origin_, cursor);
    reorder_origin_ = cursor;
    dirty_ = true;
    REXBD_DEBUG("config reorder: swapped to position {}", cursor);
  }

  if (CheckAction(Action::Confirm)) {
    Transition(State::ModList);
    REXBD_DEBUG("config reorder confirmed at position {}", cursor);
    return;
  }

  if (CheckAction(Action::Cancel)) {
    Transition(State::ModList);
    REXBD_DEBUG("config reorder canceled");
  }
}

void ConfigMenu::HandleConfirmDelete() {
  if (!confirm_popup_.Poll())
    return;

  const State list = delete_kind_ == DeleteKind::DLC        ? State::DLCList
                     : delete_kind_ == DeleteKind::Language ? State::LangList
                                                            : State::ModList;

  if (!confirm_popup_.Confirmed()) {
    confirm_popup_.Kill();
    REXBD_DEBUG("config delete canceled");
    Transition(list);
    return;
  }

  confirm_popup_.Kill();

  if (delete_kind_ == DeleteKind::Language) {
    if (!LanguageRemovable(delete_index_) ||
        !installer::LanguageJob::Get().Remove(vfs::VFS::Get().Paths().Game(),
                          LanguageCode(delete_index_),
                          LanguageName(delete_index_))) {
      REXBD_ERROR("config language remove failed for [{}]", delete_index_);
      Transition(State::LangList);
      return;
    }
    Transition(State::LangJob);
    return;
  }

  const bool ok = delete_kind_ == DeleteKind::DLC ? DeleteDLC(delete_index_)
                                                  : RemoveMod(delete_index_);
  if (!ok) {
    REXBD_ERROR("config {} delete failed for [{}]", DeleteKindName(delete_kind_),
             delete_index_);
    Transition(list);
    return;
  }

  REXBD_DEBUG("config deleted {}[{}]", DeleteKindName(delete_kind_),
           delete_index_);
  wants_restart_ = true;
  resume_state_ = list;
  Transition(State::Closing);
}

void ConfigMenu::HandleConfirmReboot() {
  if (!confirm_popup_.Poll())
    return;

  const bool confirmed = confirm_popup_.Confirmed();
  confirm_popup_.Kill();

  if (confirmed) {
    // Persist mod changes before the relaunch. WarmReboot::Request saves the
    // cvars, and DLC is already on disk.
    if (dirty_) {
      SaveAndReload();
      dirty_ = false;
    }
    bd::platform::WarmReboot::Get().Request();
    REXBD_DEBUG("config reboot confirmed");
  } else {
    REXBD_DEBUG("config reboot declined");
  }

  // CLOSING is a no-op once the relaunch proceeds. It is the path taken when
  // the reboot was declined or could not start.
  Transition(State::Closing);
}

void ConfigMenu::HandleConfirmResetBinds() {
  if (!confirm_popup_.Poll())
    return;

  const bool confirmed = confirm_popup_.Confirmed();
  confirm_popup_.Kill();

  if (confirmed) {
    if (BindEntry::ResetAll())
      MarkSettingsDirty(false);
    REXBD_DEBUG("config binds reset to defaults");
  } else {
    REXBD_DEBUG("config bind reset declined");
  }

  Transition(State::Keybinds);
}

} // namespace bd::engine
