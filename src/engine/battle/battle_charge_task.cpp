/**
 * @file    engine/battle/battle_charge_task.cpp
 * @brief   The battle's turn order window and the charge gauge it draws.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#include <rex/ppc/hook.h>
#include <rex/types.h>

#include "engine/battle/battle_task.h"
#include "engine/graphics/frame_interp.h"

namespace bd::engine {

namespace {

// Some skills swing the gauge back down and others wrap it from full to empty.
// A larger fall in one tick is taken for a wrap or a new charge.
constexpr f64 kGaugeMaxDrop = 0.25;

} // namespace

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
