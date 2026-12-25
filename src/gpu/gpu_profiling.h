/**
 * @file    gpu/gpu_profiling.h
 * @brief   Tracy GPU zones and the frame timer of the perf overlay. Include
 *          this only for one of them. CPU zones and frame marks use
 *          <rex/platform/perf.h>, which does not drag in TracyD3D12.hpp.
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
#include <rex/utility.h>

#include "gpu/nri_interface.h"

#if defined(REXGLUE_ENABLE_PROFILING)

#include <rex/platform/perf.h>
#include <tracy/Tracy.hpp>

#if defined(REBLUE_D3D12)

#include <tracy/TracyD3D12.hpp>

namespace bd::gpu {
void InitGPUProfiler(const nri::Device &device, const nri::Queue &queue);
TracyD3D12Ctx GPUProfilerCtx();
void SetGPUProfilerCommandList(const nri::CommandBuffer *buffer);
ID3D12GraphicsCommandList *GPUProfilerCommandList();
} // namespace bd::gpu

#define BD_GPU_ZONE(name)                                                      \
  REX_PROFILE_SCOPE(name);                                                     \
  TracyD3D12NamedZone(bd::gpu::GPUProfilerCtx(),                               \
                      TracyConcat(gpu_zone, TracyLine),                        \
                      bd::gpu::GPUProfilerCommandList(), name, TracyIsStarted)

#else // profiling without D3D12: GPU zones degrade to CPU zones (Tracy-Vk
      // deferred)

#define BD_GPU_ZONE(name) REX_PROFILE_SCOPE(name)

#endif // REBLUE_D3D12

#else

#define BD_GPU_ZONE(name) ((void)0)

#endif

namespace bd::gpu {

class CommandList;

// One GPU timestamp pair per frame for the perf overlay, from the start of the
// frame's first command list to the end of its last. Every call needs the video
// state mutex held. Each is a no-op while the overlay is off or the device has
// no timestamp support.
class GPUFrameTimer : public rex::NonCopyable {
public:
  static GPUFrameTimer &Get();

  // Resets the pool and writes the start timestamp. Call after a command list
  // begins, outside a render pass.
  void Begin(CommandList &cmd);

  // Writes the end timestamp. Call before the list that presents ends.
  void End(CommandList &cmd, u32 fenceSlot);

  // Reads back every finished pair of the slot. Call after its fence signaled.
  void Collect(u32 fenceSlot);

private:
  static constexpr u32 kPairs = 4;

  struct Pair {
    u32 fenceSlot = 0;
    bool pending = false;
  };

  GPUFrameTimer() = default;

  bool CreateQueries();
  bool ReadElapsedMs(u32 pair, f64 &elapsed_ms) const;
  void Disable();

  NRIPtr<nri::QueryPool> pool_;
  // The timestamps of pair i start at i * kPairBytes.
  NRIPtr<nri::Buffer> readback_;
  Pair pairs_[kPairs];
  u32 next_ = 0;
  i32 active_ = -1;
  bool checked_ = false;
  bool supported_ = false;
};

} // namespace bd::gpu
