/**
 * @file    engine/d2anime/cursor_task.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause - see LICENSE
 */
#include "engine/d2anime/cursor_task.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

#include <rex/ppc/hook.h>
#include <rex/types.h>

#include "core/mem.h"
#include "engine/graphics/frame_clock.h"
#include "engine/graphics/frame_interp.h"
#include "engine/task.h"

namespace bd::engine {

namespace {

// bd::Cursor::CurTask, the triangle beside the selected menu entry.
struct CursorTask_t {
  /* 0x00 */ Task_t base;
  /* 0x68 */ be_u32 visible;
  /* 0x6C */ be_u32 moving;
  /* 0x70 */ be_f32 x;
  /* 0x74 */ be_f32 y;
  /* 0x78 */ be_f32 targetX;
  /* 0x7C */ be_f32 targetY;
  /* 0x80 */ be_f32 startX;
  /* 0x84 */ be_f32 startY;
  /* 0x88 */ be_f32 priority;
  /* 0x8C */ u8 _pad8C[0x04];
  /* 0x90 */ be_u32 direction; // side it sits on: left, right, below, above
  /* 0x94 */ be_u32 bobTicks;
  /* 0x98 */ be_u32 slideSteps;
  /* 0x9C */ be_f32 slideProgress;
  /* 0xA0 */ be_f32 bob;  // recomputed by Draw from bobTicks
  /* 0xA4 */ be_u32 menu; // the menu or list the cursor points into
};
static_assert(offsetof(CursorTask_t, visible) == 0x68);
static_assert(offsetof(CursorTask_t, moving) == 0x6C);
static_assert(offsetof(CursorTask_t, x) == 0x70);
static_assert(offsetof(CursorTask_t, targetX) == 0x78);
static_assert(offsetof(CursorTask_t, startX) == 0x80);
static_assert(offsetof(CursorTask_t, direction) == 0x90);
static_assert(offsetof(CursorTask_t, bobTicks) == 0x94);
static_assert(offsetof(CursorTask_t, slideProgress) == 0x9C);
REX_STATIC_ASSERT_SIZE(CursorTask_t, 0xA8);

constexpr u32 kBobPeriod = 72;

// The engine's own bob curve, at a fractional tick.
f32 BobAt(f32 tick) {
  return std::fabs(std::sin(tick * 5.0f * 0.01745f)) * 10.0f;
}

void InterpolateSlide(CursorTask_t &cursor, f32 alpha) {
  // Update halves the remaining distance, so the last tick's progress follows
  // from this one's.
  const f32 curr = cursor.slideProgress;
  const f32 prev = std::max(2.0f * curr - 1.0f, 0.0f);
  const f32 t = prev + (curr - prev) * alpha;
  const f32 startX = cursor.startX;
  const f32 startY = cursor.startY;
  cursor.x = startX + (cursor.targetX - startX) * t;
  cursor.y = startY + (cursor.targetY - startY) * t;
}

// A list opening inside another aims the shared cursor again after the cursor's
// own Update, which leaves no progress to work back from. The position is
// followed on every draw so that the last tick's is known by then.
void FollowPosition(u32 task, CursorTask_t &cursor) {
  f64 x = f32(cursor.x);
  f64 y = f32(cursor.y);
  FrameInterp &interp = FrameInterp::Get();
  interp.LerpTickCounter(task + offsetof(CursorTask_t, x), x);
  interp.LerpTickCounter(task + offsetof(CursorTask_t, y), y);
  if (cursor.moving && f32(cursor.slideProgress) == 0.0f) {
    cursor.x = static_cast<f32>(x);
    cursor.y = static_cast<f32>(y);
  }
}

// Draw adds the whole-tick bob itself, so only the difference goes in here.
void InterpolateBob(CursorTask_t &cursor, f32 alpha) {
  const u32 ticks = cursor.bobTicks;
  if (ticks == 0)
    return;
  const f32 tick = static_cast<f32>(ticks % kBobPeriod);
  const f32 shift = BobAt(tick - 1.0f + alpha) - BobAt(tick);
  switch (cursor.direction) {
  case 0:
    cursor.x = cursor.x - shift;
    break;
  case 1:
    cursor.x = cursor.x + shift;
    break;
  case 2:
    cursor.y = cursor.y + shift;
    break;
  case 3:
    cursor.y = cursor.y - shift;
    break;
  }
}

// The draw walk still reaches a suspended task, whose state no longer ticks.
bool IsSuspended(u32 address) {
  for (Task task(address); task; task = task.Parent()) {
    if (task.Flags() & kTaskFlagSuspended)
      return true;
  }
  return false;
}

thread_local u32 t_arrowOwner = 0;

} // namespace

ArrowScope::ArrowScope(u32 owner) : outer_(t_arrowOwner) {
  t_arrowOwner = owner;
}

ArrowScope::~ArrowScope() { t_arrowOwner = outer_; }

} // namespace bd::engine

REX_DETOUR(bd__Cursor__CurTask__Draw, void, (u32 task)) {
  auto *cursor = bd::engine::InterpolationActive()
                     ? bd::mem::at<bd::engine::CursorTask_t>(task)
                     : nullptr;
  if (!cursor || !cursor->visible || bd::engine::IsSuspended(task)) {
    original(task);
    return;
  }
  const be_f32 x = cursor->x;
  const be_f32 y = cursor->y;
  const f32 alpha = bd::engine::Alpha();
  bd::engine::FollowPosition(task, *cursor);
  if (cursor->moving && f32(cursor->slideProgress) > 0.0f)
    bd::engine::InterpolateSlide(*cursor, alpha);
  bd::engine::InterpolateBob(*cursor, alpha);
  original(task);
  cursor->x = x;
  cursor->y = y;
}

// Lerps the offset rather than the counter, which wraps. A static arrow passes
// zero ticks. The cursor above has no owner here and smooths its own bob.
REX_DETOUR(bdArrowBobOffset, f32, (u32 ticks)) {
  f64 offset = original(ticks);
  if (bd::engine::t_arrowOwner && ticks)
    bd::engine::FrameInterp::Get().LerpTickCounter(bd::engine::t_arrowOwner,
                                                   offset);
  return static_cast<f32>(offset);
}

REX_DETOUR(CommandSelectTask_DrawPageArrows, void, (u32 list)) {
  const bd::engine::ArrowScope scope(list);
  original(list);
}
