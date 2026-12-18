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
#include "core/cvar_table.h"
#include "core/i18n.h"
#include "core/logging.h"
#include "engine/cheats.h"
#include "engine/d2anime/anime_mouse.h"
#include "engine/d2anime/d2anime.h"
#include "engine/input/binding_registry.h"
#include "engine/input/glyph_set.h"
#include "engine/input/input_sources.h"
#include "engine/menus/config_layout.h"
#include "engine/menus/config_menu_data.h"
#include "engine/menus/settings_model.h"
#include "engine/settings/game_options.h"
#include "engine/sound/sfx.h"
#include "platform/platform.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <string>
#include <utility>

#include <rex/types.h>
#include <rex/hid/input_system.h>

namespace bd::engine {

namespace {

// The leave prompt's answers are Save and then Discard.
constexpr int kLeaveDiscardAnswer = 1;

// A chip, from index toward step, that is not fixed.
int SelectableChip(const BindEntry &entry, int index, int step) {
  for (int c = index; c >= 0 && c < kBindChipCount; c += step) {
    if (!entry.ChipFixed(c))
      return c;
  }
  return -1;
}

int SettleChip(const BindEntry &entry, int index) {
  if (const int down = SelectableChip(entry, index, -1); down >= 0)
    return down;
  const int up = SelectableChip(entry, index, 1);
  return up >= 0 ? up : 0;
}

bool LeftButtonDown() {
  return InputSources::Get().Active(
      Source{.type = SourceKind::kKey,
             .code = static_cast<u16>(rex::VirtualKey::kLButton)});
}

} // namespace

// The pointer, not the cursor, says which list a click is meant for. Without
// this the sidebar and the list beside it disagree the moment the mouse crosses
// between them, and a click hits whichever row the other one was holding.
// Hover never moves focus. A click does, and is spent so the list it moves to
// does not read it as a confirm.
bool ConfigMenu::PointerHop() {
  MenuMouse &mouse = MenuMouse::Get();
  if (!mouse.Clicked())
    return false;

  int row = -1;
  f32 x = 0.0f;
  switch (Current()) {
  case State::Section:
  case State::Extras: {
    const AnimeMenu content = Menu(ContentMenu());
    if (!content || !content.PointerRowX(row, x))
      return false;
    mouse.SpendClick();
    Transition(ContentState());
    return true;
  }
  case State::Settings:
    if (!Menu(kSectionMenu).PointerRowX(row, x))
      return false;
    mouse.SpendClick();
    LeaveSettings(row);
    return true;
  case State::ModList:
  case State::DLCList:
  case State::LangList:
  case State::AchvList:
    if (!Menu(kExtrasMenu).PointerRowX(row, x))
      return false;
    // Straight onto the row under the pointer, so the preview it opens is the
    // one being pointed at rather than the one the side list last held.
    mouse.SpendClick();
    Menu(kExtrasMenu).SetCursorIndex(row);
    Transition(State::Extras);
    return true;
  default:
    // A carried mod and a capture are holding the frame for something else.
    return false;
  }
}

void ConfigMenu::HandleSection() {
  if (CheckAction(Action::Confirm)) {
    const State next = SectionState(Menu(kSectionMenu).CursorIndex());
    if (next != State::Section)
      Transition(next);
    return;
  }

  if (CheckAction(Action::Cancel)) {
    if (surface_ == Surface::Title &&
        (DlcChanged() || ModsChanged() ||
         LanguageJob::Get().Changed() || RestartPending()))
      Transition(State::ConfirmReboot);
    else
      Transition(State::Closing);
  }
}

void ConfigMenu::HandleExtras() {
  if (CheckAction(Action::Confirm) || CheckButton(Button::Right)) {
    Transition(ContentState());
    return;
  }

  if (CheckAction(Action::Cancel))
    Transition(State::Section);
}

// Read-only, so B is the only input the list takes.
void ConfigMenu::HandleAchvlist() {
  if (CheckAction(Action::Cancel))
    Transition(State::Extras);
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
  const auto ui = SettingsModel::Get().RowUi(settings_page_, cursor);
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
    SettingsModel &model = SettingsModel::Get();
    const auto page = settings_page_;
    if (row < 0 || row >= static_cast<int>(model.Count(page)))
        return false;

    if (model.Disabled(page, row)) {
        if (!dragging)
            SoundEffect::Play(SoundEffect::kDisabled);
        return false;
    }

    const auto ui = model.RowUi(page, row);
    bool changed = false;
    bool playSound = false;

    if (ui == RowUi::Slider || ui == RowUi::SliderSteps) {
        double fraction = 0.0;
        if (!SettingItemTemplate::SliderFractionAt(x, dragging, fraction))
            return false;

        if (ui == RowUi::Slider) {
            const double oldFrac = model.SliderFraction(page, row);
            const double lo = model.SliderMin(page, row);
            const double hi = model.SliderMax(page, row);
            changed =
                model.SetSliderValue(page, row, lo + fraction * (hi - lo));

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
            const int count = model.OptionCount(page, row);
            const double oldFrac = model.SliderFraction(page, row);
            const int oldOption = static_cast<int>(oldFrac * (count - 1) + 0.5);
            const int targetOption = static_cast<int>(fraction * (count - 1) + 0.5);

            changed = count > 1 &&
                      model.SetSelectedOption(page, row, targetOption);
            if (changed && targetOption != oldOption) {
                playSound = true;
            }
        }
    }
    else if (ui == RowUi::Buttons) {
        if (dragging)
            return false;
        const int option =
            SettingItemTemplate::ButtonAt(x, model.OptionCount(page, row));
        if (option < 0)
            return false;
        changed = model.SetSelectedOption(page, row, option);
        if (changed) {
            playSound = true;
        }
    }
    else {
        return false;
    }

    if (changed && playSound)
        SoundEffect::Play(SoundEffect::kCursor);
    return true;
}

bool ConfigMenu::HandlePageCommands() {
  SettingsModel &model = SettingsModel::Get();
  const auto page = settings_page_;
  if (!model.PageEditable(page))
    return false;
  if (CheckAction(Action::SaveSettings)) {
    SoundEffect::Play(SoundEffect::kOpen);
    CommitSettings(true, State::Settings);
    return true;
  }
  if (CheckAction(Action::ApplySettings)) {
    if (model.PendingCount(page) == 0) {
      SoundEffect::Play(SoundEffect::kDisabled);
      return true;
    }
    SoundEffect::Play(SoundEffect::kOpen);
    CommitSettings(false, State::Settings);
    return true;
  }
  if (CheckAction(Action::ResetPage)) {
    model.ResetPage(page);
    SoundEffect::Play(SoundEffect::kCursor);
    return true;
  }
  return false;
}

void ConfigMenu::CommitSettings(bool save, State next) {
  SettingsModel &model = SettingsModel::Get();
  const SettingsApplied applied = model.Apply(settings_page_);
  if (save)
    bd::cvars::Get().Flush();
  REXBD_DEBUG("config {} {}", save ? "saved" : "applied",
              model.PageLabel(settings_page_));
  if (applied.display) {
    after_display_ = next;
    display_saved_ = save;
    Transition(State::ConfirmDisplay);
    return;
  }
  if (next == State::Section)
    FinishLeave();
  else if (next != Current())
    Transition(next);
}

void ConfigMenu::LeaveSettings(int slot) {
  leave_slot_ = slot;
  if (SettingsModel::Get().PendingCount(settings_page_) > 0) {
    Transition(State::ConfirmLeave);
    return;
  }
  FinishLeave();
}

void ConfigMenu::FinishLeave() {
  if (leave_slot_ >= 0)
    Menu(kSectionMenu).SetCursorIndex(leave_slot_);
  leave_slot_ = -1;
  Transition(State::Section);
}

void ConfigMenu::HandleSettings() {
  SettingsModel &model = SettingsModel::Get();
  if (HandlePageCommands())
    return;

  const auto page = settings_page_;
  const int slot = CurrentSettingsList().CursorIndex();

  // Section titles are entries like any other, since the engine bounds the
  // cursor by the entry count alone, so step over one in the direction the
  // cursor was traveling. The pointer stands down, as it does on the keybind
  // screen's spacer band: hover parks wherever the mouse is.
  if (model.SlotToRow(page, slot) < 0) {
    // A pointer parked on a title leaves the cursor there, so the way back out
    // has to be answered before the nudge returns.
    if (CheckAction(Action::Cancel)) {
      LeaveSettings(-1);
      return;
    }
    if (!MenuMouse::Get().MouseHasCursor()) {
      const int slots = static_cast<int>(model.SlotCount(page));
      const int to = last_settings_slot_ <= slot ? slot + 1 : slot - 1;
      if (to >= 0 && to < slots)
        CurrentSettingsList().SetCursorIndex(to);
    }
    return;
  }
  last_settings_slot_ = slot;

  const int cursor = model.SlotToRow(page, slot);

  int dir = 0;
  if (CheckButton(Button::Left))
    dir = -1;
  else if (CheckButton(Button::Right))
    dir = 1;

  const int repeat = HeldStep(cursor);
  if (dir == 0)
    dir = repeat;

  if (dir != 0) {
    if (model.Disabled(page, cursor) && repeat == 0)
      SoundEffect::Play(SoundEffect::kDisabled);

    if (model.Cycle(page, cursor, dir))
      SoundEffect::Play(SoundEffect::kCursor);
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
      SetRowFromPointer(model.SlotToRow(page, drag_row_), x, true);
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
    const int row = model.SlotToRow(page, hitSlot);
    if (row < 0)
      return;

    if (model.RowUi(page, row) == RowUi::Action) {
      if (model.Disabled(page, row)) {
          SoundEffect::Play(SoundEffect::kDisabled);
          return;
      }
      switch (model.RowAction(page, row)) {
      case SettingAction::Keybinds:
        // The cursor starts on the cells of the device the prompts show.
        bind_chip_ = Glyphs::Get().Resolved() == GlyphSet::Keyboard
                         ? 0
                         : kBindPadChip;
        Transition(State::Keybinds);
        break;
      case SettingAction::ResetCheats:
        Transition(State::ConfirmResetCheats);
        break;
      case SettingAction::None:
        break;
      }
      return;
    }

    // A click acts on the control under it and on nothing else, so missing one
    // does nothing at all. A press that reports no pointer is a pad press, and
    // steps the row forward the way Right does.
    if (pointer) {
      if (SetRowFromPointer(row, x, false)) {
        const auto ui = model.RowUi(page, row);
        if (ui == RowUi::Slider || ui == RowUi::SliderSteps)
          drag_row_ = hitSlot;
      }
      return;
    }

    const auto ui = model.RowUi(page, row);
    if (ui == RowUi::Slider || ui == RowUi::SliderSteps) {
        return;
    }

    if (model.Disabled(page, row)) {
        SoundEffect::Play(SoundEffect::kDisabled);
        return;
    }

    if (model.Cycle(page, row, 1))
      SoundEffect::Play(SoundEffect::kOpen);
    return;
  }

  if (CheckAction(Action::Cancel))
    LeaveSettings(-1);
}

int ConfigMenu::FirstBindSlot() const {
  const int count = BindEntry::Count();
  for (int slot = 0; slot < count; ++slot)
    if (BindAt(slot).Bindable())
      return slot;
  return 0;
}

void ConfigMenu::JumpToBindGroup(int group) {
  const int count = BindEntry::Count();
  const int header = BindEntry::GroupSlot(group);
  int row = header;
  while (row < count && !BindAt(row).Bindable())
    ++row;
  if (row >= count)
    return;
  const int lastTop = std::max(count - kKeybindRowsInView, 0);
  // Written before the cursor, so the engine finds the row inside the window
  // and leaves the title at the top.
  AnimeMenu list = Menu(kBindMenu);
  list.SetScrollOffset(static_cast<u16>(std::min(header, lastTop)));
  list.SetCursorIndex(row);
  last_bind_slot_ = row;
  SoundEffect::Play(SoundEffect::kCursor);
}

// The page keys and the first and last item keys all step through the groups.
bool ConfigMenu::HandleBindGroups() {
  const int group = BindEntry::GroupOf(Menu(kBindMenu).CursorIndex());
  const int groups = BindEntry::GroupCount();
  if (CheckAction(Action::FirstItem) || CheckAction(Action::PrevPage)) {
    JumpToBindGroup((group + groups - 1) % groups);
    return true;
  }
  if (CheckAction(Action::LastItem) || CheckAction(Action::NextPage)) {
    JumpToBindGroup((group + 1) % groups);
    return true;
  }
  f32 x = 0.0f, y = 0.0f;
  if (!MenuMouse::Get().MouseHasCursor() || !MenuMouse::CursorInMenuSpace(x, y))
    return false;
  const int jump = ConfigLayout::BindGroupAt(x, y);
  if (jump < 0 || !CheckAction(Action::Confirm))
    return false;
  JumpToBindGroup(jump);
  return true;
}

bool ConfigMenu::SkipBindHeader() {
  const int slot = Menu(kBindMenu).CursorIndex();
  if (BindAt(slot).Bindable())
    return false;

  const int count = BindEntry::Count();
  int dir = slot >= last_bind_slot_ ? 1 : -1;
  // A jump of more than one row is the engine wrapping past an end.
  if (std::abs(slot - last_bind_slot_) > 1)
    dir = -dir;
  int to = last_bind_slot_;
  for (int i = 1; i < count; ++i) {
    const int s = ((slot + dir * i) % count + count) % count;
    if (BindAt(s).Bindable()) {
      to = s;
      break;
    }
  }
  Menu(kBindMenu).SetCursorIndex(to);
  last_bind_slot_ = to;
  return true;
}

void ConfigMenu::HandleKeybinds() {
  AnimeMenu list = Menu(kBindMenu);
  const int step = CheckAction(Action::NavRight)  ? 1
                   : CheckAction(Action::NavLeft) ? -1
                                                  : 0;
  if (step != 0)
    MenuMouse::Get().SetMouseHasCursor(false);
  const bool pointer = MenuMouse::Get().MouseHasCursor();

  int cursor = list.CursorIndex();
  if (BindAt(cursor).Bindable()) {
    last_bind_slot_ = cursor;
  } else if (!pointer && SkipBindHeader()) {
    return;
  }

  if (const BindEntry at = BindAt(cursor); at.Bindable()) {
    bind_chip_ = SettleChip(at, bind_chip_);
    const int next =
        step != 0 ? SelectableChip(at, bind_chip_ + step, step) : -1;
    if (next >= 0) {
      bind_chip_ = next;
      SoundEffect::Play(SoundEffect::kCursor);
    }
  }

  const BindEntry current = BindAt(cursor);

  int hoverRow = -1, hoverChip = -1;
  f32 hoverX = 0.0f;
  if (pointer && list.PointerRowX(hoverRow, hoverX))
    hoverChip = KeybindItemTemplate::ChipAt(hoverX);
  const BindEntry hovered = BindAt(hoverRow);
  const bool hovering = hovered.Bindable() && hoverChip >= 0;
  if (hovering)
    bind_chip_ = hoverChip;

  if (HandleBindGroups())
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
      SoundEffect::Play(SoundEffect::kDisabled);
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
    if (entry.Bindable())
      entry.ClearChip(chip);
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
    const int cursor = Menu(kModMenu).CursorIndex();
    FlipMod(cursor);
    dirty_ = true;
    REXBD_DEBUG("config toggled mod[{}]", cursor);
    return;
  }

