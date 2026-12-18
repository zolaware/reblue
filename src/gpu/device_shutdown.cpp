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

#include <plume_render_interface.h>

#include "core/logging.h"
#include "gpu/constant_buffers.h"
#include "gpu/frame.h"
#include "gpu/host_heap.h"
#include "gpu/host_resource_heap.h"
#include "gpu/native_texture_mirror.h"
#include "gpu/physical_buffers.h"
#include "gpu/pipeline/pipeline_cache.h"
#include "gpu/pipeline/pso_precache.h"
#include "gpu/pipeline/pso_predictor.h"
#include "gpu/pipeline/pso_recorder.h"
#include "gpu/pipeline/vulkan_pipeline_cache.h"
#include "gpu/surface_registry.h"
#include "gpu/vertex_declaration.h"

namespace bd::gpu {

namespace {

// Bounded. A ReX thread terminated while it held s.mutex leaves it held, and
// skipping the drain beats a shutdown that hangs.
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

bool IsTextureType(ResourceType type) {
  return type == ResourceType::Texture ||
         type == ResourceType::VolumeTexture ||
         type == ResourceType::RenderTarget ||
         type == ResourceType::DepthStencil;
}

void ResetVideoStateLocked(VideoState &s) {
  s.ready = false;
  if (s.command_list_open && s.command_list) {
    EndOpenEventsLocked(s);
    s.command_list->end();
    s.command_list_open = false;
  }
  s.open_events.clear();
  s.render_target = nullptr;
  s.depth_stencil = nullptr;
  s.back_buffer_surface = nullptr;
  s.last_drawn_rt = nullptr;
  s.scene_depth = nullptr;
  s.last_resolved_dst = nullptr;
  s.fullscreen_chain_head = nullptr;
  s.prefiltered_slot0 = nullptr;
  s.bound_fb_rt = nullptr;
  s.bound_fb_ds = nullptr;
  s.draw_framebuffer_bound = false;
  s.sources_transitioned = false;
  for (u32 i = 0; i < 16; ++i)
    s.BindTextureSlot(i, nullptr);
  s.vertex_shader = nullptr;
  s.pixel_shader = nullptr;
  s.vertex_declaration = nullptr;
  s.index_buffer = nullptr;
  for (plume::RenderVertexBufferView &view : s.vertex_views)
    view = plume::RenderVertexBufferView{};
  s.index_view = plume::RenderIndexBufferView{
      plume::RenderBufferReference{}, 0, plume::RenderFormat::R16_UINT};
  s.pipelineState = PipelineState{};
  s.dirtyStates = DirtyStates(true);
  s.vsConstantGroups = 0;
  s.psConstantGroups = 0;
  s.current_pso = nullptr;
  s.viewport = plume::RenderViewport(0.0f, 0.0f, kDesignCanvasWidth,
                                     kDesignCanvasHeight);
  s.design_canvas_drain = false;
  s.frame_present_committed = false;
  s.occlusion_counting = false;
  for (bool &pending : s.occlusion_result_pending)
    pending = false;
  s.occlusion_last_count = kOcclusionFullCount;
  s.guest_gamma = 0.5f;
}

} // namespace

void Video::BeginShutdown() {
  // No lock: a guest thread parked inside Present (its overlay hook marshals to
  // the UI thread, which is the thread running the shutdown) holds s.mutex, so
  // taking it here would deadlock stage 1 of the sequence.
  state().shutting_down.store(true, std::memory_order_release);
}

void Video::Shutdown() {
  FlushPSOCapture();
  StopPSOPrecache();

  auto &s = state();

#if !defined(REBLUE_D3D12)
  ShutdownVulkanCache();
#endif

  std::unique_lock lock(s.mutex, std::defer_lock);
  if (!LockRenderer(lock)) {
    REXBD_WARN("Shutdown: renderer busy, skipping GPU drain");
    return;
  }

  s.ready = false;

  // Fences never signal on a removed device, and the swap chain is already
  // invalid, so flushing anything here would just hang until the watchdog.
  if (DeviceIsLost()) {
    REXBD_WARN("Shutdown: device lost, skipping GPU drain");
    return;
  }

  // Whatever the guest was recording is abandoned: ending the list keeps plume
  // consistent, and it is never submitted.
  if (s.command_list_open && s.command_list) {
    EndOpenEventsLocked(s);
    s.command_list->end();
    s.command_list_open = false;
  }

  // The drain proper. Same wait the resize path uses, over every slot with work
  // outstanding, so nothing is still executing when the process dies.
  WaitSubmittedLists(s);

  // Released while the device is still alive, so the surface goes back to the
  // compositor before the process dies. Everything else is left for process
  // teardown on purpose. See the Shutdown() contract.
  s.framebuffers.clear();
  s.render_semaphores.clear();
  for (u32 i = 0; i < kNumFrames; ++i)
    s.acquire_semaphores[i].reset();
  s.swap_chain.reset();
}

void Video::DetachTitle() {
  auto &s = state();
  if (!s.device)
    return;
  // The compiler threads read the shaders destroyed below.
  SuspendPSOPrecache();
  {
    std::unique_lock lock(s.mutex, std::defer_lock);
    if (!LockRenderer(lock)) {
      REXBD_WARN("DetachTitle: renderer busy, title GPU objects left alive");
      return;
    }
    // Cleared before any destroy. With ready set, a drained resolve link
    // records a copy into a new command list.
    s.ready = false;
    if (DeviceIsLost()) {
      REXBD_WARN("DetachTitle: device lost, title GPU objects left alive");
      return;
    }
    SubmitOpenListLocked(s);
    WaitSubmittedLists(s);
  }

  DrainAllSlots(s);
  s.sun_shadow_near = {};
  SurfaceRegistry::Clear();
  EvictAllNativeTextures();
  const auto entries = HostResourceHeap::Entries();
  for (const auto &[va, type] : entries) {
    if (!IsTextureType(type))
      continue;
    if (auto *tex = HostResourceHeap::FromGuest<GuestTexture>(va))
      tex->pendingDestroy = true;
  }
  for (const auto &[va, type] : entries)
    DestroyResourceNow(va, type);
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
  ResetPendingDestroys(s);
  HostResourceHeap::Reset();
  HostHeap::Get().Shutdown();
  ResetPipelineCache();
  ResetBootReplay();
  ResetPredictions();
  ResetPSOPrecache();
  ResetShaderCacheEntries();
  ResetVertexDeclarations();
  ResetBlitShaders();
  ResetSurfaceLevels();
  ResetBeginVertices();
  ResetPhysicalBuffers();
  ResetConstantShadows();
  Video::InvalidateStageCaches();
  SetAlphaThreshold(0.0f);
  SetColorWriteOverride(-1);
}

} // namespace bd::gpu
