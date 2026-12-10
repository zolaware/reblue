/**
 * @file    gpu/hooks/tweaks.h
 * @brief   Shared policy behind the cvar-gated rendering tweaks in tweaks.cpp.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#pragma once

#include <rex/types.h>

namespace bd::gpu {

// Sun shadow coverage multiplier in force right now. The light frustum hook and
// the PCF kernel compensation must read the same value or the kernel shrink
// stops matching the coverage box.
f64 ShadowCoverageScale();

f32 SceneRenderScale();

// Clears the bloom and reflection size caches after each stage load and
// unload, since a new stage rebuilds those engine objects at their stock sizes.
void WatchStageChanges();

// Clears the same caches a stage change clears.
void InvalidateStageCaches();

} // namespace bd::gpu
