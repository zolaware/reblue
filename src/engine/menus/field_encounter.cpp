/**
 * @file    engine/menus/field_encounter.cpp
 * @brief   Point at the enemies you mean in the field encounter menu.
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 * @license     BSD 3-Clause - see LICENSE
 */
#include <algorithm>
#include <cmath>

#include <rex/ppc/hook.h>
#include <rex/types.h>
#include <rex/utility.h>

#include "engine/d2anime/anime_input.h"
#include "engine/d2anime/anime_mouse.h"
#include "engine/d2anime/cursor_task.h"
#include "engine/graphics/frame_clock.h"
#include "engine/input/input_sources.h"
#include "engine/menus/field_encounter_menu.h"
#include "engine/settings/settings.h"
#include "reblue_init.h"

namespace bd::engine {

namespace {

// The same four inputs bdFieldEncounterMenuHandleList polls first out of its
// own frame.
bool PadMovedCursor() {
  return CheckButton(Button::Up) || CheckButton(Button::Down) ||
         CheckButton(Button::LSUp) || CheckButton(Button::LSDown);
}

// Runs ahead of the engine's own input read, so a click in the same frame
// confirms the row the pointer had just moved to.
void MoveCursor(FieldEncounterMenu menu, int to) {
  menu.SetCursor(u32(to));
  MenuMouse::Get().PlayCursorMove();
}

bool CrossStates(FieldEncounterMenu menu, FieldEncounterState to, int &cursor) {
  using State = FieldEncounterState;
  const State from = menu.State();
  if (from == to)
    return true;
  if (!menu.StateSettled() || (from != State::EnemyList && from != State::FieldSkills) ||
      (to != State::EnemyList && to != State::FieldSkills))
    return false;
  if (cursor < 0)
    cursor = to == State::EnemyList ? int(menu.EnemyRows()) : 0;
  menu.SetState(to);
  return true;
}

void SpinCursor(FieldEncounterMenu menu, int cursor, int last, int detents) {
  int next = std::clamp(cursor - detents, 0, last);
  if (next == cursor) {
    next = -1;
    const FieldEncounterState to = detents < 0
                                       ? FieldEncounterState::FieldSkills
                                       : FieldEncounterState::EnemyList;
    if (to == menu.State() || !CrossStates(menu, to, next))
      return;
  }
  MenuMouse::Get().ArmWheelGuard();
  MoveCursor(menu, next);
}

void DriveEncounterMouse(FieldEncounterMenu menu) {
  auto &mm = MenuMouse::Get();

  // Reaching here at all means the encounter menu is up: escape and
  // right-click have to read as cancel, the arrow keys have to reach the
  // pad, and mouse look has to stand down so there is a pointer at all.
  mm.MarkInputOwned(InputOwner::Encounter);

  if (!menu)
    return;
  if (!InputSources::Get().MouseEnabled())
    return;

  if (PadMovedCursor()) {
    mm.SetMouseHasCursor(false);
    return;
  }

  const int cursor = int(menu.Cursor());
  const int last = menu.LastCursor();
  if (last < 0)
    return;

  if (const int detents = mm.TakeWheelDetents()) {
    SpinCursor(menu, cursor, last, detents);
    return;
  }

  if (!mm.MouseHasCursor())
    return;
  f32 x = 0.0f;
  f32 y = 0.0f;
  if (!MenuMouse::CursorInMenuSpace(x, y))
    return;
  FieldEncounterState hitState = FieldEncounterState::EnemyList;
  int hit = menu.CursorAt(x, y, hitState);
  if (hit < 0)
    return;
  if (hitState == menu.State()) {
    if (hit != cursor)
      MoveCursor(menu, hit);
    return;
  }

  // Hover stays in the current section. A click on the other section switches
  // to it and is spent to prevent the engine reading it as a confirm on the
  // frame the state changes.
  if (!mm.Clicked() || !CrossStates(menu, hitState, hit))
    return;
  mm.SpendClick();
  MoveCursor(menu, hit);
}

// Every enemy starts in the fight. The engine opens with none selected, which
// the fight row already treats as all of them, so this changes what the panel
// shows and what a deselect starts from.
void SelectAllRows(FieldEncounterMenu menu) {
  const u32 rows = menu.EnemyRows();
  u32 selected = 0;
  for (FieldEncounterRow row : menu.Rows()) {
    if (selected >= rows)
      break;
    row.SetSelected(true);
    row.SetState(selected == 0 ? RowState::kSelectedCursor
                               : RowState::kSelected);
    ++selected;
  }
  menu.SetSelectedCount(selected);
}

// Where the selection arrow's counter wraps to zero, its bob back at zero too.
constexpr u32 kArrowWrap = 36;

// Where the values the last Update stepped began that tick.
FieldEncounterMotion g_motionStart;
u64 g_motionTick = ~0ull;

// Update restarts a scroll at 0 and the flash at 1, then steps them in the same
// tick, so a restart shows only in the value it left.
void RecordMotion(FieldEncounterMotion before,
                  const FieldEncounterMotion &after) {
  if (after.scroll < 1.0f)
    before.scroll = 0.0f;
  if (after.itemScroll < 1.0f)
    before.itemScroll = 0.0f;
  if (after.flash > 0.0f && after.flash >= before.flash)
    before.flash = 1.0f;
  g_motionStart = before;
  g_motionTick = TickCount();
}

FieldEncounterMotion LerpMotion(const FieldEncounterMotion &from,
                                const FieldEncounterMotion &to, f32 alpha) {
  return {.slide = std::lerp(from.slide, to.slide, alpha),
          .scroll = std::lerp(from.scroll, to.scroll, alpha),
          .itemScroll = std::lerp(from.itemScroll, to.itemScroll, alpha),
          .flash = std::lerp(from.flash, to.flash, alpha)};
}

} // namespace

} // namespace bd::engine

