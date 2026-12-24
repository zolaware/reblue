/**
 * @file    gpu/frame_gpu_timer.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "gpu/frame_gpu_timer.h"

#include "core/frame_meter.h"
#include "core/logging.h"
#include "gpu/backend.h"
#include "gpu/command_list.h"
#include "gpu/device.h"
#include "gpu/nri_interface.h"

namespace bd::gpu {

namespace {

constexpr u32 kPairs = 4;
constexpr u32 kQueries = 2;
constexpr u64 kPairBytes = kQueries * sizeof(u64);

struct Pair {
  u32 fenceSlot = 0;
  bool pending = false;
};

NRIPtr<nri::QueryPool> g_pool;
// The timestamps of pair i start at i * kPairBytes.
NRIPtr<nri::Buffer> g_readback;
Pair g_pairs[kPairs];
u32 g_next = 0;
i32 g_active = -1;
bool g_checked = false;
bool g_supported = false;

void Disable() {
  g_supported = false;
  FrameMeter::Get().GPUUnavailable();
  for (Pair &p : g_pairs)
    p.pending = false;
  g_active = -1;
}

const nri::DeviceDesc &HostDeviceDesc() {
  return NRIInterface::Get().GetDeviceDesc(*state().device);
}

// MoltenVK reports timestamp support but rejects the timestamp pools.
bool SupportsTimestamps() {
  const nri::DeviceDesc &desc = HostDeviceDesc();
  return !g_mvk && desc.features.timestamp &&
         desc.other.timestampFrequencyHz != 0;
}

bool CreateQueries() {
  if (!g_pool) {
    const nri::QueryPoolDesc desc{.queryType = nri::QueryType::TIMESTAMP,
                                  .capacity = kPairs * kQueries};
    g_pool = CreateHostObject<nri::QueryPool>(
        "query pool", "gpu-timer",
        [&](nri::Device &device, nri::QueryPool *&pool) {
          return NRIInterface::Get().CreateQueryPool(device, desc, pool);
        });
    if (!g_pool)
      return false;
  }
  if (!g_readback) {
    nri::BufferDesc desc{};
    desc.size = kPairs * kPairBytes;
    g_readback = CreateHostBuffer(desc, nri::MemoryLocation::HOST_READBACK,
                                  "gpu-timer-readback");
  }
  return g_readback != nullptr;
}

bool ReadElapsedMs(u32 pair, f64 &elapsed_ms) {
  const auto &nri = NRIInterface::Get();
  const void *mapped = nri.MapBuffer(*g_readback, 0, nri::WHOLE_SIZE);
  if (!mapped)
    return false;
  const u64 *ticks = static_cast<const u64 *>(mapped) + pair * kQueries;
  const u64 begin = ticks[0];
  const u64 end = ticks[1];
  nri.UnmapBuffer(*g_readback);
  const f64 ticks_per_ms =
      static_cast<f64>(HostDeviceDesc().other.timestampFrequencyHz) * 1e-3;
  elapsed_ms = end > begin ? static_cast<f64>(end - begin) / ticks_per_ms : 0.0;
  return true;
}

} // namespace

void GpuTimerBegin(CommandList &cmd) {
  if (!FrameMeter::Get().On() || g_active >= 0)
    return;
  if (!g_checked) {
    g_checked = true;
    g_supported = SupportsTimestamps();
    if (!g_supported)
      FrameMeter::Get().GPUUnavailable();
  }
  if (!g_supported || g_pairs[g_next].pending)
    return;
  if (!CreateQueries()) {
    Disable();
    return;
  }
  const u32 first = g_next * kQueries;
  cmd.ResetQueries(*g_pool, first, kQueries);
  cmd.EndQuery(*g_pool, first);
  g_active = static_cast<i32>(g_next);
}

void GpuTimerEnd(CommandList &cmd, u32 fenceSlot) {
  if (g_active < 0)
    return;
  const u32 pair = static_cast<u32>(g_active);
  const u32 first = pair * kQueries;
  cmd.EndQuery(*g_pool, first + 1);
  cmd.CopyQueries(*g_pool, first, kQueries,
                  {g_readback.get(), pair * kPairBytes});
  g_pairs[pair].fenceSlot = fenceSlot;
  g_pairs[pair].pending = true;
  g_next = (pair + 1) % kPairs;
  g_active = -1;
}

void GpuTimerCollect(u32 fenceSlot) {
  if (!g_supported)
    return;
  for (u32 pair = 0; pair < kPairs; ++pair) {
    Pair &p = g_pairs[pair];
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
