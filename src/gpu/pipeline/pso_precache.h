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

namespace bd::gpu {

// Stops the compiler threads and joins them. Queued work is dropped.
void StopPSOPrecache();

// Discards queued work, refuses new work and returns once no compile is
// running. The threads stay up.
void SuspendPSOPrecache();

// Accepts work again with an empty dedup set.
void ResetPSOPrecache();

} // namespace bd::gpu
