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
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <rex/platform/perf.h>

#include "core/logging.h"
#include "core/mem.h"
#include "gpu/backend.h"
#include "gpu/constant_buffers.h"
#include "gpu/gpu_profiling.h"
#include "gpu/host_heap.h"
#include "gpu/native_texture_mirror.h"
#include "gpu/nri_interface.h"
#include "gpu/reflection_visibility.h"
#include "gpu/surface_registry.h"

namespace bd::gpu {

namespace {

void BindListState(VideoState &s) {
  CommandList &cmd = *s.command_list;
  cmd.SetPipelineLayout(*s.pipeline_layout);
  for (u32 i = 0; i < kTextureSetCount; ++i)
    cmd.SetDescriptorSet(i, s.texture_slots.Set());
  cmd.SetDescriptorSet(kSamplerSetIndex, s.sampler_slots.Set());
  nri::Descriptor *counter = s.RecordingSlot().occlusion_counter_view.get();
  if (s.occlusion_counting && counter)
    cmd.SetRootDescriptor(kOcclusionCounterRoot, counter, 0);
  s.dirtyStates = DirtyStates(true);
  s.current_pso = nullptr;
  InvalidateConstantBindings();
}

void BeginOpenEventsLocked(VideoState &s) {
  for (const std::string &name : s.open_events)
    s.command_list->BeginEvent(name.c_str());
}

} // namespace

bool BeginCommandList(VideoState &s) {
  if (s.command_list_open)
    return true;
  if (s.shutting_down.load(std::memory_order_acquire))
    return false;
  if (!s.pipeline_layout)
    return false;
  const u32 cur = s.recording_slot();
  s.command_list = &s.slots[cur].command_list;
  if (!s.command_list->Begin(*s.descriptor_pool)) {
    if (!CheckDeviceRemoved("command list begin"))
      REXBD_ERROR("Command list begin failed (slot {})", cur);
    return false;
  }
  s.draw_framebuffer_bound = false;
  s.last_resolved_dst = nullptr;
  BeginOpenEventsLocked(s);
  for (u32 i = 0; i < kNullTextureDescriptorCount; ++i) {
    s.command_list->Transition(s.null_textures[i].get(),
                               s.null_texture_states[i], kStateShaderRead);
  }
  BindListState(s);
  GPUFrameTimer::Get().Begin(*s.command_list);
  ReflectionVisibility::Get().BeginList(*s.command_list, cur);
  s.command_list_open = true;
#if defined(REXGLUE_ENABLE_PROFILING) && defined(REBLUE_D3D12)
  SetGPUProfilerCommandList(s.command_list->Buffer());
#endif
  return true;
}

void Video::QueueResourceDestroy(u32 guest_va, ResourceType type) {
  if (type == ResourceType::VertexShader || type == ResourceType::PixelShader ||
      type == ResourceType::VertexDeclaration) {
    return;
  }
  if (type == ResourceType::RenderTarget ||
      type == ResourceType::DepthStencil) {
    auto *surface = HostResourceHeap::FromGuest<GuestTexture>(guest_va);
    if (surface && surface->registered)
      return;
  }
  state().deferred_destroy.Queue(RetireSlot(), guest_va, type);
}

u32 Video::RetireSlot() {
  const auto &s = state();
  const u32 slot = s.frame.load(std::memory_order_acquire);
  const bool reclaiming =
      s.reclaiming_slot.load(std::memory_order_relaxed) ==
      static_cast<i32>(slot);
  return reclaiming ? (slot + kNumFrames - 1) % kNumFrames : slot;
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

void DrainSlot(VideoState &s, u32 slot) {
  DrainTextureBacklog(s);
  SurfaceRegistry::Tick();
  DestroyResources(s.deferred_destroy.Take(slot));
  {
    REX_PROFILE_SCOPE("DrainNativeMirrors");
    DrainEvictedMirrors(slot);
  }
  s.reclaiming_slot.store(-1, std::memory_order_release);
}

} // namespace

void FrameSlot::ReleaseRetiredLocked(VideoState &s) {
  retired_views.clear();
  for (NRIPtr<nri::Texture> &texture : retired_textures)
    s.texture_free_backlog.push_back(std::move(texture));
  retired_textures.clear();
  retired_buffers.clear();
  for (const RetiredDescriptor &d : retired_descriptors) {
    s.texture_slots.Write(d.slot, s.null_texture_views[d.null_index].get());
    s.texture_slots.Free(d.slot);
  }
  retired_descriptors.clear();
}

void DrainAllSlots(VideoState &s) {
  for (u32 slot = 0; slot < kNumFrames; ++slot)
    DrainSlot(s, slot);
  std::lock_guard lock(s.mutex);
  for (FrameSlot &slot : s.slots)
    slot.ReleaseRetiredLocked(s);
  s.texture_free_backlog.clear();
}

namespace {

// Returns once the GPU reached the slot's value or the device is lost.
void WaitSubmitted(VideoState &s, FrameSlot &slot) {
  slot.submitted = false;
  const auto &nri = NRIInterface::Get();
  const auto reached = [&] {
    const u64 completed = nri.GetFenceValue(*s.frame_fence);
    return completed != UINT64_MAX && completed >= slot.fence_value;
  };
  while (!reached()) {
    if (DeviceIsLost())
      return;
    // Gives up after 5 seconds.
    nri.Wait(*s.frame_fence, slot.fence_value);
    if (reached() || CheckDeviceRemoved("frame fence wait"))
      return;
  }
}

} // namespace

void AdvanceFrame(VideoState &s, std::unique_lock<std::mutex> &lock) {
  const u32 slot = s.next_frame;
  s.reclaiming_slot.store(static_cast<i32>(slot), std::memory_order_relaxed);
  s.frame.store(slot, std::memory_order_release);
  s.next_frame = (slot + 1) % kNumFrames;
  FrameSlot &next = s.slots[slot];
  s.command_list = &next.command_list;
  if (next.submitted) {
    REX_PROFILE_SCOPE("WaitFence");
    WaitSubmitted(s, next);
    GPUFrameTimer::Get().Collect(slot);
    ReflectionVisibility::Get().Collect(slot);
#if defined(REXGLUE_ENABLE_PROFILING) && defined(REBLUE_D3D12)
    if (auto *ctx = GPUProfilerCtx()) {
      TracyD3D12NewFrame(ctx);
      TracyD3D12Collect(ctx);
    }
#endif
  }
  next.ReleaseRetiredLocked(s);
  ResetFrame(slot);
  lock.unlock();
  REX_PROFILE_SCOPE("DrainSlot");
  DrainSlot(s, slot);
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

bool SubmitOpenListLocked(VideoState &s, const SwapChainImage *image) {
  if (!s.command_list_open)
    return false;
  const u32 cur = s.recording_slot();
  FrameSlot &slot = s.slots[cur];
  EndOpenEventsLocked(s);
  s.command_list_open = false;
  if (!s.command_list->End()) {
    if (!CheckDeviceRemoved("command list end"))
      REXBD_ERROR("Command list end failed (slot {})", cur);
    return false;
  }

  REX_PROFILE_SCOPE("Submit");
  const nri::CommandBuffer *buffer = s.command_list->Buffer();
  const u64 value = s.last_submitted_value + 1;
  const nri::FenceSubmitDesc acquire{slot.acquire_semaphore.get(), 0,
                                     nri::StageBits::COLOR_ATTACHMENT};
  const nri::FenceSubmitDesc signals[] = {
      {s.frame_fence.get(), value, nri::StageBits::ALL},
      {image ? image->release.get() : nullptr, 0, nri::StageBits::ALL},
  };
  nri::QueueSubmitDesc submit{};
  submit.waitFences = &acquire;
  submit.waitFenceNum = image ? 1 : 0;
  submit.commandBuffers = &buffer;
  submit.commandBufferNum = 1;
  submit.signalFences = signals;
  submit.signalFenceNum = image ? 2 : 1;
  const nri::Result result =
      NRIInterface::Get().QueueSubmit(*s.queue, submit);
  if (result != nri::Result::SUCCESS) {
    const char *context = image ? "present submit" : "submit";
    if (!ReportDeviceLostResult(result, context) &&
        !CheckDeviceRemoved(context))
      REXBD_ERROR("Queue submit failed (slot {}, {})", cur, context);
    return false;
  }
  s.last_submitted_value = value;
  slot.fence_value = value;
  slot.submitted = true;
  return true;
}

void WaitSubmittedLists(VideoState &s) {
  if (!s.queue || !s.frame_fence)
    return;
  for (FrameSlot &slot : s.slots) {
    if (slot.submitted)
      WaitSubmitted(s, slot);
  }
}

namespace {

void DetachMirrorsLocked(VideoState &s, GuestTexture *dead) {
  if (s.render_target == dead)
    s.render_target = nullptr;
  if (s.depth_stencil == dead)
    s.depth_stencil = nullptr;
  if (s.last_drawn_rt == dead)
    s.last_drawn_rt = nullptr;
  if (s.fullscreen_chain_head == dead)
    s.fullscreen_chain_head = nullptr;
  if (s.last_resolved_dst == dead)
    s.last_resolved_dst = nullptr;
  for (u32 i = 0; i < 16; ++i) {
    if (s.textures[i] == dead)
      s.BindTextureSlot(i, nullptr);
  }
  if (dead->mappedMemory) {
    bd::mem::SystemFree(dead->mappedMemory);
    dead->mappedMemory = 0;
  }
  s.draw_framebuffer_bound = false;
}

void DrainResolveLinksLocked(VideoState &s, GuestTexture *tex,
                             bool aliasable_only) {
  MaterializeOutboundLocked(s, tex, aliasable_only);
  DetachSourceSurfaceLocked(s, tex);
  for (GuestTexture *dst : tex->destinationTextures) {
    if (dst && dst->sourceSurface == tex) {
      if (s.ready && !s.shutting_down.load(std::memory_order_acquire) &&
          !dst->pendingDestroy) {
        REXBD_WARN_FIRST(8, "unmaterialized resolve link into {}x{} fmt={} dropped "
                            "(content lost)",
                         dst->width, dst->height, u32(dst->format));
      }
      dst->SetSourceSurface(nullptr);
    }
  }
  tex->destinationTextures.clear();
}

void DestroyResource(u32 guest_va, ResourceType type) {
  void *host = bd::mem::at<u8>(guest_va);
  switch (type) {
  case ResourceType::Texture:
  case ResourceType::VolumeTexture:
  case ResourceType::RenderTarget:
  case ResourceType::DepthStencil: {
    auto *tex = static_cast<GuestTexture *>(host);
    tex->ForgetPromoted();
    Video::NotifyTextureDestroyed(tex);
    tex->ParkGPUObjects();
    HostResourceHeap::Free(tex);
    break;
  }
  case ResourceType::VertexBuffer:
  case ResourceType::IndexBuffer: {
    auto *buf = static_cast<GuestBuffer *>(host);
    if (buf->buffer) {
      Video::ScrubBufferBindings(buf->buffer.get());
      Video::ParkBufferUntilFence(std::move(buf->buffer));
    }
    if (buf->ownsMirror && buf->guestMirrorVa) {
      bd::mem::SystemFree(buf->guestMirrorVa);
    }
    HostResourceHeap::Free(buf);
    break;
  }
  case ResourceType::SurfaceLevel:
    HostResourceHeap::Free(static_cast<GuestSurfaceLevel *>(host));
    break;
  // Only Video::DetachTitle destroys these. The engine never releases them.
  case ResourceType::VertexShader:
  case ResourceType::PixelShader:
    HostResourceHeap::Free(static_cast<GuestShader *>(host));
    break;
  case ResourceType::VertexDeclaration:
    HostResourceHeap::Free(static_cast<GuestVertexDeclaration *>(host));
    break;
  }
}

} // namespace

void DestroyResources(std::span<const ResourceEntry> entries) {
  REX_PROFILE_SCOPE("DestroyResources");
  for (const ResourceEntry &entry : entries) {
    if (!IsTexture(entry.type))
      continue;
    if (auto *tex = HostResourceHeap::FromGuest<GuestTexture>(entry.guest_va))
      tex->pendingDestroy = true;
  }
  for (const ResourceEntry &entry : entries) {
    state().deferred_destroy.Done(entry.guest_va);
    DestroyResource(entry.guest_va, entry.type);
  }
}

void Video::ParkTextureUntilFenceLocked(NRIPtr<nri::Texture> tex) {
  if (!tex)
    return;
  auto &s = state();
  if (s.command_list)
    s.command_list->RemoveTarget(tex.get());
  s.RecordingSlot().retired_textures.push_back(std::move(tex));
}

void Video::ParkTextureUntilFenceLocked(NRIPtr<nri::Descriptor> view) {
  if (!view)
    return;
  auto &s = state();
  s.RecordingSlot().retired_views.push_back(std::move(view));
}

void Video::ParkBufferUntilFence(NRIPtr<nri::Buffer> buffer) {
  if (!buffer)
    return;
  auto &s = state();
  std::lock_guard lock(s.mutex);
  s.RecordingSlot().retired_buffers.push_back(std::move(buffer));
}

void RetireTextureBindingsLocked(VideoState &s, GuestTexture *dead) {
  ReleaseTextureSRVLocked(s, dead);
  if (dead->companion2D) {
    ReleaseTextureSRVLocked(s, dead->companion2D.get());
  }
  if (dead->companionCube) {
    ReleaseTextureSRVLocked(s, dead->companionCube.get());
  }
}

void Video::RetireTextureBindings(GuestTexture *tex) {
  if (!tex)
    return;
  auto &s = state();
  std::lock_guard lock(s.mutex);
  RetireTextureBindingsLocked(s, tex);
  DrainResolveLinksLocked(s, tex, /*aliasable_only=*/true);
  s.draw_framebuffer_bound = false;
}

void Video::NotifyTextureDestroyed(GuestTexture *dead) {
  if (!dead)
    return;
  auto &s = state();
  std::lock_guard lock(s.mutex);
  RetireTextureBindingsLocked(s, dead);
  DrainResolveLinksLocked(s, dead, /*aliasable_only=*/true);
  DetachMirrorsLocked(s, dead);
}

void Video::ReissueSurface(GuestTexture *surface) {
  if (!surface)
    return;
  auto &s = state();
  std::lock_guard lock(s.mutex);
  DrainResolveLinksLocked(s, surface, /*aliasable_only=*/false);
}

} // namespace bd::gpu
