/**
 * @file    gpu/device_shutdown.cpp
 * @brief   Shutting the host device down, and detaching and resetting the
 *          renderer between title launches.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "gpu/device.h"

#include <chrono>
#include <mutex>
#include <thread>

#include "core/logging.h"
#include "gpu/constant_buffers.h"
#include "gpu/frame.h"
#include "gpu/host_heap.h"
#include "gpu/native_texture_mirror.h"
#include "gpu/physical_buffers.h"
#include "gpu/pipeline/pipeline_cache.h"
#include "gpu/pipeline/pipeline_precache.h"
#include "gpu/reflection_visibility.h"
#include "gpu/surface_registry.h"
#include "gpu/vertex_declaration.h"

namespace bd::gpu {

namespace {

// Bounded, since a thread terminated while it held s.mutex leaves it held.
bool LockRenderer(std::unique_lock<std::mutex> &lock) {
  using Clock = std::chrono::steady_clock;
  const auto deadline = Clock::now() + std::chrono::milliseconds(250);
  while (!lock.try_lock()) {
    if (Clock::now() >= deadline)
      return false;
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  return true;
}

void ResetVideoStateLocked(VideoState &s) {
  s.ready = false;
  if (s.command_list_open && s.command_list) {
    EndOpenEventsLocked(s);
    s.command_list->End();
    s.command_list_open = false;
  }
  static_cast<DrawState &>(s) = DrawState{};
  GuestTexture::MarkStateChanged();
  for (FrameSlot &slot : s.slots)
    slot.occlusion_result_pending = false;
  (void)ReflectionVisibility::Get().HiddenLocked(nullptr);
}

} // namespace

void Video::BeginShutdown() {
  // No lock, since a thread inside Present can hold it while waiting for this
  // thread.
  state().shutting_down.store(true, std::memory_order_release);
}

void Video::Shutdown() {
  PipelinePrecache::Get().Flush();
  PipelinePrecache::Get().Stop();

  auto &s = state();

#if !defined(REBLUE_D3D12)
  PipelineCache::Get().ShutdownVulkanCache();
#endif

  std::unique_lock lock(s.mutex, std::defer_lock);
  if (!LockRenderer(lock)) {
    REXBD_WARN("Shutdown: renderer busy, skipping GPU drain");
    return;
  }

  s.ready = false;

  // Fences never signal on a removed device.
  if (DeviceIsLost()) {
    REXBD_WARN("Shutdown: device lost, skipping GPU drain");
    return;
  }

  if (s.command_list_open && s.command_list) {
    EndOpenEventsLocked(s);
    s.command_list->End();
    s.command_list_open = false;
  }

  WaitSubmittedLists(s);

  // The image views go before the swap chain that holds their textures.
  // Everything else is left for process teardown.
  s.swap_chain.images.clear();
  s.swap_chain.chain.reset();
  for (FrameSlot &slot : s.slots)
    slot.acquire_semaphore.reset();
}

void Video::DetachTitle() {
  auto &s = state();
  if (!s.device)
    return;
  // The compiler threads read the shaders destroyed below.
  PipelinePrecache::Get().Suspend();
  {
    std::unique_lock lock(s.mutex, std::defer_lock);
    if (!LockRenderer(lock)) {
      REXBD_WARN("DetachTitle: renderer busy, title GPU objects left alive");
      return;
    }
    // Cleared before any destroy, since a drained resolve link records a copy
    // while it is set.
    s.ready = false;
    s.sun_shadow_near = {};
    if (DeviceIsLost()) {
      REXBD_WARN("DetachTitle: device lost, title GPU objects left alive");
      return;
    }
    SubmitOpenListLocked(s);
    WaitSubmittedLists(s);
  }

  DrainAllSlots(s);
  SurfaceRegistry::Clear();
  EvictAllNativeTextures();
  DestroyResources(HostResourceHeap::Entries());
  DrainAllSlots(s);
}

void Video::Reset() {
  auto &s = state();
  {
    std::unique_lock lock(s.mutex, std::defer_lock);
    if (LockRenderer(lock))
      ResetVideoStateLocked(s);
    else
      REXBD_WARN("Reset: renderer busy, device state left in place");
  }
  {
    std::lock_guard lock(s.promoted_mutex);
    s.promoted.clear();
  }
  s.deferred_destroy.Clear();
  HostResourceHeap::Reset();
  HostHeap::Get().Shutdown();
  PipelineCache::Get().Reset();
  PipelinePrecache::Get().Reset();
  ResetShaderCacheEntries();
  ResetVertexDeclarations();
  ResetBeginVertices();
  PhysicalBuffers::Get().Reset();
  ResetConstantShadows();
  SetAlphaThreshold(0.0f);
  SetColorWriteOverride(-1);
}

} // namespace bd::gpu
