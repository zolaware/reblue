/**
 * @file    gpu/present.cpp
 * @brief   End of frame: the deferred clear, the swapchain
 * acquire/blit/present, and the pre-Runtime overlay-only present the installer
 * uses.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "gpu/frame.h"

#include <atomic>
#include <chrono>
#include <iterator>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>

#include <rex/gpu/graphics_system.h>
#include <rex/module.h>
#include <rex/platform/perf.h>
#include <rex/ui/ui_system.h>
#include <rex/ui/window.h>

#include "core/cvar_table.h"
#include "core/frame_meter.h"
#include "core/logging.h"
#include "gpu/backend.h"
#include "gpu/frame_gpu_timer.h"
#include "gpu/gpu_profiling.h"
#include "gpu/nri_interface.h"
#include "gpu/output.h"
#include "gpu/reflection_visibility.h"
#include "gpu/settings.h"
#include "platform/platform.h"

namespace bd::gpu {

namespace {

constexpr i32 kIdleFPS = 30;

bool (*g_moviePlaying)() = nullptr;

bool MoviePlaying() { return g_moviePlaying && g_moviePlaying(); }

void PaceFrame(bool idle = false) {
  using Clock = std::chrono::steady_clock;
  static Clock::time_point next{};
  i32 fps = GetFPSLimit();
  if (MoviePlaying())
    fps = 30;
  if (idle && (fps <= 0 || fps > kIdleFPS))
    fps = kIdleFPS;
  if (fps <= 0) {
    next = {};
    return;
  }
  const auto period = std::chrono::duration_cast<Clock::duration>(
      std::chrono::duration<double, std::milli>(1000.0 / fps));
  const auto now = Clock::now();
  if (next.time_since_epoch().count() != 0 && now < next) {
    std::this_thread::sleep_until(next);
    next += period;
  } else {
    next = now + period;
  }
}

void AbandonFrame(VideoState &s, std::unique_lock<std::mutex> &lock) {
  s.frame_present_committed = true;
  if (!s.command_list_open)
    return;
  SubmitOpenListLocked(s);
  AdvanceAndWaitReused(s);
  const u32 reclaimed = s.frame.load(std::memory_order_relaxed);
  lock.unlock();
  DrainSlot(s, reclaimed);
}

// Zero while the window has no area or is closed.
rex::ui::WindowSize CurrentWindowSize() {
  auto *ui = REX_UI();
  if (!ui)
    return {};
  const auto native = ui->GetNativeWindow();
  if (!native)
    return {};
  return bd::platform::WindowPixelSize(*native);
}

// The open command list stays open. It must not use a swap chain image yet.
void RebuildSwapChain(VideoState &s, const rex::ui::WindowSize &window) {
  if (!BuildSwapChain(s, window.width_px, window.height_px,
                      IsVsyncEnabled())) {
    if (!CheckDeviceRemoved("swapchain rebuild"))
      REXBD_ERROR_FIRST(8, "Swap chain rebuild failed ({}x{})",
                        window.width_px, window.height_px);
    return;
  }
  if (s.swap_chain.images.empty())
    return;
  // The surface can offer another format after a display change.
  if (!BuildCopyPipeline(s)) {
    s.swap_chain.images.clear();
    return;
  }
  if (static_cast<AspectMode>(bd::cvars::Get().aspect_ratio.Get()) ==
      AspectMode::Auto)
    Output::Recompute();
}

void UpdateSwapChain(VideoState &s) {
  const bool requested =
      s.resize_requested.exchange(false, std::memory_order_acq_rel);
  const rex::ui::WindowSize window = CurrentWindowSize();
  const SwapChain &current = s.swap_chain;
  const bool stale =
      window.width_px && window.height_px
          ? requested || current.images.empty() ||
                current.requested_width != window.width_px ||
                current.requested_height != window.height_px ||
                current.vsync != IsVsyncEnabled()
          : !current.images.empty();
  if (stale)
    RebuildSwapChain(s, window);
}

// Null when there is no image to draw to. The open list must reach
// SubmitAndPresentLocked after a success, because only its submit waits on the
// semaphore the acquire signals.
SwapChainImage *AcquireImage(VideoState &s) {
  REX_PROFILE_SCOPE("AcquireTexture");
  constexpr u32 kAttempts = 2;
  const u32 cur = s.frame.load(std::memory_order_relaxed);
  for (u32 attempt = 0; attempt < kAttempts; ++attempt) {
    if (attempt)
      RebuildSwapChain(s, CurrentWindowSize());
    if (s.swap_chain.images.empty())
      return nullptr;
    u32 index = 0;
    const nri::Result result = NRIInterface::Get().AcquireNextTexture(
        *s.swap_chain.chain, *s.acquire_semaphores[cur], index);
    if (result == nri::Result::SUCCESS) {
      SwapChainImage &image = s.swap_chain.images[index];
      // Orders the first barrier after the semaphore wait, which covers this
      // stage only.
      if (g_vulkan)
        image.state.stages = nri::StageBits::COLOR_ATTACHMENT;
      return &image;
    }
    if (ReportDeviceLostResult(result, "swapchain acquire") ||
        CheckDeviceRemoved("swapchain acquire"))
      return nullptr;
  }
  return nullptr;
}

bool SubmitPresentListLocked(VideoState &s, const SwapChainImage &image) {
  const u32 cur = s.frame.load(std::memory_order_relaxed);
  EndOpenEventsLocked(s);
  s.command_list_open = false;
  if (!s.command_list->End()) {
    REXBD_ERROR("Command list end failed (slot {})", cur);
    return false;
  }

  REX_PROFILE_SCOPE("Submit");
  const nri::CommandBuffer *buffer = s.command_list->Buffer();
  const u64 value = s.last_submitted_value + 1;
  const nri::FenceSubmitDesc wait{s.acquire_semaphores[cur].get(), 0,
                                  nri::StageBits::COLOR_ATTACHMENT};
  const nri::FenceSubmitDesc signals[] = {
      {image.release.get(), 0, nri::StageBits::ALL},
      {s.frame_fence.get(), value, nri::StageBits::ALL},
  };
  nri::QueueSubmitDesc submit{};
  submit.waitFences = &wait;
  submit.waitFenceNum = 1;
  submit.commandBuffers = &buffer;
  submit.commandBufferNum = 1;
  submit.signalFences = signals;
  submit.signalFenceNum = static_cast<u32>(std::size(signals));
  const nri::Result result =
      NRIInterface::Get().QueueSubmit(*s.queue, submit);
  if (result != nri::Result::SUCCESS) {
    ReportDeviceLostResult(result, "present submit");
    return false;
  }
  s.last_submitted_value = value;
  s.slot_fence_value[cur] = value;
  s.command_list_submitted[cur] = true;
  return true;
}

// Requests a new swap chain when the image cannot be presented.
void SubmitAndPresentLocked(VideoState &s, SwapChainImage &image) {
  const bool submitted = SubmitPresentListLocked(s, image);
  s.open_events.clear();
  s.events_enabled.store(bd::cvars::Get().devmode.Get(),
                         std::memory_order_relaxed);
  if (submitted) {
    REX_PROFILE_SCOPE("PresentSwap");
    const nri::Result result = NRIInterface::Get().QueuePresent(
        *s.swap_chain.chain, *image.release, 0);
    if (result == nri::Result::SUCCESS ||
        ReportDeviceLostResult(result, "swapchain present"))
      return;
  }
  if (!CheckDeviceRemoved("swapchain present"))
    s.resize_requested.store(true, std::memory_order_release);
}

void SetFullViewport(CommandList &cmd, const SwapChain &chain) {
  cmd.SetViewport({0.0f, 0.0f, static_cast<f32>(chain.width),
                   static_cast<f32>(chain.height), 0.0f, 1.0f});
  cmd.SetScissor({0, 0, static_cast<nri::Dim_t>(chain.width),
                  static_cast<nri::Dim_t>(chain.height)});
}

// Draws the overlay over the bound image, then hands the image to the present.
void FinishImage(VideoState &s, SwapChainImage &image) {
  CommandList &cmd = *s.command_list;
  SetFullViewport(cmd, s.swap_chain);
  if (s.overlay_draw_hook) {
    EventScopeLocked overlay_scope(s, "ImGui overlay");
    s.overlay_draw_hook(cmd, s.swap_chain.width, s.swap_chain.height);
  }
  cmd.ClearTargets();
  cmd.Transition(image.texture, image.state, kStatePresent);
}

GuestTexture *SelectPresentSource(VideoState &s, GuestTexture *frontBuffer) {
  GuestTexture *last_rt = s.last_drawn_rt;
  GuestTexture *rt = (s.back_buffer_surface && last_rt == s.back_buffer_surface)
                         ? s.back_buffer_surface
                     : (frontBuffer && frontBuffer->texture) ? frontBuffer
                     : last_rt                               ? last_rt
                     : s.last_resolved_dst ? s.last_resolved_dst
                                           : s.back_buffer_surface;
  if (rt && rt->sourceSurface && rt->sourceSurface != rt &&
      rt->sourceSurface->texture &&
      rt->sourceSurface->sampleCount == 1 &&
      rt->sourceSurface->descriptorIndex != kInvalidDescriptorIndex) {
    rt = rt->sourceSurface;
  }
  return rt;
}

void RecordPresentPass(VideoState &s, GuestTexture *rt,
                       SwapChainImage &image) {
  BD_GPU_ZONE("RecordPresentPass");
  EventScopeLocked present_scope(s, "Present");
  InitializeTargetLocked(s, rt);
  CommandList &cmd = *s.command_list;
  cmd.Transition(*rt, kStateShaderRead);
  cmd.SetTargets(image.Target(), {});

  const u32 swap_w = s.swap_chain.width;
  const u32 swap_h = s.swap_chain.height;
  const double present_aspect =
      (MoviePlaying() && !Output::StretchToFill())
          ? kDesignCanvasAspect
          : Output::RenderAspect();
  u32 fit_w = swap_w, fit_h = swap_h;
  i32 off_x = 0, off_y = 0;
  Output::ComputeFit(swap_w, swap_h, present_aspect, fit_w, fit_h, off_x,
                          off_y);
  if (fit_w != swap_w || fit_h != swap_h)
    cmd.ClearColor({0.0f, 0.0f, 0.0f, 1.0f});
  cmd.SetViewport({static_cast<f32>(off_x), static_cast<f32>(off_y),
                   static_cast<f32>(fit_w), static_cast<f32>(fit_h), 0.0f,
                   1.0f});
  cmd.SetScissor({static_cast<i16>(off_x), static_cast<i16>(off_y),
                  static_cast<nri::Dim_t>(fit_w),
                  static_cast<nri::Dim_t>(fit_h)});
  constexpr float kPresentGamma = 1.0f;
  constexpr float kPresentDisplayCorrection = 1.0f;
  cmd.SetPipeline(*s.gamma_correction_pipeline);
  const CopyPushConstants pc{rt->descriptorIndex, 0,
                             s.guest_gamma * kPresentGamma,
                             kPresentDisplayCorrection};
  cmd.SetRootConstants(kRootConstantsIndex, &pc, sizeof(pc),
                       kHostConstantsOffset);
  cmd.Draw({3, 1, 0, 0});

  FinishImage(s, image);
}

nri::Format WithoutSRGB(nri::Format format) {
  switch (format) {
  case nri::Format::RGBA8_SRGB:
    return nri::Format::RGBA8_UNORM;
  case nri::Format::BGRA8_SRGB:
    return nri::Format::BGRA8_UNORM;
  default:
    return format;
  }
}

} // namespace

bool BuildSwapChain(VideoState &s, u32 width, u32 height, bool vsync) {
  const auto &nri = NRIInterface::Get();
  // Presents come after the last fence value, so the queue has to drain too.
  WaitSubmittedLists(s);
  if (ReportDeviceLostResult(nri.QueueWaitIdle(s.queue), "swap chain idle"))
    return false;
  // The views go before the chain that holds their images.
  s.swap_chain.images.clear();
  s.swap_chain = {};
  // Replaced with the images, since a submit that failed leaves its semaphore
  // signaled.
  for (auto &semaphore : s.acquire_semaphores) {
    semaphore = CreateHostFence(nri::SWAPCHAIN_SEMAPHORE, "acquire");
    if (!semaphore)
      return false;
  }
  if (!width || !height)
    return true;

  nri::SwapChainDesc desc{};
  desc.window = s.window;
  desc.queue = s.queue;
  desc.width = static_cast<nri::Dim_t>(width);
  desc.height = static_cast<nri::Dim_t>(height);
  desc.textureNum = static_cast<u8>(kNumFrames + 1);
  desc.format = nri::SwapChainFormat::BT709_G22_8BIT;
  desc.flags = vsync ? nri::SwapChainBits::VSYNC
                     : nri::SwapChainBits::ALLOW_TEARING;
  nri::SwapChain *created = nullptr;
  const nri::Result result = nri.CreateSwapChain(*s.device, desc, created);
  // The surface of a minimized window has no area.
  if (result == nri::Result::NOT_READY)
    return true;
  if (result != nri::Result::SUCCESS) {
    ReportDeviceLostResult(result, "swap chain");
    return false;
  }

  SwapChain chain;
  chain.chain.reset(created);
  u32 count = 0;
  nri::Texture *const *textures = nri.GetSwapChainTextures(*created, count);
  if (!count)
    return false;
  const nri::TextureDesc &image_desc = nri.GetTextureDesc(*textures[0]);
  chain.format = WithoutSRGB(image_desc.format);
  chain.width = image_desc.width;
  chain.height = image_desc.height;
  chain.requested_width = width;
  chain.requested_height = height;
  chain.vsync = vsync;
  for (u32 i = 0; i < count; ++i) {
    SwapChainImage &image = chain.images.emplace_back();
    image.texture = textures[i];
    image.view = CreateHostTextureView(
        {.texture = textures[i],
         .type = nri::TextureView::COLOR_ATTACHMENT,
         .format = chain.format,
         .mipNum = 1,
         .layerNum = 1},
        "swap chain image");
    image.release = CreateHostFence(nri::SWAPCHAIN_SEMAPHORE, "release");
    if (!image.view || !image.release)
      return false;
  }
  s.swap_chain = std::move(chain);
  REXBD_INFO("Swap chain {}x{}, {} images, vsync {}", s.swap_chain.width,
             s.swap_chain.height, count, vsync ? "on" : "off");
  return true;
}

void Video::SetMoviePlayingTest(bool (*test)()) { g_moviePlaying = test; }

void Video::Clear(u32 flags, u32 color_argb, float depth, u32 stencil) {
  auto &s = state();
  std::lock_guard lock(s.mutex);
  s.frame_present_committed = false;
  BeginCommandList(s);
  if (!s.command_list_open)
    return;
  GuestTexture *rt = nullptr;
  GuestTexture *ds = nullptr;
  ResolveEffectiveTargets(s, rt, ds);
  const bool clear_color = (flags & kClearTarget) != 0 && rt != nullptr;
  const bool clear_depth = (flags & kClearZBuffer) != 0 && ds != nullptr;
  const bool clear_stencil = (flags & kClearStencil) != 0 && ds != nullptr;
  if (!clear_color && !clear_depth && !clear_stencil)
    return;
  if (!BindDrawFramebufferLocked(clear_color))
    return;
  if (clear_color)
    s.command_list->ClearColor(ArgbToColor(color_argb));
  if (clear_depth || clear_stencil) {
    s.command_list->ClearDepthStencil(
        clear_depth ? std::optional<f32>(depth) : std::nullopt,
        clear_stencil ? std::optional<u8>(static_cast<u8>(stencil))
                      : std::nullopt);
  }
}

void Video::RequestResize() {
  state().resize_requested.store(true, std::memory_order_release);
}

void Video::Present(GuestTexture *frontBuffer) {
  auto &s = state();
  if (s.shutting_down.load(std::memory_order_acquire))
    return;
  std::unique_lock lock(s.mutex);
  if (!s.ready || s.shutting_down.load(std::memory_order_acquire)) {
    return;
  }
  if (s.frame_present_committed) {
    return;
  }

  UpdateSwapChain(s);

  if (s.swap_chain.images.empty()) {
    AbandonFrame(s, lock);
    if (lock.owns_lock())
      lock.unlock();
    PaceFrame(true);
    return;
  }

  GuestTexture *rt = SelectPresentSource(s, frontBuffer);

  const bool have_rt_blit =
      rt && rt->texture && rt->descriptorIndex != kInvalidDescriptorIndex &&
      rt->sampleCount == 1;
  if (!have_rt_blit) {
    REXBD_ERROR_FIRST(5, "Present skipped: no drawable RT");
    AbandonFrame(s, lock);
    return;
  }

  BeginCommandList(s);
  if (!s.command_list_open) {
    AbandonFrame(s, lock);
    return;
  }

  SwapChainImage *image = AcquireImage(s);
  if (!image) {
    AbandonFrame(s, lock);
    return;
  }

  RecordPresentPass(s, rt, *image);
  const u32 slot = s.frame.load(std::memory_order_relaxed);
  ReflectionVisibility::Get().EndFrame(*s.command_list, slot);
  GpuTimerEnd(*s.command_list, slot);
  SubmitAndPresentLocked(s, *image);
  {
    REX_PROFILE_SCOPE("WaitFence");
    AdvanceAndWaitReused(s);
  }
  const u32 reclaimed = s.frame.load(std::memory_order_relaxed);
  s.frame_present_committed = true;
  REX_PROFILE_FRAME();
  FrameMeter::Get().Present();
  REX_GRAPHICS()->ReportFrame();
  Video::SyncBackBufferSizeLocked();
  lock.unlock();
  {
    REX_PROFILE_SCOPE("DrainSlot");
    DrainSlot(s, reclaimed);
  }
  Video::ApplyHostScaleChange();
  {
    REX_PROFILE_SCOPE("PaceFrame");
    PaceFrame();
  }
}

void Video::SkipPresent() {
  auto &s = state();
  if (s.shutting_down.load(std::memory_order_acquire))
    return;
  std::unique_lock lock(s.mutex);
  if (!s.ready || s.shutting_down.load(std::memory_order_acquire) ||
      s.frame_present_committed) {
    return;
  }
  AbandonFrame(s, lock);
}

void Video::PresentOverlayFrame() {
  auto &s = state();
  if (s.shutting_down.load(std::memory_order_acquire))
    return;
  std::unique_lock lock(s.mutex);
  if (!s.pipeline_layout || s.ready)
    return;

  UpdateSwapChain(s);
  if (s.swap_chain.images.empty())
    return;

  BeginCommandList(s);
  if (!s.command_list_open)
    return;

  SwapChainImage *image = AcquireImage(s);
  if (!image) {
    s.resize_requested.store(true, std::memory_order_release);
    return;
  }

  s.command_list->SetTargets(image->Target(), {});
  s.command_list->ClearColor({0.0f, 0.0f, 0.0f, 1.0f});
  FinishImage(s, *image);
  SubmitAndPresentLocked(s, *image);
  AdvanceAndWaitReused(s);
  const u32 reclaimed = s.frame.load(std::memory_order_relaxed);
  lock.unlock();
  DrainSlot(s, reclaimed);
}

} // namespace bd::gpu
