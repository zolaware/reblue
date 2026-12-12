/**
 * @file    engine/graphics/free_dfs_task.cpp
 * @brief   Replay of the close-up face frost between logic ticks.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "engine/graphics/free_dfs_task.h"

#include <optional>

#include <rex/ppc/context.h>
#include <rex/ppc/hook.h>
#include <rex/ppc/midasm.h>
#include <rex/types.h>

#include "engine/graphics/frame_clock.h"
#include "engine/graphics/guest_prim.h"

namespace bd::engine {

namespace {

// The frost rectangle Script__Update draws over a close-up face once per
// tick, which the frames between ticks draw again.
struct FrostPrim {
  u64 tick = ~0ull;
  double x = 0.0, y = 0.0, w = 0.0, h = 0.0;
  u32 color = 0;
  u32 texObjEA = 0;

  void Capture(f64 px, f64 py, f64 pw, f64 ph, u32 primColor, u32 texObj) {
    tick = TickCount();
    x = px;
    y = py;
    w = pw;
    h = ph;
    color = primColor;
    texObjEA = texObj;
  }

  void Replay() const {
    if (tick != TickCount() || !texObjEA)
      return;
    PrimSelectTexture(0, texObjEA);
    PrimDrawRect2D(x, y, 1.0, w, h, color);
  }
};

} // namespace

struct FreeDfsTask::HostState {
  FrostPrim frost;
};

namespace {

std::optional<FreeDfsTask::HostState> g_host;

} // namespace

void FreeDfsTask::AttachTitle() { g_host.emplace(); }

void FreeDfsTask::DetachTitle() { g_host.reset(); }

} // namespace bd::engine

REX_MIDASM_HOOK(bdFaceFrostCaptureHook,
                (f64 x, f64 y, f64 w, f64 h, u32 color, u32 texObj)) {
  bd::engine::g_host->frost.Capture(x, y, w, h, color, texObj);
}
REX_MIDASM_AT(bdFaceFrostCaptureHook, kbdFaceFrostCaptureHook, before, f1, f2,
              f4, f5, r8, r30);

REX_DETOUR(FreeDfsTask__Draw, void, (u32 task)) {
  original(task);
  if (!bd::engine::InterpolationActive() || bd::engine::TickDue())
    return;
  bd::engine::g_host->frost.Replay();
}
