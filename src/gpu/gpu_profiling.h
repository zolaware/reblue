/**
 * @file    gpu/gpu_profiling.h
 * @brief   Tracy GPU zones. Include this only to place a BD_GPU_ZONE. CPU
 *          zones and frame marks use <rex/platform/perf.h>, which does not
 *          drag in TracyD3D12.hpp.
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#if defined(REBLUE_SHARED_TU)
#error "backend-conditional: move this TU to reblue_backend_only in src/CMakeLists.txt, or use <rex/platform/perf.h>"
#endif

#include <rex/types.h>

#if defined(REXGLUE_ENABLE_PROFILING)

#include <rex/platform/perf.h>
#include <tracy/Tracy.hpp>

#if defined(REBLUE_D3D12)

#include <tracy/TracyD3D12.hpp>

#include "gpu/nri_interface.h"

namespace bd::gpu {
void InitGPUProfiler(const nri::Device &device, const nri::Queue &queue);
TracyD3D12Ctx GPUProfilerCtx();
void SetGPUProfilerCommandList(const nri::CommandBuffer *buffer);
ID3D12GraphicsCommandList *GPUProfilerCommandList();
} // namespace bd::gpu

#define BD_GPU_ZONE(name)                                                      \
  REX_PROFILE_SCOPE(name);                                                     \
  static constexpr tracy::SourceLocationData TracyConcat(                      \
      __tracy_gpu_sloc, TracyLine){name, TracyFunction, TracyFile,             \
                                   (u32)TracyLine, 0};                         \
  tracy::D3D12ZoneScope TracyConcat(__tracy_gpu_zone, TracyLine) {             \
    bd::gpu::GPUProfilerCtx(), bd::gpu::GPUProfilerCommandList(),              \
        &TracyConcat(__tracy_gpu_sloc, TracyLine), TracyIsStarted              \
  }

#else // profiling without D3D12: GPU zones degrade to CPU zones (Tracy-Vk
      // deferred)

#define BD_GPU_ZONE(name) REX_PROFILE_SCOPE(name)

#endif // REBLUE_D3D12

#else

#define BD_GPU_ZONE(name) ((void)0)

#endif
