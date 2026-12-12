/**
 * @file    engine/map/compass_task.cpp
 * @brief   The compass blink hold between logic ticks.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "engine/map/compass_task.h"

#include <optional>

#include <rex/ppc/context.h>
#include <rex/ppc/midasm.h>

#include "engine/graphics/frame_clock.h"

namespace bd::engine {

struct CompassTask::HostState {
  bool blinkActive = false;
};

namespace {

std::optional<CompassTask::HostState> g_host;

} // namespace

bool CompassTask::HoldBlink(bool blinking) {
  if (blinking) {
    g_host->blinkActive = true;
    return false;
  }
  if (TickDue()) {
    g_host->blinkActive = false;
    return false;
  }
  return g_host->blinkActive;
}

void CompassTask::AttachTitle() { g_host.emplace(); }

void CompassTask::DetachTitle() { g_host.reset(); }

} // namespace bd::engine

REX_MIDASM_BRANCH(bdCompassBlinkHoldHook, (u32 blinking)) {
  return bd::engine::CompassTask::HoldBlink(blinking != 0);
}
REX_MIDASM_AT(bdCompassBlinkHoldHook, kbdCompassBlinkHoldHook, before,
              kbdCompassBlinkHoldHook_Target, r11);
