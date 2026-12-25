/**
 * @file    gpu/gpu_profiling.cpp
 * @brief   Tracy D3D12 profiler context and command list plumbing, and the
 *          GPU timestamps of the perf overlay.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "gpu/device.h"

#include "core/frame_meter.h"
#include "core/logging.h"
#include "gpu/backend.h"
#include "gpu/command_list.h"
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

namespace bd::gpu {

namespace {

constexpr u32 kQueries = 2;
constexpr u64 kPairBytes = kQueries * sizeof(u64);

const nri::DeviceDesc &HostDeviceDesc() {
  return NRIInterface::Get().GetDeviceDesc(*state().device);
}

// MoltenVK reports timestamp support but rejects the timestamp pools.
bool SupportsTimestamps() {
  const nri::DeviceDesc &desc = HostDeviceDesc();
  return !g_mvk && desc.features.timestamp &&
         desc.other.timestampFrequencyHz != 0;
}

} // namespace

GPUFrameTimer &GPUFrameTimer::Get() {
  static GPUFrameTimer &timer = *new GPUFrameTimer();
  return timer;
}

void GPUFrameTimer::Disable() {
  supported_ = false;
  FrameMeter::Get().GPUUnavailable();
  for (Pair &p : pairs_)
    p.pending = false;
  active_ = -1;
}

bool GPUFrameTimer::CreateQueries() {
  if (!pool_) {
    const nri::QueryPoolDesc desc{.queryType = nri::QueryType::TIMESTAMP,
                                  .capacity = kPairs * kQueries};
    pool_ = CreateHostObject<nri::QueryPool>(
        "query pool", "gpu-timer",
        [&](nri::Device &device, nri::QueryPool *&pool) {
          return NRIInterface::Get().CreateQueryPool(device, desc, pool);
        });
    if (!pool_)
      return false;
  }
  if (!readback_) {
    nri::BufferDesc desc{};
    desc.size = kPairs * kPairBytes;
    readback_ = CreateHostBuffer(desc, nri::MemoryLocation::HOST_READBACK,
                                 "gpu-timer-readback");
  }
  return readback_ != nullptr;
}

bool GPUFrameTimer::ReadElapsedMs(u32 pair, f64 &elapsed_ms) const {
  const auto &nri = NRIInterface::Get();
  const void *mapped = nri.MapBuffer(*readback_, 0, nri::WHOLE_SIZE);
  if (!mapped)
    return false;
  const u64 *ticks = static_cast<const u64 *>(mapped) + pair * kQueries;
  const u64 begin = ticks[0];
  const u64 end = ticks[1];
  nri.UnmapBuffer(*readback_);
  const f64 ticks_per_ms =
      static_cast<f64>(HostDeviceDesc().other.timestampFrequencyHz) * 1e-3;
  elapsed_ms = end > begin ? static_cast<f64>(end - begin) / ticks_per_ms : 0.0;
  return true;
}

void GPUFrameTimer::Begin(CommandList &cmd) {
  if (!FrameMeter::Get().On() || active_ >= 0)
    return;
  if (!checked_) {
    checked_ = true;
    supported_ = SupportsTimestamps();
    if (!supported_)
      FrameMeter::Get().GPUUnavailable();
  }
  if (!supported_ || pairs_[next_].pending)
    return;
  if (!CreateQueries()) {
    Disable();
    return;
  }
  const u32 first = next_ * kQueries;
  cmd.ResetQueries(*pool_, first, kQueries);
  cmd.EndQuery(*pool_, first);
  active_ = static_cast<i32>(next_);
}

void GPUFrameTimer::End(CommandList &cmd, u32 fenceSlot) {
  if (active_ < 0)
    return;
  const u32 pair = static_cast<u32>(active_);
  const u32 first = pair * kQueries;
  cmd.EndQuery(*pool_, first + 1);
  cmd.CopyQueries(*pool_, first, kQueries,
                  {readback_.get(), pair * kPairBytes});
  pairs_[pair].fenceSlot = fenceSlot;
  pairs_[pair].pending = true;
  next_ = (pair + 1) % kPairs;
  active_ = -1;
}

void GPUFrameTimer::Collect(u32 fenceSlot) {
  if (!supported_)
    return;
  for (u32 pair = 0; pair < kPairs; ++pair) {
    Pair &p = pairs_[pair];
    if (!p.pending || p.fenceSlot != fenceSlot)
      continue;
    p.pending = false;
    f64 ms = 0.0;
    if (!ReadElapsedMs(pair, ms)) {
      REXBD_WARN("gpu timer: timestamp readback failed, GPU time off");
      CheckDeviceRemoved("gpu timer readback");
      Disable();
      return;
    }
    if (ms > 0.0)
      FrameMeter::Get().GPUTime(ms);
  }
}

} // namespace bd::gpu
