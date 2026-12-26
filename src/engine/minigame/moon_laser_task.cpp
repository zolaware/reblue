/**
 * @file    engine/minigame/moon_laser_task.cpp
 * @brief   Blends the HUD and the target marker of the Moon Laser between
 *          ticks.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include <cmath>
#include <cstddef>

#include <rex/ppc/context.h>
#include <rex/ppc/hook.h>
#include <rex/ppc/midasm.h>
#include <rex/types.h>

#include "core/mem.h"
#include "engine/d2anime/anime_data.h"
#include "engine/d2anime/anime_var.h"
#include "engine/d2anime/anime_var_step.h"
#include "engine/d2anime/d2anime_task.h"
#include "engine/graphics/frame_clock.h"
#include "engine/graphics/tick_step.h"
#include "engine/graphics/visual_render.h"
#include "engine/task.h"

REX_IMPORT(__imp__MoonLaserTask__UpdateCursor, UpdateCursor_MoonLaser,
           void(u32));

namespace bd::engine {

namespace {

// The bar's length at full charge.
constexpr f32 kChargeBarWidth = 234.0f;

// Covers the rounding of the bar's length.
constexpr f32 kDrainSlack = 0.01f;

struct PlayerControl_t {
  /* 0x000 */ u8 unk_0x000[0x1F8];
  /* 0x1F8 */ be_i32 charge;
  /* 0x1FC */ u8 unk_0x1FC[0x04];
  /* 0x200 */ be_i32 chargeMax;
  /* 0x204 */ u8 unk_0x204[0x0C];
  /* 0x210 */ be_i32 chargeDrain; // per tick while not aiming
};
static_assert(offsetof(PlayerControl_t, charge) == 0x1F8);
static_assert(offsetof(PlayerControl_t, chargeMax) == 0x200);
static_assert(offsetof(PlayerControl_t, chargeDrain) == 0x210);

struct MoonLaserTask_t {
  /* 0x000 */ Task_t base;
  /* 0x068 */ u8 unk_0x068[0x04];
  /* 0x06C */ be_u32 player; // PlayerControl_t
  /* 0x070 */ u8 unk_0x070[0x08];
  /* 0x078 */ be_u32 target; // index of the marked enemy
  /* 0x07C */ u8 unk_0x07C[0x08];
  /* 0x084 */ be_u32 hud; // D2AnimeTask
  /* 0x088 */ u8 unk_0x088[0x04];
  /* 0x08C */ be_u32 cursor; // D2AnimeTask
};
static_assert(offsetof(MoonLaserTask_t, player) == 0x06C);
static_assert(offsetof(MoonLaserTask_t, target) == 0x078);
static_assert(offsetof(MoonLaserTask_t, hud) == 0x084);
static_assert(offsetof(MoonLaserTask_t, cursor) == 0x08C);

// How far the bar falls in one tick as the charge drains. A shot, a hit or a
// new target empties it at once.
f32 DrainStep(const PlayerControl_t &player) {
  return f32(i32(player.chargeDrain)) / f32(i32(player.chargeMax)) *
             kChargeBarWidth +
         kDrainSlack;
}

// What the target marker was last placed with.
struct MarkerState {
  i32 charge = 0;   // in Update, where it also sets the color of the charge bar
  u32 target = ~0u; // in Draw
};
MarkerState g_marker;

// The alpha of the fades to black at the end of a game and on the way out, up
// to 255. A tick steps it by a thirtieth of that. Anything faster is a cut.
constexpr f32 kMaxFadeStep = 10.0f;
TickStep<1> g_endFade;
TickStep<1> g_exitFade;

void BlendFade(TickStep<1> &step, PPCRegister &alpha) {
  const TickStep<1>::Values live = {static_cast<f32>(alpha.f64)};
  if (step.Sample(live) && std::fabs(step.to[0] - step.from[0]) > kMaxFadeStep)
    step.Snap();
  if (const auto shown = step.Blend(live))
    alpha.f64 = (*shown)[0];
}

} // namespace

} // namespace bd::engine

