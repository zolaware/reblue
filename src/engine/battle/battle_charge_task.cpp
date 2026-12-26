/**
 * @file    engine/battle/battle_charge_task.cpp
 * @brief   The battle's turn order window and the charge gauge it draws.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#include "engine/battle/battle_charge_task.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <optional>

#include <rex/ppc/context.h>
#include <rex/ppc/hook.h>
#include <rex/ppc/midasm.h>
#include <rex/types.h>

#include "core/mem.h"
#include "engine/battle/battle_task.h"
#include "engine/graphics/frame_clock.h"
#include "engine/graphics/frame_interp.h"
#include "engine/task.h"

namespace bd::engine {

namespace {

// Some skills swing the gauge back down and others wrap it from full to empty.
// A larger fall in one tick is taken for a wrap or a new charge.
constexpr f64 kGaugeMaxDrop = 0.25;

struct BtlChargeTask_t {
  /* 0x000 */ Task_t base;
  /* 0x068 */ be_u32 stage;
  /* 0x06C */ u8 unk_0x06C[0x04];
  /* 0x070 */ be_u32 transition; // zero at rest
  /* 0x074 */ u8 unk_0x074[0x3CC];
  /* 0x440 */ be_f32 shift; // how far the help strip pushes the panels down
  /* 0x444 */ be_f32 timer;
};
static_assert(offsetof(BtlChargeTask_t, stage) == 0x068);
static_assert(offsetof(BtlChargeTask_t, transition) == 0x070);
static_assert(offsetof(BtlChargeTask_t, shift) == 0x440);
static_assert(offsetof(BtlChargeTask_t, timer) == 0x444);

struct PanelMotion {
  u32 transition = 0;
  f32 shift = 0.0f;
  f32 timer = 0.0f;
};

PanelMotion MotionOf(const BtlChargeTask_t &window) {
  return {.transition = window.transition,
          .shift = window.shift,
          .timer = window.timer};
}

// What the last Update began from and left behind.
struct PanelStep {
  u32 window = 0;
  u64 tick = ~0ull;
  PanelMotion from;
  PanelMotion to;
};
PanelStep g_panelStep;

// The real timer while the window draws from an interpolated one.
std::optional<f32> g_panelTimer;

// The window whose closing slide still runs. Draw hides it in the first frame
// of the last tick, which would cut the slide short.
Task g_closing;

// Draw ends a transition itself, in the tick's first frame. A transition begun
// after the Update leaves another timer and is drawn as it is.
bool SteppedThisTick(u32 window, const PanelMotion &live) {
  const PanelStep &step = g_panelStep;
  return step.window == window && step.tick == TickCount() &&
         step.to.timer == live.timer && step.to.shift == live.shift &&
         (live.transition == step.to.transition || live.transition == 0);
}

} // namespace

void BtlChargeTask::OnGameStep() {
  if (!TickDue() || !g_closing)
    return;
  g_closing.SetFlag(kTaskFlagHidden, true);
  g_closing.Reset();
}

} // namespace bd::engine

// The filled fraction, read only to draw the gauge. The release test and the
// damage read the charge itself.
REX_DETOUR(bdBattleChargeFraction, f32, (u32 battle)) {
  f64 fraction = original(battle);
  if (const u32 actor = bd::engine::BattleTask(battle).CurrentActor().Address())
    bd::engine::FrameInterp::Get().LerpTickCounter(actor, fraction,
                                                   bd::engine::kGaugeMaxDrop);
  return static_cast<f32>(fraction);
}

REX_DETOUR(BtlChargeTask__Update, void, (u32 task)) {
  const auto *window = bd::mem::at<bd::engine::BtlChargeTask_t>(task);
  if (!window) {
    original(task);
    return;
  }
  const bd::engine::PanelMotion from = bd::engine::MotionOf(*window);
  original(task);
  bd::engine::g_panelStep = {.window = task,
                             .tick = bd::engine::TickCount(),
                             .from = from,
                             .to = bd::engine::MotionOf(*window)};
}

