/**
 * @file    gpu/frame_ring.cpp
 * @brief   The kNumFrames command list ring: opening a list on the recording
 *          slot, retiring resources against it, and advancing past its fence.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "gpu/frame.h"

#include <atomic>
#include <cstddef>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

#include <rex/platform/perf.h>

#include "core/logging.h"
#include "gpu/backend.h"
#include "gpu/constant_buffers.h"
#include "gpu/frame_gpu_timer.h"
#include "gpu/gpu_profiling.h"
#include "gpu/host_resource_heap.h"
#include "gpu/native_texture_mirror.h"
#include "gpu/nri_interface.h"
#include "gpu/physical_buffers.h"
#include "gpu/reflection_visibility.h"
#include "gpu/surface_registry.h"

namespace bd::gpu {

namespace {

void BindListState(VideoState &s, u32 slot) {
  CommandList &cmd = *s.command_list;
  cmd.SetPipelineLayout(*s.pipeline_layout);
  for (u32 i = 0; i < kTextureSetCount; ++i)
    cmd.SetDescriptorSet(i, s.texture_descriptor_set);
  cmd.SetDescriptorSet(kSamplerSetIndex, s.sampler_descriptor_set);
  if (s.occlusion_counting && s.occlusion_counter_view[slot]) {
    cmd.SetRootDescriptor(kOcclusionCounterRoot,
                          s.occlusion_counter_view[slot].get(), 0);
  }
  s.dirtyStates = DirtyStates(true);
  s.current_pso = nullptr;
  InvalidateConstantBindings();
}

} // namespace

void BeginCommandList(VideoState &s) {
  if (s.command_list_open)
    return;
  if (s.shutting_down.load(std::memory_order_acquire))
    return;
  if (!s.pipeline_layout)
    return;
  const u32 cur = s.frame.load(std::memory_order_relaxed);
  s.command_list = &s.command_lists[cur];
  if (!s.command_list->Begin(*s.descriptor_pool)) {
    if (!CheckDeviceRemoved("command list begin"))
      REXBD_ERROR("Command list begin failed (slot {})", cur);
    return;
  }
  s.draw_framebuffer_bound = false;
  s.last_resolved_dst = nullptr;
  BeginOpenEventsLocked(s);
  for (u32 i = 0; i < kNullTextureDescriptorCount; ++i) {
    s.command_list->Transition(s.null_textures[i].get(),
                               s.null_texture_states[i], kStateShaderRead);
  }
  BindListState(s, cur);
  GpuTimerBegin(*s.command_list);
  ReflectionVisibility::Get().BeginList(*s.command_list, cur);
  s.command_list_open = true;
#if defined(REXGLUE_ENABLE_PROFILING) && defined(REBLUE_D3D12)
  SetGPUProfilerCommandList(s.command_list->Buffer());
#endif
}

void Video::OpenCommandListLocked() { BeginCommandList(state()); }

bd::gpu::CommandList *Video::CommandList() { return state().command_list; }

namespace {
std::mutex g_destroy_pending_mutex;
std::unordered_set<u32> g_destroy_pending;
} // namespace

void Video::QueueResourceDestroy(u32 guest_va, ResourceType type) {
  if (type == ResourceType::VertexShader || type == ResourceType::PixelShader ||
      type == ResourceType::VertexDeclaration) {
    return;
  }
  auto &s = state();
  {
    std::lock_guard lock(g_destroy_pending_mutex);
    if (!g_destroy_pending.insert(guest_va).second)
      return;
  }
  if (type == ResourceType::RenderTarget ||
      type == ResourceType::DepthStencil) {
    auto *surface = HostResourceHeap::FromGuest<GuestTexture>(guest_va);
    if (surface && surface->registered) {
      std::lock_guard lock(g_destroy_pending_mutex);
      g_destroy_pending.erase(guest_va);
      return;
    }
  }
  s.deferred_destroy[Video::RetireSlot("guest resource")].Queue(guest_va, type);
}

u32 Video::RetireSlot(const char *what) {
  auto &s = state();
  const u32 slot = s.frame.load(std::memory_order_relaxed);
  if (static_cast<i32>(slot) ==
      s.reclaiming_slot.load(std::memory_order_relaxed)) {
    static std::atomic<u32> s_hits{0};
    const u32 n = s_hits.fetch_add(1, std::memory_order_relaxed);
    if (n < 16 || (n & 0xFF) == 0) {
      REXBD_WARN("retire-race #{} {} parked into slot {} while it is being "
              "reclaimed, freed with no fence covering it",
              n, what, slot);
    }
  }
  return slot;
}

namespace {

constexpr size_t kTextureFreesPerDrain = 24;
constexpr size_t kTextureBacklogFlushAll = 512;

void DrainTextureBacklog(VideoState &s) {
  std::vector<NRIPtr<nri::Texture>> batch;
  {
    std::lock_guard lock(s.mutex);
    const size_t pending = s.texture_free_backlog.size();
    if (!pending)
      return;
    if (pending > kTextureBacklogFlushAll) {
      REXBD_WARN_FIRST(8, "texture free backlog reached {}, flushing it in one drain",
                       pending);
    }
    const size_t take =
        pending > kTextureBacklogFlushAll
            ? pending
            : (pending < kTextureFreesPerDrain ? pending
                                               : kTextureFreesPerDrain);
    batch.reserve(take);
    for (size_t i = 0; i < take; ++i) {
      batch.push_back(std::move(s.texture_free_backlog[i]));
    }
    const auto first = s.texture_free_backlog.begin();
    s.texture_free_backlog.erase(
        first, first + static_cast<std::ptrdiff_t>(take));
  }
  REX_PROFILE_SCOPE("DrainTextureBacklog");
  batch.clear();
}

} // namespace

void DrainSlot(VideoState &s, u32 slot) {
  {
    std::lock_guard lock(s.mutex);
    s.texture_view_graveyard[slot].clear();
    for (auto &tex : s.texture_graveyard[slot])
      s.texture_free_backlog.push_back(std::move(tex));
    s.texture_graveyard[slot].clear();
    s.buffer_graveyard[slot].clear();
    DrainDescriptorSlotsLocked(s, slot);
    s.reclaiming_slot.store(-1, std::memory_order_relaxed);
  }
  DrainTextureBacklog(s);
  SurfaceRegistry::Tick();
  auto dead = s.deferred_destroy[slot].Take();
  for (const auto &d : dead) {
    if (d.type == ResourceType::Texture ||
        d.type == ResourceType::VolumeTexture ||
        d.type == ResourceType::RenderTarget ||
        d.type == ResourceType::DepthStencil) {
      if (auto *t = HostResourceHeap::FromGuest<GuestTexture>(d.guest_va)) {
        t->pendingDestroy = true;
      }
    }
  }
  {
    REX_PROFILE_SCOPE("DestroyResources");
    for (const auto &d : dead) {
      {
        std::lock_guard lock(g_destroy_pending_mutex);
        g_destroy_pending.erase(d.guest_va);
      }
      DestroyResourceNow(d.guest_va, d.type);
    }
  }
  {
    REX_PROFILE_SCOPE("DrainNativeMirrors");
    DrainEvictedMirrors(slot);
  }
  {
    REX_PROFILE_SCOPE("DrainPhysGraveyard");
    DrainBufferGraveyard(slot);
  }
}

void DrainAllSlots(VideoState &s) {
  for (u32 slot = 0; slot < kNumFrames; ++slot)
    DrainSlot(s, slot);
  std::lock_guard lock(s.mutex);
  for (u32 slot = 0; slot < kNumFrames; ++slot) {
    s.texture_view_graveyard[slot].clear();
    s.texture_graveyard[slot].clear();
    s.buffer_graveyard[slot].clear();
    DrainDescriptorSlotsLocked(s, slot);
  }
  s.texture_free_backlog.clear();
}

void ResetPendingDestroys(VideoState &s) {
  {
    std::lock_guard lock(g_destroy_pending_mutex);
    g_destroy_pending.clear();
  }
  for (DeferredDestroyQueue &queue : s.deferred_destroy)
    (void)queue.Take();
}

namespace {

// Returns once the GPU reached the value or the device is lost.
void WaitForValue(VideoState &s, u64 value) {
  const auto &nri = NRIInterface::Get();
  const auto reached = [&] {
    const u64 completed = nri.GetFenceValue(*s.frame_fence);
    return completed != UINT64_MAX && completed >= value;
  };
  while (!reached()) {
    if (DeviceIsLost())
      return;
    // Gives up after 5 seconds.
    nri.Wait(*s.frame_fence, value);
    if (reached() || CheckDeviceRemoved("frame fence wait"))
      return;
    // A Vulkan fence never reports a loss.
    if (g_vulkan) {
      const nri::Result idle = nri.QueueWaitIdle(s.queue);
      if (ReportDeviceLostResult(idle, "frame fence wait"))
        return;
    }
  }
}

} // namespace

void AdvanceAndWaitReused(VideoState &s) {
  const u32 slot = s.next_frame;
  s.reclaiming_slot.store(static_cast<i32>(slot), std::memory_order_relaxed);
  s.frame.store(slot, std::memory_order_relaxed);
  s.next_frame = (slot + 1) % kNumFrames;
  s.command_list = &s.command_lists[slot];
  if (s.command_list_submitted[slot]) {
    WaitForValue(s, s.slot_fence_value[slot]);
    s.command_list_submitted[slot] = false;
    GpuTimerCollect(slot);
    ReflectionVisibility::Get().Collect(slot);
#if defined(REXGLUE_ENABLE_PROFILING) && defined(REBLUE_D3D12)
    if (auto *ctx = GPUProfilerCtx()) {
      TracyD3D12NewFrame(ctx);
      TracyD3D12Collect(ctx);
    }
#endif
  }
  ResetFrame(slot);
}

void BeginOpenEventsLocked(VideoState &s) {
  for (const std::string &name : s.open_events)
    s.command_list->BeginEvent(name.c_str());
}

void EndOpenEventsLocked(VideoState &s) {
  if (!s.command_list_open)
    return;
  for (size_t i = 0; i < s.open_events.size(); ++i)
    s.command_list->EndEvent();
}

namespace {

void PushEventLocked(VideoState &s, std::string_view name) {
  s.open_events.emplace_back(name);
  if (s.command_list_open)
    s.command_list->BeginEvent(s.open_events.back().c_str());
}

void PopEventLocked(VideoState &s) {
  if (s.open_events.empty())
    return;
  s.open_events.pop_back();
  if (s.command_list_open)
    s.command_list->EndEvent();
}

} // namespace

EventScopeLocked::EventScopeLocked(VideoState &s, std::string_view name)
    : s_(s) {
  if (!s.events_enabled.load(std::memory_order_relaxed))
    return;
  PushEventLocked(s, name);
  pushed_ = true;
}

EventScopeLocked::~EventScopeLocked() {
  if (pushed_)
    PopEventLocked(s_);
}

void Video::BeginEvent(std::string_view name) {
  auto &s = state();
  if (!s.events_enabled.load(std::memory_order_relaxed))
    return;
  std::lock_guard lock(s.mutex);
  PushEventLocked(s, name);
}

void Video::EndEvent() {
  auto &s = state();
  if (!s.events_enabled.load(std::memory_order_relaxed))
    return;
  std::lock_guard lock(s.mutex);
  PopEventLocked(s);
}

bool Video::EventsEnabled() {
  return state().events_enabled.load(std::memory_order_relaxed);
}

void SubmitOpenListLocked(VideoState &s) {
  if (!s.command_list_open)
    return;
  const u32 cur = s.frame.load(std::memory_order_relaxed);
  EndOpenEventsLocked(s);
  s.command_list_open = false;
  if (!s.command_list->End()) {
    if (!CheckDeviceRemoved("command list end"))
      REXBD_ERROR("Command list end failed (slot {})", cur);
    return;
  }

  // The swap chain semaphores belong to the list that presents.
  const nri::CommandBuffer *buffer = s.command_list->Buffer();
  const u64 value = s.last_submitted_value + 1;
  const nri::FenceSubmitDesc signal{s.frame_fence.get(), value,
                                    nri::StageBits::ALL};
  nri::QueueSubmitDesc submit{};
  submit.commandBuffers = &buffer;
  submit.commandBufferNum = 1;
  submit.signalFences = &signal;
  submit.signalFenceNum = 1;
  const nri::Result result =
      NRIInterface::Get().QueueSubmit(*s.queue, submit);
  if (result != nri::Result::SUCCESS) {
    if (!ReportDeviceLostResult(result, "submit") &&
        !CheckDeviceRemoved("submit"))
      REXBD_ERROR("Queue submit failed (slot {})", cur);
    return;
  }
  s.last_submitted_value = value;
  s.slot_fence_value[cur] = value;
  s.command_list_submitted[cur] = true;
}

void WaitSubmittedLists(VideoState &s) {
  if (!s.queue || !s.frame_fence)
    return;
  for (u32 i = 0; i < kNumFrames; ++i) {
    if (!s.command_list_submitted[i])
      continue;
    WaitForValue(s, s.slot_fence_value[i]);
    s.command_list_submitted[i] = false;
  }
}

} // namespace bd::gpu
