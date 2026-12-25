/**
 * @file    engine/d2anime/anime_mouse.cpp
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 * @license     BSD 3-Clause - see LICENSE
 */
#include "engine/d2anime/anime_mouse.h"

#include <algorithm>
#include <chrono>
#include <cmath>

#include <rex/ppc/hook.h>
#include <rex/math.h>
#include <rex/ppc/midasm.h>
#include <rex/types.h>
#include <rex/module.h>
#include <rex/hid/input_system.h>

#include "core/cvar_table.h"
#include "engine/battle/battle_camera_task.h"
#include "engine/d2anime/anime_input.h"
#include "engine/d2anime/anime_menu.h"
#include "engine/d2anime/command_select_task.h"
#include "engine/game/game.h"
#include "engine/graphics/field_camera.h"
#include "engine/hud/design_canvas.h"
#include "engine/input/action_state.h"
#include "engine/input/binding_registry.h"
#include "engine/input/input_sources.h"
#include "engine/input/virtual_buttons.h"
#include "engine/iss/iss_event.h"
#include "engine/menus/camp_main_task.h"
#include "engine/script/script_window.h"
#include "engine/settings/settings.h"
#include "engine/sound/sfx.h"
#include "gpu/gpu.h"
#include "platform/platform.h"
#include "reblue_init.h"

REX_IMPORT(__imp__AnimeMenu_setSelectedIndex, MenuSetSelectedIndex,
           u32(u32, u32, u32));
REX_IMPORT(__imp__CommandSelectTask_SetSelection, CmdSelectSetSelection,
           u32(u32, u32, u32));
REX_IMPORT(__imp__AnimeMenu_GetScrollPageCount, MenuScrollPageCount, u32(u32));

