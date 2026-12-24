/**
 * @file    gpu/gpu_profiling.cpp
 * @brief   Tracy D3D12 profiler context and command list plumbing.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "gpu/gpu_profiling.h"

#if defined(REXGLUE_ENABLE_PROFILING) && defined(REBLUE_D3D12)

namespace bd::gpu {

namespace {
TracyD3D12Ctx s_ctx = nullptr;
ID3D12GraphicsCommandList *s_cmd = nullptr;
} // namespace

void InitGPUProfiler(const nri::Device &device, const nri::Queue &queue) {
  // Leaving s_ctx null when the profiler was never started is what keeps the
  // GPU zones and the per-frame collect off the un-started profiler. A title
  // relaunch keeps the context of the first launch.
  if (s_ctx || !TracyIsStarted)
    return;
  const auto &nri = NRIInterface::Get();
  s_ctx = TracyD3D12Context(
      static_cast<ID3D12Device *>(nri.GetDeviceNativeObject(&device)),
      static_cast<ID3D12CommandQueue *>(nri.GetQueueNativeObject(&queue)));
  TracyD3D12ContextName(s_ctx, "D3D12", 5);
}

TracyD3D12Ctx GPUProfilerCtx() { return s_ctx; }

void SetGPUProfilerCommandList(const nri::CommandBuffer *buffer) {
  // NRI returns the base interface.
  s_cmd = static_cast<ID3D12GraphicsCommandList *>(
      static_cast<ID3D12CommandList *>(
          NRIInterface::Get().GetCommandBufferNativeObject(buffer)));
}

ID3D12GraphicsCommandList *GPUProfilerCommandList() { return s_cmd; }

} // namespace bd::gpu

#endif