REX_DETOUR(BtlStatusWindow_Draw, void, (u32 task)) {
  auto *window = bd::engine::InterpolationActive()
                     ? bd::mem::at<bd::engine::BtlChargeTask_t>(task)
                     : nullptr;
  const bd::engine::PanelMotion live =
      window ? bd::engine::MotionOf(*window) : bd::engine::PanelMotion{};
  if (!window || !bd::engine::SteppedThisTick(task, live)) {
    original(task);
    return;
  }
  const bd::engine::PanelMotion &from = bd::engine::g_panelStep.from;
  const f32 alpha = bd::engine::Alpha();
  const f32 shift = std::lerp(from.shift, live.shift, alpha);
  // The tick's later frames keep drawing a transition its first frame ended.
  window->transition = from.transition;
  window->shift = shift;
  window->timer = std::lerp(from.timer, live.timer, alpha);
  bd::engine::g_panelTimer = live.timer;
  original(task);
  bd::engine::g_panelTimer.reset();
  window->timer = live.timer;
  // Draw clears the shift itself when it ends a transition, which the first
  // frame of a closing slide's last tick has already done.
  const bool ended = bd::engine::g_closing.Is(task);
  if (ended || f32(window->shift) == shift)
    window->shift = live.shift;
  if (live.transition == 0)
    window->transition = 0;
  bd::engine::Task self(task);
  if (!(self.Flags() & bd::engine::kTaskFlagHidden) ||
      !bd::engine::SteppedThisTick(task, bd::engine::MotionOf(*window)))
    return;
  self.SetFlag(bd::engine::kTaskFlagHidden, false);
  bd::engine::g_closing = self;
}

// The tests that end a transition see the real timer.
REX_MIDASM_HOOK(bdBattlePanelEndHook, (PPCRegister & timer)) {
  if (bd::engine::g_panelTimer)
    timer.f64 = *bd::engine::g_panelTimer;
}
REX_MIDASM_AT(bdBattlePanelEndHook, kbdBattlePanelEndHook_1, after, f13);
REX_MIDASM_AT(bdBattlePanelEndHook, kbdBattlePanelEndHook_2, after, f13);
REX_MIDASM_AT(bdBattlePanelEndHook, kbdBattlePanelEndHook_3, after, f13);
REX_MIDASM_AT(bdBattlePanelEndHook, kbdBattlePanelEndHook_4, after, f13);
REX_MIDASM_AT(bdBattlePanelEndHook, kbdBattlePanelEndHook_5, after, f13);
REX_MIDASM_AT(bdBattlePanelEndHook, kbdBattlePanelEndHook_6, after, f13);
REX_MIDASM_AT(bdBattlePanelEndHook, kbdBattlePanelEndHook_7, after, f13);
REX_MIDASM_AT(bdBattlePanelEndHook, kbdBattlePanelEndHook_8, after, f13);

// The slide between the two layouts counts whole ticks, each row starting one
// later than the row before it.
REX_MIDASM_HOOK(bdBattlePanelLeadTimeHook, (PPCRegister & time, u32 task)) {
  const auto *window = bd::mem::at<bd::engine::BtlChargeTask_t>(task);
  if (bd::engine::g_panelTimer && window)
    time.f64 = window->timer;
}
REX_MIDASM_AT(bdBattlePanelLeadTimeHook, kbdBattlePanelLeadTimeHook, after, f0,
              r27);

REX_MIDASM_HOOK(bdBattlePanelRowTimeHook,
                (PPCRegister & time, u32 task, u32 row)) {
  const auto *window = bd::mem::at<bd::engine::BtlChargeTask_t>(task);
  if (bd::engine::g_panelTimer && window)
    time.f64 = std::max(f64(f32(window->timer)) - row, 0.0);
}
REX_MIDASM_AT(bdBattlePanelRowTimeHook, kbdBattlePanelRowTimeHook, after, f0,
              r27, r26);