namespace bd::engine {

namespace {

// AnimeMenu_setSelectedIndex's scrollMode: pulls the index into the visible
// window, the behavior hover wants.
constexpr u32 kScrollToShow = 1;

// CommandSelectTask_RepositionCursor's mode. Zero slides the cursor sprite to
// the new row, the mode the pad path asks for, so hover matches it.
constexpr u32 kCursorSlide = 0;

// CommandSelectTask pageMode with no row of margin past the cursor.
constexpr u32 kCmdSelectNoMargin = 0;

// Room either side of the ten-pixel track, in design canvas units. The bar is
// too thin to ask a pointer to hit exactly.
constexpr f32 kScrollbarGrabPad = 6.0f;

// Reads both lists through one struct, so arbitration, edge scrolling and the
// deferred apply stay written once.
struct ListState {
  bool focused = false;
  int entries = 0;
  int cursor = 0;
  int rowStep = 0;
};

bool ReadAnimeMenu(const AnimeMenu &menu, ListState &out) {
  if (!menu)
    return false;
  out.focused = menu.HasFocus();
  out.entries = menu.EntryCount();
  out.cursor = menu.CursorIndex();
  out.rowStep = menu.RowMajor() ? int(menu.GridCols()) : 1;
  return true;
}

bool ReadCommandSelect(const CommandSelectTask &task, ListState &out) {
  if (!task)
    return false;
  out.focused = task.HasFocus();
  out.entries = task.EntryCount();
  out.cursor = task.CursorIndex();
  out.rowStep = task.RowStep();
  return true;
}

bool ReadList(u32 va, bool commandSelect, ListState &out) {
  return commandSelect ? ReadCommandSelect(CommandSelectTask(va), out)
                       : ReadAnimeMenu(AnimeMenu(va), out);
}

constexpr InputOwner kOwnerPrecedence[] = {
    InputOwner::Capture,
    InputOwner::Minigame,
    InputOwner::Event,
    InputOwner::MessWin,
    InputOwner::Mechat,
    InputOwner::BattleTarget,
    InputOwner::Encounter,
    InputOwner::Map,
    InputOwner::ConfigBinds,
    InputOwner::ConfigMods,
    InputOwner::ConfigDLC,
    InputOwner::ConfigLanguages,
    InputOwner::Config,
    InputOwner::CampTop,
    InputOwner::Menu,
    InputOwner::ScriptWindow,
    InputOwner::Battle,
};

constexpr OwnerMask kMenuOwners =
    LiveIn(InputOwner::Menu, InputOwner::Encounter, InputOwner::BattleTarget);

struct MechatAim {
  std::chrono::steady_clock::time_point taken;
  f32 yaw = 0.0f;
  f32 pitch = 0.0f;
};
MechatAim g_mechatAim;

// Once per aim tick. Motion from a tick that skips aim, such as a turn, is
// discarded.
void TakeMechatAim(bool aiming) {
  const auto now = std::chrono::steady_clock::now();
  const bool stale = now - g_mechatAim.taken > kStaleLook;
  g_mechatAim.taken = now;
  const rex::PointerDelta motion = REX_INPUT()->TakeMotion();
  g_mechatAim.yaw = 0.0f;
  g_mechatAim.pitch = 0.0f;
  const MenuMouse &mouse = MenuMouse::Get();
  if (!aiming || stale || mouse.Owner() != InputOwner::Mechat ||
      !mouse.LookActive())
    return;
  const LookGain gain = MouseLookGain();
  g_mechatAim.yaw = motion.dx * gain.yaw;
  g_mechatAim.pitch = motion.dy * gain.pitch;
}

} // namespace

InputOwner MenuMouse::Owner() const {
  return owner_.load(std::memory_order_relaxed);
}

void MenuMouse::PublishOwner(OwnerMask marked) {
  OwnerMask live = marked;
  if (IssEvent::AnyPlaying())
    live |= OwnerBit(InputOwner::Event);
  if (CampMainTask::Get().TopMenu().IsVisible())
    live |= OwnerBit(InputOwner::CampTop);
  if (Game::Get().BattleCameraTask())
    live |= OwnerBit(InputOwner::Battle);

  InputOwner owner = InputOwner::Field;
  for (const InputOwner candidate : kOwnerPrecedence) {
    if (live & OwnerBit(candidate)) {
      owner = candidate;
      break;
    }
  }
  owner_.store(owner, std::memory_order_relaxed);
  menuOwnsInput_.store((marked & kMenuOwners) != 0, std::memory_order_relaxed);
}

bool MenuMouse::MenuOwnsInput() const {
  return menuOwnsInput_.load(std::memory_order_relaxed);
}

bool MenuMouse::LookActive() const {
  return InputSources::Get().MouseEnabled() && !MenuOwnsInput() &&
         !HostPointerClaim::Held();
}

void MenuMouse::UpdateMouseLook() { platform::SetLookActive(LookActive()); }

MenuMouse &MenuMouse::Get() {
  static MenuMouse s;
  return s;
}

void MenuMouse::Reset() {
  rowFilter_ = nullptr;
  owned_ = 0;
  owner_.store(InputOwner::Field);
  menuOwnsInput_.store(false);
  mouseHasCursor_ = false;
  wheel_ = 0;
  focusedMenu_ = AnimeMenu();
  focusedSelect_ = CommandSelectTask();
  pendingMenu_ = AnimeMenu();
  movedMenu_ = AnimeMenu();
  pendingIndex_ = -1;
  pendingSelect_ = CommandSelectTask();
  pendingSelectIndex_ = -1;
  edgeList_ = Task();
  edgeSelect_ = false;
  edgeDir_ = 0;
  edgeFrames_ = 0;
  dragList_ = Task();
  dragGrab_ = 0.0f;
  buttonWasDown_ = false;
  clickSpent_ = false;
  wheelGuard_ = false;
  wheelGuardX_ = 0.0f;
  wheelGuardY_ = 0.0f;
}

bool MenuMouse::MouseHasCursor() const {
  return mouseHasCursor_ && InputSources::Get().MouseEnabled();
}

bool MenuMouse::PointerActive() const { return MouseHasCursor(); }

bool MenuMouse::Claim(InputOwner owner, bool padMoved) {
  MarkInputOwned(owner);
  if (padMoved) {
    mouseHasCursor_ = false;
    return false;
  }
  return PointerActive();
}

void MenuMouse::PlayCursorMove() const {
  if (bd::cvars::Get().mouse_cursor_sfx.Get())
    SoundEffect::Play(SoundEffect::kCursor);
}

bool MenuMouse::CursorInMenuSpace(f32 &x, f32 &y) {
  const auto pointer = REX_INPUT()->GetPointer();
  if (!pointer.has_position)
    return false;
  const f32 wx = pointer.x;
  const f32 wy = pointer.y;

  const f32 winW = f32(pointer.window_width);
  const f32 winH = f32(pointer.window_height);
  if (winW <= 0.0f || winH <= 0.0f)
    return false;

  // The window is not the picture. Present blits the composite into the
  // aspect-fit rect of Output::RenderAspect and leaves bars around it, so a
  // pointer has to come back through the same rect the picture went out
  // through. Identical at 16:9, where the fit is the whole window.
  u32 fitW = u32(winW);
  u32 fitH = u32(winH);
  i32 offX = 0;
  i32 offY = 0;
  bd::gpu::Output::ComputeFit(u32(winW), u32(winH),
                                   bd::gpu::Output::RenderAspect(), fitW, fitH,
                                   offX, offY);
  if (!fitW || !fitH)
    return false;

  x = (wx - f32(offX)) * bd::gpu::kDesignCanvasWidth / f32(fitW);
  y = (wy - f32(offY)) * bd::gpu::kDesignCanvasHeight / f32(fitH);

  // DesignCanvas scales every 2D draw about the canvas center to reach a render
  // rect of another ratio, so undo that scale to return to the coordinates the
  // menu was authored in. Both scales are 1 at 16:9.
  const f32 scaleX = DesignCanvas::ScaleX();
  const f32 scaleY = DesignCanvas::ScaleY();
  if (scaleX <= 0.0f || scaleY <= 0.0f)
    return false;
  constexpr f32 kCenterX = bd::gpu::kDesignCanvasWidth * 0.5f;
  constexpr f32 kCenterY = bd::gpu::kDesignCanvasHeight * 0.5f;
  x = kCenterX + (x - kCenterX) / scaleX;
  y = kCenterY + (y - kCenterY) / scaleY;
  return true;
}

int MenuMouse::TakeWheelDetents() {
  const int detents = wheel_;
  wheel_ = 0;
  return detents;
}

void MenuMouse::Observe(u32 menuVA) {
  AnimeMenu menu(menuVA);
  if (!menu)
    return;

  // Hover follows the pad. Whichever menu the engine would hand a D-pad press
  // to is the one a pointer is allowed to move, so the two can never disagree
  // about which list is live.
  if (!menu.HasFocus())
    return;

  // Cancel context is the same question, and AnimeMenu_CheckCancelInput at
  // 0x8217F248 already answers it: it takes a B press only from a menu passing
  // exactly this test. A frame with no focused menu is a frame where nothing
  // can consume a cancel, so escape belongs to the field. Set before the
  // remaining gates, which are about the pointer rather than about the menu.
  MarkInputOwned(InputOwner::Menu);
  focusedMenu_ = menu;

  // Above the hit test, not below it: edge scrolling runs off a pointer parked
  // clear of the rows and would otherwise never see the pad take the cursor.
  if (menu.InputBits() != 0 && !InputActions::Get().Forced()) {
    mouseHasCursor_ = false;
    return;
  }

  if (!PointerActive())
    return;

  f32 x = 0.0f;
  f32 y = 0.0f;
  if (!CursorInMenuSpace(x, y))
    return;

  AnimeMenu::Cell cell{};
  if (!menu.CellAt(x, y, cell) || !RowSelectable(menuVA, cell.index))
    return;

  if (cell.index == menu.CursorIndex())
    return;

  pendingMenu_ = menu;
  pendingIndex_ = cell.index;
}

// The same sequence against CommandSelectTask.
void MenuMouse::ObserveCommandSelect(u32 taskVA) {
  CommandSelectTask task(taskVA);
  if (!task || !task.HasFocus())
    return;

  MarkInputOwned(InputOwner::Menu);
  focusedSelect_ = task;

  if ((task.InputBits() & kCmdSelectDirectionBits) != 0 &&
      !InputActions::Get().Forced()) {
    mouseHasCursor_ = false;
    return;
  }

  if (!PointerActive())
    return;

  f32 x = 0.0f;
  f32 y = 0.0f;
  if (!CursorInMenuSpace(x, y))
    return;

  int index = -1;
  if (!task.CellAt(x, y, index))
    return;
  if (index == task.CursorIndex())
    return;

  pendingSelect_ = task;
  pendingSelectIndex_ = index;
}

// Holding the pointer past either end of a list walks it a row at a time, which
// is how entries outside the scroll window are reached without a pad. A row is
// the right step because it is what moves the window, and both setters scroll
// the window to follow, so the two are never tracked apart.
void MenuMouse::EdgeScroll(u32 va, bool commandSelect) {
  int dir = 0;
  ListState list{};
  if (va && PointerActive() && ReadList(va, commandSelect, list) &&
      list.focused) {
    if (commandSelect) {
      dir = CommandSelectTask(va).RowEdgeDirection();
    } else {
      AnimeMenu menu(va);
      dir = menu ? menu.RowEdgeDirection() : 0;
    }
  }

  // A change of focused list restarts the hold, so one that comes up under an
  // already-parked pointer does not inherit the previous one's repeat.
  if (dir != edgeDir_ || !edgeList_.Is(va) || commandSelect != edgeSelect_) {
    edgeDir_ = dir;
    edgeList_ = Task(va);
    edgeSelect_ = commandSelect;
    edgeFrames_ = 0;
  } else if (dir != 0) {
    ++edgeFrames_;
  }
  if (dir == 0)
    return;

  // The first tick in the band steps once so a flick past the edge still moves
  // a row, then the hold waits before it starts repeating.
  if (edgeFrames_ != 0) {
    if (edgeFrames_ < kEdgeScrollDelay)
      return;
    if ((edgeFrames_ - kEdgeScrollDelay) % kEdgeScrollInterval != 0)
      return;
  }

  if (list.entries <= 0 || list.rowStep <= 0)
    return;

  int next = list.cursor + dir * list.rowStep;
  if (next < 0)
    next = 0;
  else if (next >= list.entries)
    next = list.entries - 1;
  // Past anything the list refuses to select, so a section title is stepped
  // over rather than stopped on.
  while (next >= 0 && next < list.entries && !RowSelectable(va, next))
    next += dir * list.rowStep;
  if (next < 0 || next >= list.entries || next == list.cursor)
    return;

  Apply(va, next, commandSelect);
}

void MenuMouse::WheelScroll(u32 va, int detents, bool commandSelect) {
  ListState list{};
  if (!ReadList(va, commandSelect, list) || !list.focused)
    return;
  if (list.entries <= 0 || list.rowStep <= 0)
    return;

  // Wheel up walks toward the top of the list, one row per detent, stepping
  // past anything the list refuses to select. A step that runs off either end
  // stops there rather than wrapping.
  const int dir = detents > 0 ? -1 : 1;
  int next = list.cursor;
  for (int n = detents < 0 ? -detents : detents; n > 0; --n) {
    int step = next + dir * list.rowStep;
    while (step >= 0 && step < list.entries && !RowSelectable(va, step))
      step += dir * list.rowStep;
    if (step < 0 || step >= list.entries)
      break;
    next = step;
  }
  if (next == list.cursor)
    return;

  ArmWheelGuard();
  Apply(va, next, commandSelect);
}

bool MenuMouse::Clicked() const {
  if (clickSpent_ || DraggingScrollbar() || HostPointerClaim::Held() ||
      !PointerActive())
    return false;
  const InputActions &actions = InputActions::Get();
  return actions.Pressed(Action::Confirm) && !actions.Forced() &&
         REX_INPUT()->IsButtonDown(rex::MouseButton::kLeft);
}

void MenuMouse::SpendClick() {
  clickSpent_ = true;
  InputActions::Get().Swallow(Action::Confirm);
}

void MenuMouse::Select(const AnimeMenu &menu, int index) {
  Apply(menu.Address(), index, false);
}

void MenuMouse::ArmWheelGuard() {
  mouseHasCursor_ = false;
  const auto pointer = REX_INPUT()->GetPointer();
  wheelGuard_ = pointer.has_position;
  wheelGuardX_ = pointer.x;
  wheelGuardY_ = pointer.y;
}

int MenuMouse::SelectableNear(u32 va, int index, int lo, int hi) const {
  if (index < lo || index >= hi)
    return -1;
  if (RowSelectable(va, index))
    return index;
  for (int step = 1; step < hi - lo; ++step) {
    if (index + step < hi && RowSelectable(va, index + step))
      return index + step;
    if (index - step >= lo && RowSelectable(va, index - step))
      return index - step;
  }
  return -1;
}

// The confirm button, read off the physical mouse rather than off the pad: the
// engine samples its own state inside bdInputSystemUpdate, below this, so a pad
// read here would trail the press by a tick and the engine would act on the
// click before the drag had claimed it.
void MenuMouse::ScrollbarDrag(u32 va) {
  const bool down =
      InputSources::Get().MouseEnabled() &&
      REX_INPUT()->IsButtonDown(rex::MouseButton::kLeft) &&
      !HostPointerClaim::Held();
  const bool pressed = down && !buttonWasDown_;
  buttonWasDown_ = down;
  if (!down) {
    dragList_.Reset();
    return;
  }

  // Only the press takes the bar. A button already held belongs to whatever it
  // was pressed on, so sweeping a slider across the screen cannot pick the bar
  // up on the way past.
  const u32 target = dragList_ ? dragList_.Address() : (pressed ? va : 0);
  if (!target)
    return;

  AnimeMenu menu(target);
  if (!menu || !menu.HasFocus() || !menu.IsVisible()) {
    dragList_.Reset();
    return;
  }

  const int pages = int(MenuScrollPageCount(target));
  AnimeMenu::Scrollbar bar{};
  if (!menu.ScrollbarAt(pages, bar)) {
    dragList_.Reset();
    return;
  }

  f32 x = 0.0f;
  f32 y = 0.0f;
  if (!CursorInMenuSpace(x, y))
    return;
  const f32 along = bar.vertical ? y : x;

  if (!dragList_) {
    if (!PointerActive())
      return;
    if (x < bar.x - kScrollbarGrabPad ||
        x > bar.x + bar.w + kScrollbarGrabPad ||
        y < bar.y - kScrollbarGrabPad ||
        y > bar.y + bar.h + kScrollbarGrabPad)
      return;
    // A press on the thumb keeps its grip on it, one on the bare track takes
    // the thumb by the middle, so the list jumps to where it was pointed and
    // the drag carries on from there.
    const bool onThumb = along >= bar.thumbStart &&
                         along <= bar.thumbStart + bar.thumbLen;
    dragGrab_ = onThumb ? along - bar.thumbStart : bar.thumbLen * 0.5f;
    dragList_ = Task(target);
  }

  const f32 travel = bar.trackLen - bar.thumbLen;
  if (travel <= 0.0f)
    return;
  const f32 reach =
      rex::saturate((along - dragGrab_ - bar.trackStart) / travel);
  ApplyScroll(target, int(std::lround(reach * f32(pages - 1))));
}

// The window moves and the cursor moves with it, holding the row and the lane
// it was on. A cursor left outside the window is pulled back into view by
// AnimeMenu_UpdateScrollOffset on the same tick, which would undo the drag.
void MenuMouse::ApplyScroll(u32 va, int offset) {
  AnimeMenu menu(va);
  if (!menu)
    return;
  const int current = int(menu.ScrollOffset());
  if (offset == current)
    return;

  // One scroll step is a whole row of the grid, and the window is however many
  // of those rows fit, which is the same split AnimeMenu_setSelectedIndex makes
  // off the orientation.
  const int rowLen = menu.RowLength();
  const int window = menu.WindowRows();
  const int entries = menu.EntryCount();
  if (rowLen <= 0 || window <= 0 || entries <= 0)
    return;

  const int lo = offset * rowLen;
  const int hi = std::min((offset + window) * rowLen, entries);
  if (hi <= lo)
    return;

  const int cursor = menu.CursorIndex();
  const int row = std::clamp(cursor / rowLen - current, 0, window - 1);
  const int wanted =
      std::min((offset + row) * rowLen + cursor % rowLen, hi - 1);
  const int index = SelectableNear(va, wanted, lo, hi);
  if (index < 0)
    return;

  // Written before the cursor, so AnimeMenu_setSelectedIndex finds the index
  // already inside the window and leaves the offset exactly where the pointer
  // put it rather than scrolling the least it can to reach the row.
  menu.SetScrollOffset(u16(offset));
  MenuSetSelectedIndex(va, u32(index), kScrollToShow);
  movedMenu_ = menu;
  PlayCursorMove();
}

void MenuMouse::Apply(u32 va, int index, bool commandSelect) {
  // Revalidate rather than trusting a VA recorded a frame ago. The list may
  // have been torn down since, and a reused address must not be driven by a
  // stale observation.
  ListState list{};
  if (!ReadList(va, commandSelect, list) || !list.focused ||
      index >= list.entries || index == list.cursor)
    return;

  if (commandSelect) {
    CmdSelectSetSelection(va, u32(index), kCursorSlide);
  } else {
    MenuSetSelectedIndex(va, u32(index), kScrollToShow);
    movedMenu_ = AnimeMenu(va);
  }
  PlayCursorMove();
}

void MenuMouse::BeginFrame() {
  auto &hid = *REX_INPUT();
  clickSpent_ = false;
  PublishOwner(owned_);
  owned_ = 0;
  movedMenu_.Reset();

  const AnimeMenu focusedMenu = focusedMenu_;
  const CommandSelectTask focusedSelect = focusedSelect_;
  focusedMenu_.Reset();
  focusedSelect_.Reset();

  // Once a frame, not once per drawn menu. MovedSince clears the flag as it
  // reads it, so calling it from Observe meant the first menu drawn ate the
  // motion and every menu after it saw a still mouse. Drained either way: a
  // reblue ImGui surface takes the pointer outright, and motion aimed at its
  // window is not aimed at whatever engine list sits behind it.
  const bool mouse = InputSources::Get().MouseEnabled();
  if (!mouse)
    mouseHasCursor_ = false;
  if (hid.TakePointerMoved() && mouse &&
      !HostPointerClaim::Held()) {
    // While the wheel guard stands, only a deliberate move reclaims the
    // cursor for hover, the pixel of drift a wheel spin causes does not.
    constexpr f32 kWheelReclaimPx = 12.0f;
    const auto pointer = hid.GetPointer();
    const f32 x = pointer.x;
    const f32 y = pointer.y;
    const bool parked = wheelGuard_ && pointer.has_position &&
                        (x - wheelGuardX_) * (x - wheelGuardX_) +
                                (y - wheelGuardY_) * (y - wheelGuardY_) <
                            kWheelReclaimPx * kWheelReclaimPx;
    if (!parked) {
      wheelGuard_ = false;
      mouseHasCursor_ = true;
    }
  }

  // Overwritten, not accumulated: a spin made while nothing reads the wheel
  // belongs to that frame, not to whatever screen opens next.
  wheel_ = hid.TakeWheel();
  if (!mouse)
    wheel_ = 0;

  // A held bar owns the pointer outright. Hover, the edge bands and the wheel
  // all walk the cursor to where the pointer is, and a bar is dragged past
  // those rows rather than to them.
  ScrollbarDrag(focusedMenu.Address());
  if (DraggingScrollbar()) {
    pendingMenu_.Reset();
    pendingIndex_ = -1;
    pendingSelect_.Reset();
    pendingSelectIndex_ = -1;
    wheel_ = 0;
    return;
  }

  // A command select covers whatever list is behind it, so it takes the
  // pointer whenever both are live.
  if (!bd::cvars::Get().mouse_edge_scroll.Get())
    EdgeScroll(0, false);
  else if (focusedSelect)
    EdgeScroll(focusedSelect.Address(), true);
  else
    EdgeScroll(focusedMenu.Address(), false);

  // A spin walks the focused list directly. With none focused the detents
  // stay banked for the area map's zoom. A wheel bound to a live action
  // steps through that bind, so walking here as well would double it.
  if (wheel_ != 0 && (focusedSelect || focusedMenu)) {
    if (Bindings::Get().WheelBound(OwnerBit(Owner()))) {
      TakeWheelDetents();
    } else if (focusedSelect) {
      WheelScroll(focusedSelect.Address(), TakeWheelDetents(), true);
      pendingSelect_.Reset();
      pendingSelectIndex_ = -1;
    } else {
      WheelScroll(focusedMenu.Address(), TakeWheelDetents(), false);
    }
    pendingMenu_.Reset();
    pendingIndex_ = -1;
  }

  const AnimeMenu menu = pendingMenu_;
  const int menuIndex = pendingIndex_;
  const CommandSelectTask select = pendingSelect_;
  const int selectIndex = pendingSelectIndex_;
  pendingMenu_.Reset();
  pendingIndex_ = -1;
  pendingSelect_.Reset();
  pendingSelectIndex_ = -1;

  if (select && selectIndex >= 0)
    Apply(select.Address(), selectIndex, true);
  else if (menu && menuIndex >= 0)
    Apply(menu.Address(), menuIndex, false);
}

} // namespace bd::engine

