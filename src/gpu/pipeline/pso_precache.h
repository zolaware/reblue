/**
 * @file    gpu/pipeline/pso_precache.h
 * @brief   Background worker pool that compiles PipelineState requests
 *          via GetOrCreatePipeline off the render thread.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <optional>
#include <rex/types.h>

#include "gpu/pipeline/pipeline_state.h"

namespace bd::gpu {

// Templates and captures carry a sampleCount of 1 so they stay
// config-independent, but under bd_msaa the scene pass draws at the cvar count
// and its PSO key includes sampleCount. The scene signature, the only surface
// pair BD multisamples, needs this twin or every scene PSO compiles on the
// render thread at first draw.
std::optional<PipelineState> SceneMSAATwin(const PipelineState &state,
                                           nri::Sample_t msaa);

// 'state' MUST already be sanitized (SanitizePipelineState) so its dedup hash
// matches the cache key. Priority work compiles ahead of background coverage.
// No-op until host device.
void EnqueuePipeline(const PipelineState &state, bool priority);

// Stops the compiler threads and joins them. Queued work is dropped.
void StopPSOPrecache();

// Discards queued work, refuses new work and returns once no compile is
// running. The threads stay up.
void SuspendPSOPrecache();

// Accepts work again with an empty dedup set.
void ResetPSOPrecache();

} // namespace bd::gpu
