/**
 * @file    gpu/hooks/output.cpp
 * @brief   Keep the 2D layer authored against the design canvas.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include <rex/ppc/hook.h>
#include <rex/types.h>

#include "gpu/device.h"

// The 2D overlay list is baked at the design canvas. Marking the drain lets the
// upload path fit each draw into the aspect-correct sub-rect.
REX_DETOUR(bdRenderSubmitList, void, (u32 list)) {
  bd::gpu::Video::SetDesignCanvasDrain(true);
  original(list);
  bd::gpu::Video::SetDesignCanvasDrain(false);
}
