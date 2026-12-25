/**
 * @file    engine/minigame/moon_laser_task.cpp
 * @brief   Blends the HUD of the Moon Laser between ticks.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include <cstddef>

#include <rex/ppc/hook.h>
#include <rex/types.h>

#include "core/mem.h"
#include "engine/d2anime/anime_data.h"
#include "engine/d2anime/anime_var.h"
#include "engine/d2anime/anime_var_step.h"
#include "engine/d2anime/d2anime_task.h"
#include "engine/graphics/frame_clock.h"
#include "engine/task.h"

namespace bd::engine {

namespace {

// The bar's length at full charge.
constexpr f32 kChargeBarWidth = 234.0f;

// Covers the rounding of the bar's length.
constexpr f32 kDrainSlack = 0.01f;

struct PlayerControl_t {
  /* 0x000 */ u8 _pad000[0x200];
  /* 0x200 */ be_i32 chargeMax;
  /* 0x204 */ u8 _pad204[0x0C];
  /* 0x210 */ be_i32 chargeDrain; // per tick while not aiming
};
static_assert(offsetof(PlayerControl_t, chargeMax) == 0x200);
static_assert(offsetof(PlayerControl_t, chargeDrain) == 0x210);

struct MoonLaserTask_t {
  /* 0x000 */ Task_t base;
  /* 0x068 */ u8 _pad068[0x04];
  /* 0x06C */ be_u32 player; // PlayerControl_t
  /* 0x070 */ u8 _pad070[0x14];
  /* 0x084 */ be_u32 hud; // D2AnimeTask
};
static_assert(offsetof(MoonLaserTask_t, player) == 0x06C);
static_assert(offsetof(MoonLaserTask_t, hud) == 0x084);

// How far the bar falls in one tick as the charge drains. A shot, a hit or a
// new target empties it at once.
f32 DrainStep(const PlayerControl_t &player) {
  return f32(i32(player.chargeDrain)) / f32(i32(player.chargeMax)) *
             kChargeBarWidth +
         kDrainSlack;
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