// Update, not Draw. Draw reaches a menu only through its owning D2AnimeTask,
// which draws nothing while its visible flag at +0x68 is clear, and a screen
// may keep a menu purely as a selection model on a task it never shows.
//
// Update calls AnimeMenu_BuildInputBitmask and AnimeMenu_CursorMoveUpdate, so
// any menu the pad can move reaches here every frame, which is exactly the set
// a pointer should move too. Running after the original leaves inputBits and
// cursorIndex showing what the pad just did.
REX_DETOUR(AnimeMenu_Update, void, (u32 menu)) {
  original(menu);
  bd::engine::MenuMouse::Get().Observe(menu);
}

// A vertical-only menu's host walks its columns and pages itself, so the engine
// is handed Up and Down alone. The bits go back afterward for Observe, which
// reads them to tell a pad press from the pointer.
REX_DETOUR(AnimeMenu_CursorMoveUpdate, void, (u32 menu)) {
  using bd::engine::MenuInput;
  bd::engine::AnimeMenu m(menu);
  if (!m.IsVerticalOnly()) {
    original(menu);
    return;
  }
  const u8 bits = m.InputBits();
  m.SetInputBits(bits & u8(u8(MenuInput::Up) | u8(MenuInput::Down)));
  original(menu);
  m.SetInputBits(bits);
}