REX_DETOUR(bdFieldEncounterMenuUpdate, u32, (u32 menuVA)) {
  const bd::engine::FieldEncounterMenu menu(menuVA);
  bd::engine::DriveEncounterMouse(menu);
  const bd::engine::FieldEncounterMotion before = menu.Motion();
  const u32 closed = original(menuVA);
  if (!closed)
    bd::engine::RecordMotion(before, menu.Motion());
  return closed;
}

// The menu's one-shot open. It builds the row list, so there is nothing to
// select until it has returned.
REX_DETOUR(bdFieldEncounterMenuOpen, u32, (u32 menuVA, u32 position)) {
  const bd::engine::FieldEncounterMenu menu(menuVA);
  const u32 result = original(menuVA, position);
  bd::engine::SelectAllRows(menu);
  return result;
}

REX_DETOUR(bdFieldEncounterMenuDraw, void, (u32 menuVA, f32 openBlend)) {
  const bd::engine::ArrowScope arrows(menuVA);
  bd::engine::FieldEncounterMenu menu(menuVA);
  rex::ScopeGuard restoreArrow;
  rex::ScopeGuard restoreMotion;
  // The menu's static arrows pass zero ticks, so a wrapped counter is drawn as
  // kArrowWrap to tell the selection arrow from them.
  if (bd::engine::InterpolationActive() && menu.ArrowTicks() == 0) {
    menu.SetArrowTicks(bd::engine::kArrowWrap);
    restoreArrow = rex::ScopeGuard([menu]() mutable { menu.SetArrowTicks(0); });
  }
  if (bd::engine::InterpolationActive() &&
      bd::engine::g_motionTick == bd::engine::TickCount()) {
    const bd::engine::FieldEncounterMotion live = menu.Motion();
    menu.SetMotion(bd::engine::LerpMotion(bd::engine::g_motionStart, live,
                                          bd::engine::Alpha()));
    restoreMotion =
        rex::ScopeGuard([menu, live]() mutable { menu.SetMotion(live); });
  }
  original(menuVA, openBlend);
}