  if (CheckAction(Action::DeleteContent) && vfs::VFS::Get().Mods().Count() > 0) {
    delete_index_ = Menu(kModMenu).CursorIndex();
    delete_kind_ = DeleteKind::Mod;
    Transition(State::ConfirmDelete);
    return;
  }

  if (CheckAction(Action::InstallContent)) {
    if (InstallMod()) {
      // The new mod joins the loadout file, which the catalog reads on a
      // reload.
      dirty_ = true;
      ReloadContent();
      Transition(State::ModList);
    }
    return;
  }

  if (CheckAction(Action::Cancel))
    Transition(State::Extras);
}

// The section title before the packs is an entry like any other, since the
// engine bounds the cursor by the entry count alone. The pointer stands down,
// as it does on a settings page.
bool ConfigMenu::SkipContentBreak() {
  const int slot = Menu(kDLCMenu).CursorIndex();
  if (slot != ContentBreakSlot()) {
    last_content_slot_ = slot;
    return false;
  }
  if (MenuMouse::Get().MouseHasCursor())
    return false;
  const int count = static_cast<int>(ContentRowCount());
  int dir = slot >= last_content_slot_ ? 1 : -1;
  // A jump of more than one row is the engine wrapping past an end.
  if (std::abs(slot - last_content_slot_) > 1)
    dir = -dir;
  const int to = ((slot + dir) % count + count) % count;
  Menu(kDLCMenu).SetCursorIndex(to);
  last_content_slot_ = to;
  return true;
}