REX_DETOUR(CommandSelectTask__Update, void, (u32 task)) {
  original(task);
  bd::engine::MenuMouse::Get().ObserveCommandSelect(task);
}

// CommandSelectTask_RecalcCursorGrid keeps a row of margin past the cursor
// every frame while pageMode is set. Under a motionless pointer that margin
// scrolls the list a row a frame. While the mouse holds the cursor, the window
// moves only to keep the cursor on it. pageMode stays set in memory for the
// draw path.
REX_MIDASM_HOOK(CommandSelectTaskPageModeHook, (PPCRegister & r11)) {
  if (bd::engine::MenuMouse::Get().MouseHasCursor())
    r11.u64 = bd::engine::kCmdSelectNoMargin;
}
REX_MIDASM_AT(CommandSelectTaskPageModeHook, kCommandSelectTaskPageModeHook,
              after, r11);

REX_MIDASM_HOOK(bdMinigamePauseCheckHook, ()) {
  bd::engine::MenuMouse::Get().MarkInputOwned(
      bd::engine::InputOwner::Minigame);
}
REX_MIDASM_AT(bdMinigamePauseCheckHook, kbdMinigamePauseCheckHook_1, before);
REX_MIDASM_AT(bdMinigamePauseCheckHook, kbdMinigamePauseCheckHook_2, before);
REX_MIDASM_AT(bdMinigamePauseCheckHook, kbdMinigamePauseCheckHook_3, before);
REX_MIDASM_AT(bdMinigamePauseCheckHook, kbdMinigamePauseCheckHook_4, before);
REX_MIDASM_AT(bdMinigamePauseCheckHook, kbdMinigamePauseCheckHook_5, before);
REX_MIDASM_AT(bdMinigamePauseCheckHook, kbdMinigamePauseCheckHook_6, before);
REX_MIDASM_AT(bdMinigamePauseCheckHook, kbdMinigamePauseCheckHook_7, before);
REX_MIDASM_AT(bdMinigamePauseCheckHook, kbdMinigamePauseCheckHook_8, before);