REX_DETOUR(MoonLaserTask__UpdateHud, void, (u32 task)) {
  using namespace bd::engine;
  const auto *game = InterpolationActive()
                         ? bd::mem::at<const MoonLaserTask_t>(task)
                         : nullptr;
  const auto *player =
      game ? bd::mem::at<const PlayerControl_t>(game->player) : nullptr;
  const AnimeData hud = D2AnimeTask(game ? u32(game->hud) : 0).AnimeData();
  const u32 chargeVar = hud.FindVar("ChargeBar");
  const u32 pointsVar = hud.FindVar("PointUpX");
  const auto *charge = bd::mem::at<const AnimeVar_t>(chargeVar);
  const auto *points = bd::mem::at<const AnimeVar_t>(pointsVar);
  if (!player || !charge || !points) {
    original(task);
    return;
  }
  const f32 chargeBefore = charge->value;
  const f32 pointsBefore = points->value;

  original(task);

  const f32 chargeAfter = charge->value;
  if (chargeBefore - chargeAfter <= DrainStep(*player))
    RecordVarStep(hud.Address(), chargeVar, 0, chargeBefore, chargeAfter);
  // The text slides one way. A new score starts it again from the far end.
  const f32 pointsAfter = points->value;
  if (pointsAfter < pointsBefore)
    RecordVarStep(hud.Address(), pointsVar, 0, pointsBefore, pointsAfter);
}

REX_DETOUR(MoonLaserTask__UpdateCursor, void, (u32 task)) {
  original(task);
  const auto *self = bd::mem::at<const bd::engine::MoonLaserTask_t>(task);
  const auto *player =
      self ? bd::mem::at<const bd::engine::PlayerControl_t>(self->player)
           : nullptr;
  if (player)
    bd::engine::g_marker.charge = player->charge;
}

// Update places the cursor before this tick's camera is set, and only once.
// bdWorldToScreenPos4 projects with the interpolated camera, so place it again.
// A visible cursor has been placed at least once, so its enemy exists.
REX_DETOUR(MoonLaserTask__Draw, void, (u32 task)) {
  using namespace bd::engine;
  const auto *self = InterpolationActive()
                         ? bd::mem::try_at<const MoonLaserTask_t>(task)
                         : nullptr;
  auto *player =
      self ? bd::mem::try_at<PlayerControl_t>(self->player) : nullptr;
  D2AnimeTask cursor(self ? u32(self->cursor) : 0);
  if (player && cursor && !(cursor.Flags() & kTaskFlagHidden)) {
    // A new target is marked at once, however close it is to the last one.
    if (g_marker.target != self->target) {
      VisualRender::DropAnchors();
      g_marker.target = self->target;
    }
    // The call also steps the cursor's animation speed, once per tick, and
    // colors it by the charge, which has moved on since Update.
    const f32 speed = cursor.AnimSpeed();
    const i32 charge = player->charge;
    player->charge = g_marker.charge;
    UpdateCursor_MoonLaser(task);
    player->charge = charge;
    cursor.SetAnimSpeed(speed);
  }
  original(task);
}

// Before the alphas are cut to whole numbers.
REX_MIDASM_HOOK(bdMoonLaserEndFadeHook, (PPCRegister &alpha)) {
  bd::engine::BlendFade(bd::engine::g_endFade, alpha);
}
REX_MIDASM_AT(bdMoonLaserEndFadeHook, kbdMoonLaserEndFadeHook, before, f0);

REX_MIDASM_HOOK(bdMoonLaserExitFadeHook, (PPCRegister &alpha)) {
  bd::engine::BlendFade(bd::engine::g_exitFade, alpha);
}
REX_MIDASM_AT(bdMoonLaserExitFadeHook, kbdMoonLaserExitFadeHook, before, f0);
