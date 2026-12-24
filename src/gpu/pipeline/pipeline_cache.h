/**
 * @file    gpu/pipeline/pipeline_cache.h
 * @brief   XXH3-keyed cache of native pipelines created from PipelineState.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <filesystem>
#include <string_view>

#include <rex/types.h>

#include "gpu/nri_interface.h"
#include "gpu/pipeline/pipeline_state.h"

namespace bd::gpu {

// Zero dead fields so functionally identical pipelines hash identically. A miss
// only inflates the cache, never breaks correctness.
void SanitizePipelineState(PipelineState &state);

// Caller must Sanitize first.
u64 HashPipelineState(const PipelineState &state);

// Returns a native pipeline matching 'state' (Sanitize first), nullptr on
// failure. out_created is set true on a cache miss (built on the calling
// thread), so the recorder can flag draws whose PSO was not precached.
const nri::Pipeline *GetOrCreatePipeline(const PipelineState &state,
                                         bool *out_created = nullptr);

// The keys hold shader and declaration pointers, which a new title load
// reuses. Only while the GPU is idle.
void ResetPipelineCache();

std::filesystem::path CacheFilePath(std::string_view name);

} // namespace bd::gpu