REX_MIDASM_HOOK(bdMechatPlayerUpdateHook, ()) {
  bd::engine::MenuMouse::Get().MarkInputOwned(bd::engine::InputOwner::Mechat);
}
REX_MIDASM_AT(bdMechatPlayerUpdateHook, kbdMechatPlayerUpdateHook, before);

// r11 holds the turning flag of mgMS::PlayerActionUnit, set while a turn runs
// and the aim is skipped.
REX_MIDASM_HOOK(bdMechatAimTakeHook, (u32 value)) {
  bd::engine::TakeMechatAim(value == 0);
}
REX_MIDASM_AT(bdMechatAimTakeHook, kbdMechatAimTakeHook, before, r11);

// f12 and f13 hold this tick's yaw and pitch turn from the stick, before they
// are added to the angles and the pitch is clamped. Stick right and stick up
// each give a negative turn here, and the mouse follows the same signs.
REX_MIDASM_HOOK(bdMechatAimHook, (PPCRegister & f12, PPCRegister & f13)) {
  auto &aim = bd::engine::g_mechatAim;
  f12.f64 += aim.yaw;
  f13.f64 += aim.pitch;
  aim.yaw = 0.0f;
  aim.pitch = 0.0f;
}
REX_MIDASM_AT(bdMechatAimHook, kbdMechatAimHook, before, f12, f13);