void ConfigMenu::HandleDLCList() {
  if (CheckAction(Action::Cancel)) {
    Transition(State::Extras);
    return;
  }
  if (SkipContentBreak())
    return;

  const int dlc = ContentSlotDLC(Menu(kDLCMenu).CursorIndex());
  if (CheckAction(Action::ToggleContent) && dlc >= 0) {
    ToggleDLC(dlc);
    RefreshDLCVisuals();
    REXBD_DEBUG("config toggled dlc[{}]", dlc);
    return;
  }

  if (CheckAction(Action::DeleteContent) && dlc >= 0) {
    delete_index_ = dlc;
    delete_kind_ = DeleteKind::DLC;
    Transition(State::ConfirmDelete);
    return;
  }

  if (CheckAction(Action::InstallContent)) {
    if (InstallDLC()) {
      ReloadContent();
      Transition(State::DLCList);
    }
  }
}

void ConfigMenu::HandleLangList() {
#ifdef REBLUE_BUILD_INSTALLER
  if (CheckAction(Action::DeleteContent)) {
    const int cursor = Menu(kLangMenu).CursorIndex();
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
    Transition(State::Extras);
}

void ConfigMenu::HandleLangAdd() {
  if (!ConfirmPopup().Poll())
    return;

  if (!ConfirmPopup().Confirmed()) {
    ConfirmPopup().Kill();
    LanguageJob::Get().ClearSources();
    Transition(State::LangList);
    return;
  }

  ConfirmPopup().Kill();

  std::string detail;
  auto &job = LanguageJob::Get();
  switch (job.AddSources(detail)) {
  case LanguageAddResult::Picked:
    lang_pick_ = 0;
    lang_accept_.assign(job.OfferCount(), false);
    Transition(State::LangPick);
    break;
  case LanguageAddResult::Missing:
    lang_prompt_ = detail;
    Transition(State::LangAdd);
    break;
  case LanguageAddResult::Canceled:
    Transition(State::LangList);
    break;
  case LanguageAddResult::NothingNew:
    lang_notice_ = I18N::Get().Text("menu.language.nothing_new");
    Transition(State::LangNotice);
    break;
  case LanguageAddResult::Failed:
    lang_notice_ = I18N::Get().Fmt("menu.language.failed", detail);
    Transition(State::LangNotice);
    break;
  }
}

void ConfigMenu::HandleLangPick() {
  if (!ConfirmPopup().Poll())
    return;

  const bool yes = ConfirmPopup().Confirmed();
  const bool canceled = ConfirmPopup().Canceled();
  ConfirmPopup().Kill();

  auto &job = LanguageJob::Get();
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
    lang_notice_ = I18N::Get().Text("menu.language.nothing_new");
    Transition(State::LangNotice);
    return;
  }

  std::string detail;
  if (!job.Start(lang_accept_, yes, detail)) {
    lang_notice_ = I18N::Get().Fmt("menu.language.failed", detail);
    Transition(State::LangNotice);
    return;
  }

  Transition(State::LangJob);
}

