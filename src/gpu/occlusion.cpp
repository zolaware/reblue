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

#include "core/logging.h"
#include "gpu/backend.h"
#include "gpu/frame.h"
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

void MoveCounter(FrameSlot &slot, const nri::AccessStage &after) {
  slot.command_list.Transition(slot.occlusion_counter.get(),
                               slot.occlusion_counter_access, after);
  slot.occlusion_counter_access = after;
}

// Creates the slot's counter and readback buffer on first use.
bool CreateSlotBuffers(FrameSlot &slot) {
  if (slot.occlusion_counter_view && slot.occlusion_readback)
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

  slot.occlusion_counter = std::move(buffer);
  slot.occlusion_counter_view = std::move(counter_view);
  slot.occlusion_readback = std::move(readback_buffer);
  slot.occlusion_counter_access = {nri::AccessBits::NONE,
                                   nri::StageBits::NONE};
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

  FrameSlot &slot = s.RecordingSlot();
  if (!CreateSlotBuffers(slot))
    return;

  // Read back this slot's last count: its counter->readback copy executed the
  // previous time this slot recorded, and that frame's fence was awaited before
  // this frame began (AdvanceFrame), so the readback is complete.
  // Latency is kNumFrames frames, and per-slot buffers keep a pipelined frame
  // from clobbering an in-flight copy. All on the render thread.
  if (slot.occlusion_result_pending) {
    slot.occlusion_result_pending = false;
    // The map fails on a lost device. The last count keeps the sun visible.
    const auto &nri = NRIInterface::Get();
    nri::Buffer &readback = *slot.occlusion_readback;
    if (const void *mapped = nri.MapBuffer(readback, 0, nri::WHOLE_SIZE)) {
      const u32 count = *static_cast<const u32 *>(mapped);
      nri.UnmapBuffer(readback);
      // The query draws into the host-scaled scene target, so the host scale
      // multiplies the count along with supersampling. MSAA does not, but it
      // counts edge pixels whole and pixels on the quad's diagonal twice, so a
      // visible sun can exceed the full count.
      const f32 ss = SceneRenderScale();
      f32 kx = 1.0f;
      f32 ky = 1.0f;
      Output::HostScale(kx, ky);
      const f32 oversample = ss * ss * kx * ky;
      const u32 normalized =
          oversample > 1.0f ? static_cast<u32>(count / oversample + 0.5f) : count;
      s.occlusion_last_count = std::min(normalized, kOcclusionFullCount);
    } else {
      REXBD_ERROR("occlusion readback map failed (slot {}), keeping count {}",
               s.recording_slot(), s.occlusion_last_count);
    }
  }

  MoveCounter(slot, kCounterClear);
  s.command_list->ZeroBuffer({slot.occlusion_counter.get(), 0}, kCounterSize);
  MoveCounter(slot, kCounterDraw);
  s.command_list->SetRootDescriptor(kOcclusionCounterRoot,
                                    slot.occlusion_counter_view.get(), 0);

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
  FrameSlot &slot = s.RecordingSlot();
  if (!s.ready || !s.command_list_open || !slot.occlusion_counter ||
      !slot.occlusion_readback) {
    return;
  }
  // Copy the counted samples into this slot's readback buffer, mapped the next
  // time this slot records (Begin).
  MoveCounter(slot, kCounterRead);
  s.command_list->CopyBuffer({slot.occlusion_readback.get(), 0},
                             {slot.occlusion_counter.get(), 0}, kCounterSize);
  slot.occlusion_result_pending = true;
}

u32 Occlusion::Count() { return state().occlusion_last_count; }

nri::ShaderDesc Occlusion::CountPS() {
  return ShaderStage(nri::StageBits::FRAGMENT_SHADER,
                     REBLUE_SHADER_BLOB(pfx_occlusion_count_ps));
}

} // namespace bd::gpu