REX_MIDASM_HOOK(bdScriptWindowStateHook, (u32 windowState)) {
  using bd::engine::ScriptWindowState;
  const auto value = static_cast<ScriptWindowState>(windowState);
  if (value == ScriptWindowState::Shown ||
      value == ScriptWindowState::Confirmed)
    bd::engine::MenuMouse::Get().MarkInputOwned(
        bd::engine::InputOwner::ScriptWindow);
}
REX_MIDASM_AT(bdScriptWindowStateHook, kbdScriptWindowStateHook, before, r11);

REX_MIDASM_HOOK(bdMessWinUpdateHook, ()) {
  bd::engine::MenuMouse::Get().MarkInputOwned(bd::engine::InputOwner::MessWin);
}
REX_MIDASM_AT(bdMessWinUpdateHook, kbdMessWinUpdateHook, before);

REX_MIDASM_HOOK(bdDebugMenuUpdateHook, ()) {
  bd::engine::MenuMouse::Get().MarkInputOwned(bd::engine::InputOwner::Menu);
}
REX_MIDASM_AT(bdDebugMenuUpdateHook, kbdDebugMenuUpdateHook_1, before);
REX_MIDASM_AT(bdDebugMenuUpdateHook, kbdDebugMenuUpdateHook_2, before);
REX_MIDASM_AT(bdDebugMenuUpdateHook, kbdDebugMenuUpdateHook_3, before);
REX_MIDASM_AT(bdDebugMenuUpdateHook, kbdDebugMenuUpdateHook_4, before);
REX_MIDASM_AT(bdDebugMenuUpdateHook, kbdDebugMenuUpdateHook_5, before);
REX_MIDASM_AT(bdDebugMenuUpdateHook, kbdDebugMenuUpdateHook_6, before);
REX_MIDASM_AT(bdDebugMenuUpdateHook, kbdDebugMenuUpdateHook_7, before);
REX_MIDASM_AT(bdDebugMenuUpdateHook, kbdDebugMenuUpdateHook_8, before);
REX_MIDASM_AT(bdDebugMenuUpdateHook, kbdDebugMenuUpdateHook_9, before);
REX_MIDASM_AT(bdDebugMenuUpdateHook, kbdDebugMenuUpdateHook_10, before);
REX_MIDASM_AT(bdDebugMenuUpdateHook, kbdDebugMenuUpdateHook_11, before);
REX_MIDASM_AT(bdDebugMenuUpdateHook, kbdDebugMenuUpdateHook_12, before);
REX_MIDASM_AT(bdDebugMenuUpdateHook, kbdDebugMenuUpdateHook_13, before);
REX_MIDASM_AT(bdDebugMenuUpdateHook, kbdDebugMenuUpdateHook_14, before);
REX_MIDASM_AT(bdDebugMenuUpdateHook, kbdDebugMenuUpdateHook_15, before);
REX_MIDASM_AT(bdDebugMenuUpdateHook, kbdDebugMenuUpdateHook_16, before);
REX_MIDASM_AT(bdDebugMenuUpdateHook, kbdDebugMenuUpdateHook_17, before);
REX_MIDASM_AT(bdDebugMenuUpdateHook, kbdDebugMenuUpdateHook_18, before);
REX_MIDASM_AT(bdDebugMenuUpdateHook, kbdDebugMenuUpdateHook_19, before);
REX_MIDASM_AT(bdDebugMenuUpdateHook, kbdDebugMenuUpdateHook_20, before);
REX_MIDASM_AT(bdDebugMenuUpdateHook, kbdDebugMenuUpdateHook_21, before);
REX_MIDASM_AT(bdDebugMenuUpdateHook, kbdDebugMenuUpdateHook_22, before);
REX_MIDASM_AT(bdDebugMenuUpdateHook, kbdDebugMenuUpdateHook_23, before);
REX_MIDASM_AT(bdDebugMenuUpdateHook, kbdDebugMenuUpdateHook_24, before);
REX_MIDASM_AT(bdDebugMenuUpdateHook, kbdDebugMenuUpdateHook_25, before);

REX_MIDASM_HOOK(bdSequenceDebugSelectHook, (PPCRegister & r3)) {
  if (!r3.u32 && bd::engine::CheckAction(bd::engine::Action::Confirm))
    r3.u64 = 1;
}
REX_MIDASM_AT(bdSequenceDebugSelectHook, kbdSequenceDebugSelectHook, before,
              r3);
