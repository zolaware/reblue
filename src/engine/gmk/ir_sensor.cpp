/**
 * @file    engine/gmk/ir_sensor.cpp
 * @brief   The infrared beam between two posts that calls an enemy when the
 *          player touches it.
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
#include "engine/graphics/beam_step.h"
#include "engine/graphics/frame_clock.h"
#include "engine/graphics/tick_step.h"

namespace bd::engine {

namespace {

struct IRSensor_t {
  /* 0x000 */ u8 unk_0x000[0x7F4];
  /* 0x7F4 */ be_f32 beamStart[3];
  /* 0x800 */ be_f32 beamEnd[3];
  /* 0x80C */ u8 unk_0x80C[0x10];
  /* 0x81C */ be_u32 enabled;
};
static_assert(offsetof(IRSensor_t, beamStart) == 0x7F4);
static_assert(offsetof(IRSensor_t, beamEnd) == 0x800);
static_assert(offsetof(IRSensor_t, enabled) == 0x81C);

// By the address of the gimmick instance.
TickSteps<6> g_irBeams;

// The posts stand still and the beam sways by less than a unit a tick.
constexpr f32 kBeamMaxMove = 2.0f;
constexpr f32 kBeamMaxStretch = 2.0f;

GuestFloats<6> IrBeamFields(IRSensor_t &sensor) {
  return {&sensor.beamStart[0], &sensor.beamStart[1], &sensor.beamStart[2],
          &sensor.beamEnd[0],   &sensor.beamEnd[1],   &sensor.beamEnd[2]};
}

} // namespace

} // namespace bd::engine

// Update tests the player against these points, so they are blended for the
// draw alone. The pulse is left out, because the draw steps it itself.
REX_DETOUR(Gmk__IRSensor__DrawBeam, void, (u32 instance)) {
  auto *sensor = bd::engine::InterpolationActive()
                     ? bd::mem::at<bd::engine::IRSensor_t>(instance)
                     : nullptr;
  if (!sensor || !sensor->enabled) {
    original(instance);
    return;
  }
  const auto fields = bd::engine::IrBeamFields(*sensor);
  auto &step = bd::engine::g_irBeams.At(instance);
  if (step.Sample(bd::engine::LoadFloats(fields)))
    bd::engine::SnapBeamJump(step, bd::engine::kBeamMaxMove,
                             bd::engine::kBeamMaxStretch);
  const bd::engine::DrawLoan<6> loan(fields, step);
  original(instance);
}
