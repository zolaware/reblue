/**
 * @file    engine/game/staff_roll.cpp
 * @brief   The end credits: their lines, the logo and the fade to black.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#include <cstddef>

#include <rex/ppc/hook.h>
#include <rex/types.h>

#include "core/mem.h"
#include "engine/graphics/tick_step.h"
#include "engine/task.h"

namespace bd::engine {

namespace {

// One line of text or one picture.
struct StaffSubTask_t {
  /* 0x000 */ Task_t base;
  /* 0x068 */ u8 unk_0x068[0x04];
  /* 0x06C */ be_f32 counter;
  /* 0x070 */ u8 unk_0x070[0x184];
  /* 0x1F4 */ be_f32 width;
  /* 0x1F8 */ be_f32 height;
  /* 0x1FC */ be_f32 x;
  /* 0x200 */ be_f32 y;
  /* 0x204 */ u8 unk_0x204[0x14];
  /* 0x218 */ be_f32 alpha;
  /* 0x21C */ u8 unk_0x21C[0x14];
};
static_assert(offsetof(StaffSubTask_t, counter) == 0x06C);
static_assert(offsetof(StaffSubTask_t, width) == 0x1F4);
static_assert(offsetof(StaffSubTask_t, height) == 0x1F8);
static_assert(offsetof(StaffSubTask_t, x) == 0x1FC);
static_assert(offsetof(StaffSubTask_t, y) == 0x200);
static_assert(offsetof(StaffSubTask_t, alpha) == 0x218);
REX_STATIC_ASSERT_SIZE(StaffSubTask_t, 0x230);

struct StaffRoll_t {
  /* 0x000 */ Task_t base;
  /* 0x068 */ u8 unk_0x068[0x25C];
  /* 0x2C4 */ be_f32 logoAlpha;
  /* 0x2C8 */ u8 unk_0x2C8[0x24];
  /* 0x2EC */ be_f32 fadeOut;
};
static_assert(offsetof(StaffRoll_t, logoAlpha) == 0x2C4);
static_assert(offsetof(StaffRoll_t, fadeOut) == 0x2EC);
REX_STATIC_ASSERT_SIZE(StaffRoll_t, 0x2F0);

GuestFloats<5> LineFields(StaffSubTask_t &line) {
  return {&line.x, &line.y, &line.width, &line.height, &line.alpha};
}

GuestFloats<2> FadeFields(StaffRoll_t &roll) {
  return {&roll.logoAlpha, &roll.fadeOut};
}

TickSteps<5> g_lineSteps;
// The game runs one roll at a time.
TickStep<2> g_fadeStep;

} // namespace

} // namespace bd::engine

REX_DETOUR(StaffSubTask__Update, void, (u32 task)) {
  auto *line = bd::mem::at<bd::engine::StaffSubTask_t>(task);
  if (!line) {
    original(task);
    return;
  }
  const auto fields = bd::engine::LineFields(*line);
  const auto before = bd::engine::LoadFloats(fields);
  // The first Update puts the line in its place.
  const bool first = f32(line->counter) == 0.0f;
  original(task);
  auto &step = bd::engine::g_lineSteps.At(task);
  step.Record(before, bd::engine::LoadFloats(fields));
  if (first)
    step.Snap();
}

// Update moves a line on from where it is, so Draw only borrows the blend.
REX_DETOUR(StaffSubTask__Draw, void, (u32 task)) {
  auto *line = bd::mem::at<bd::engine::StaffSubTask_t>(task);
  const auto *step = bd::engine::g_lineSteps.Find(task);
  if (!line || !step) {
    original(task);
    return;
  }
  const bd::engine::DrawLoan<5> loan(bd::engine::LineFields(*line), *step);
  original(task);
}

REX_DETOUR(StaffRoll__Update, void, (u32 task)) {
  auto *roll = bd::mem::at<bd::engine::StaffRoll_t>(task);
  if (!roll) {
    original(task);
    return;
  }
  const auto fields = bd::engine::FadeFields(*roll);
  const auto before = bd::engine::LoadFloats(fields);
  original(task);
  bd::engine::g_fadeStep.Record(before, bd::engine::LoadFloats(fields));
}

REX_DETOUR(StaffRoll__Draw, void, (u32 task)) {
  auto *roll = bd::mem::at<bd::engine::StaffRoll_t>(task);
  if (!roll) {
    original(task);
    return;
  }
  const bd::engine::DrawLoan<2> loan(bd::engine::FadeFields(*roll),
                                     bd::engine::g_fadeStep);
  original(task);
}