void ConfigMenu::HandleLangJob() {
  std::string error;
  auto &job = LanguageJob::Get();
  switch (job.Poll(error)) {
  case LanguageJobOutcome::Running:
    if (CheckAction(Action::Cancel) && job.Cancelable())
      job.RequestCancel();
    break;
  case LanguageJobOutcome::Canceled:
    Transition(State::LangList);
    break;
  case LanguageJobOutcome::Failed:
    lang_notice_ = I18N::Get().Fmt("menu.language.failed", error);
    Transition(State::LangNotice);
    break;
  case LanguageJobOutcome::Done:
    ReloadContent();
    Transition(State::LangList);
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
      SoundEffect::Play(SoundEffect::kDisabled);
    } else if (entry.SetChip(capture_chip_, token, &conflict)) {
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
  const int cursor = Menu(kModMenu).CursorIndex();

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
  if (!ConfirmPopup().Poll())
    return;

  const State list = delete_kind_ == DeleteKind::DLC        ? State::DLCList
                     : delete_kind_ == DeleteKind::Language ? State::LangList
                                                            : State::ModList;

  if (!ConfirmPopup().Confirmed()) {
    ConfirmPopup().Kill();
    REXBD_DEBUG("config delete canceled");
    Transition(list);
    return;
  }

  ConfirmPopup().Kill();

  if (delete_kind_ == DeleteKind::Language) {
    if (!LanguageRemovable(delete_index_) ||
        !LanguageJob::Get().Remove(vfs::VFS::Get().Paths().Game(),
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
  ReloadContent();
  Transition(list);
}

void ConfigMenu::HandleConfirmReboot() {
  if (!ConfirmPopup().Poll())
    return;

  const bool confirmed = ConfirmPopup().Confirmed();
  ConfirmPopup().Kill();

  if (confirmed) {
    if (dirty_) {
      SaveAndReload();
      dirty_ = false;
    }
    reboot_accepted_ = true;
    REXBD_DEBUG("config reboot confirmed");
  } else {
    REXBD_DEBUG("config reboot declined");
  }

  Transition(State::Closing);
}

// The engine's popup has two answers, so B is the third, which returns to the
// page and keeps its held values.
void ConfigMenu::HandleConfirmLeave() {
  SettingsModel &model = SettingsModel::Get();
  if (!ConfirmPopup().Poll())
    return;

  const bool save = ConfirmPopup().Confirmed();
  const bool discard = !save && !ConfirmPopup().Canceled() &&
                       ConfirmPopup().SelectedAnswer() == kLeaveDiscardAnswer;
  ConfirmPopup().Kill();

  if (save) {
    CommitSettings(true, State::Section);
  } else if (discard) {
    model.Discard(settings_page_);
    REXBD_DEBUG("config discarded {}", model.PageLabel(settings_page_));
    FinishLeave();
  } else {
    leave_slot_ = -1;
    Transition(State::Settings);
  }
}

void ConfigMenu::HandleConfirmDisplay() {
  SettingsModel &model = SettingsModel::Get();
  const bool timedOut =
      std::chrono::steady_clock::now() >= display_deadline_;
  if (!timedOut && !ConfirmPopup().Poll())
    return;

  const bool keep = !timedOut && ConfirmPopup().Confirmed();
  ConfirmPopup().Kill();

  if (keep) {
    model.KeepDisplay();
    REXBD_DEBUG("config display settings kept");
  } else {
    model.RevertDisplay();
    if (display_saved_)
      bd::cvars::Get().Flush();
    REXBD_DEBUG("config display settings reverted{}",
                timedOut ? " on timeout" : "");
  }
  display_saved_ = false;

  if (after_display_ == State::Section)
    FinishLeave();
  else
    Transition(after_display_);
}

void ConfigMenu::HandleConfirmResetBinds() {
  if (!ConfirmPopup().Poll())
    return;

  const bool confirmed = ConfirmPopup().Confirmed();
  ConfirmPopup().Kill();

  if (confirmed) {
    BindEntry::ResetAll();
    REXBD_DEBUG("config binds reset to defaults");
  } else {
    REXBD_DEBUG("config bind reset declined");
  }

  Transition(State::Keybinds);
}

void ConfigMenu::HandleConfirmResetCheats() {
  if (!ConfirmPopup().Poll())
    return;

  const bool confirmed = ConfirmPopup().Confirmed();
  ConfirmPopup().Kill();

  if (confirmed) {
    SettingsModel::Get().Discard(SettingsPage::Cheats);
    Cheats::Get().ResetAll();
    // Persist like any other save, so a restart does not reload the pre-reset
    // values from reblue.toml.
    bd::cvars::Get().Flush();
    REXBD_DEBUG("config cheats reset to defaults");
  } else {
    REXBD_DEBUG("config cheat reset declined");
  }

  Transition(State::Settings);
}

} // namespace bd::engine
