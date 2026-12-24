/**
 * @file    gpu/occlusion.cpp
 * @brief   Sun visibility occlusion query (lens flare): a counting PS tallies
 *          depth-passing pixels of the sun test quad into a per-slot UAV.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "gpu/occlusion.h"

#include <algorithm>
#include <mutex>
#include <utility>

#include "core/cvar_table.h"
#include "core/logging.h"
#include "gpu/backend.h"
#include "gpu/frame.h"
#include "gpu/hooks/tweaks.h"
#include "gpu/nri_interface.h"
#include "gpu/output.h"

#if defined(REBLUE_D3D12)
#include "src/gpu/shaders/hlsl/pfx_occlusion_count_ps.hlsl.dxil.h"
#else
#include "src/gpu/shaders/hlsl/pfx_occlusion_count_ps.hlsl.spirv.h"
#endif

namespace bd::gpu {

namespace {

constexpr u64 kCounterSize = sizeof(u32);

constexpr nri::AccessStage kCounterClear{nri::AccessBits::COPY_DESTINATION,
                                         nri::StageBits::COPY};
constexpr nri::AccessStage kCounterDraw{
    nri::AccessBits::SHADER_RESOURCE_STORAGE, nri::StageBits::FRAGMENT_SHADER};
constexpr nri::AccessStage kCounterRead{nri::AccessBits::COPY_SOURCE,
                                        nri::StageBits::COPY};

// The last access of each slot's counter. It carries over from frame to frame.
nri::AccessStage g_counterAccess[kNumFrames];

void MoveCounter(VideoState &s, u32 slot, const nri::AccessStage &after) {
  s.command_list->Transition(s.occlusion_counter[slot].get(),
                             g_counterAccess[slot], after);
  g_counterAccess[slot] = after;
}

// Creates the slot's counter and readback buffer on first use.
bool CreateSlotBuffers(VideoState &s, u32 slot) {
  if (s.occlusion_counter_view[slot] && s.occlusion_readback[slot])
    return true;

  nri::BufferDesc counter{};
  counter.size = kCounterSize;
  counter.usage = nri::BufferUsageBits::SHADER_RESOURCE_STORAGE;
  counter.byteAddress = true;
  auto buffer = CreateHostBuffer(counter, nri::MemoryLocation::DEVICE,
                                 "occlusion-counter");
  if (!buffer)
    return false;

  nri::BufferViewDesc view{};
  view.buffer = buffer.get();
  view.type = nri::BufferView::STORAGE_BYTE_ADDRESS_BUFFER;
  view.size = kCounterSize;
  auto counter_view = CreateHostBufferView(view, "occlusion-counter");

  nri::BufferDesc readback{};
  readback.size = kCounterSize;
  auto readback_buffer = CreateHostBuffer(
      readback, nri::MemoryLocation::HOST_READBACK, "occlusion-readback");
  if (!counter_view || !readback_buffer)
    return false;

  s.occlusion_counter[slot] = std::move(buffer);
  s.occlusion_counter_view[slot] = std::move(counter_view);
  s.occlusion_readback[slot] = std::move(readback_buffer);
  g_counterAccess[slot] = {nri::AccessBits::NONE, nri::StageBits::NONE};
  return true;
}

} // namespace

void Occlusion::Begin() {
  auto &s = state();
  std::lock_guard lock(s.mutex);
  if (!s.ready || !s.device)
    return;
  BeginCommandList(s);
  if (!s.command_list_open)
    return;

  const u32 slot = s.frame.load(std::memory_order_relaxed);

  if (!CreateSlotBuffers(s, slot))
    return;

  // Read back this slot's last count: its counter->readback copy executed the
  // previous time this slot recorded, and that frame's fence was awaited before
  // this frame began (AdvanceAndWaitReused), so the readback is complete.
  // Latency is kNumFrames frames, and per-slot buffers keep a pipelined frame
  // from clobbering an in-flight copy. All on the render thread.
  if (s.occlusion_result_pending[slot]) {
    s.occlusion_result_pending[slot] = false;
    // The map fails on a lost device. The last count keeps the sun visible.
    const auto &nri = NRIInterface::Get();
    nri::Buffer &readback = *s.occlusion_readback[slot];
    if (const void *mapped = nri.MapBuffer(readback, 0, nri::WHOLE_SIZE)) {
      const u32 count = *static_cast<const u32 *>(mapped);
      nri.UnmapBuffer(readback);
      // The query draws into the host-scaled scene target, so the host scale
      // multiplies the count along with supersampling and MSAA.
      const f32 ss = SceneRenderScale();
      f32 kx = 1.0f;
      f32 ky = 1.0f;
      Output::HostScale(kx, ky);
      f32 oversample = ss * ss * kx * ky;
      oversample *= static_cast<f32>(Video::CvarMSAASampleCount());
      const u32 normalized =
          oversample > 1.0f ? static_cast<u32>(count / oversample + 0.5f) : count;
      s.occlusion_last_count = std::min(normalized, kOcclusionFullCount);
      if (normalized > kOcclusionFullCount)
        if (::bd::cvars::Get().devmode.Get()) {
          REXBD_WARN("occlusion normalized count {} (raw {} / {}x) > {} (slot "
                 "{}), clamped",
                 normalized, count, oversample, kOcclusionFullCount, slot);
        }
    } else {
      REXBD_ERROR("occlusion readback map failed (slot {}), keeping count {}",
               slot, s.occlusion_last_count);
    }
  }

  MoveCounter(s, slot, kCounterClear);
  s.command_list->ZeroBuffer({s.occlusion_counter[slot].get(), 0},
                             kCounterSize);
  MoveCounter(s, slot, kCounterDraw);
  s.command_list->SetRootDescriptor(kOcclusionCounterRoot,
                                    s.occlusion_counter_view[slot].get(), 0);

  s.occlusion_counting = true;
  Video::SetDirtyValue(s.dirtyStates.pipelineState, s.pipelineState.occlusionCounting,
                true);
}

void Occlusion::End() {
  auto &s = state();
  std::lock_guard lock(s.mutex);
  s.occlusion_counting = false;
  Video::SetDirtyValue(s.dirtyStates.pipelineState, s.pipelineState.occlusionCounting,
                false);
  const u32 slot = s.frame.load(std::memory_order_relaxed);
  if (!s.ready || !s.command_list_open || !s.occlusion_counter[slot] ||
      !s.occlusion_readback[slot]) {
    return;
  }
  // Copy the counted samples into this slot's readback buffer, mapped the next
  // time this slot records (Begin).
  MoveCounter(s, slot, kCounterRead);
  s.command_list->CopyBuffer({s.occlusion_readback[slot].get(), 0},
                             {s.occlusion_counter[slot].get(), 0},
                             kCounterSize);
  s.occlusion_result_pending[slot] = true;
}

u32 Occlusion::Count() { return state().occlusion_last_count; }

nri::ShaderDesc Occlusion::CountPS() {
  return {.stage = nri::StageBits::FRAGMENT_SHADER,
          .bytecode = REBLUE_BLOB_SYMBOL(pfx_occlusion_count_ps),
          .size = sizeof(REBLUE_BLOB_SYMBOL(pfx_occlusion_count_ps)),
          .entryPointName = "main"};
}

} // namespace bd::gpu
