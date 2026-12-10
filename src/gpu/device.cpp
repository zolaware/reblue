/**
 * @file    gpu/device.cpp
 * @brief   Starting the host device: the plume interface, swap chain, pipeline
 *          layout, copy/resolve pipelines, and the device-lost watch.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "gpu/device.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <format>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <plume_render_interface.h>
#include <plume_render_interface_builders.h>
#if defined(REBLUE_D3D12)
#include <plume_d3d12.h>
#else
#include <plume_vulkan.h>
#endif
#include <rex/kernel/title_runtime.h>
#include <rex/kernel/memory_view.h>
#include <rex/math.h>
#include <rex/platform/native_window.h>

#include "gpu/gpu_profiling.h"

#include "core/logging.h"
#include "core/guest_global.h"
#include "core/memory_helpers.h"
#include "core/settings.h"
#include "gpu/bindless_allocator.h"
#include "gpu/constant_buffers.h"
#include "gpu/dred.h"
#include "gpu/format.h"
#include "gpu/frame.h"
#include "gpu/hooks/tweaks.h"
#include "gpu/host_heap.h"
#include "gpu/host_resource_heap.h"
#include "gpu/native_texture_mirror.h"
#include "gpu/output.h"
#include "gpu/physical_buffers.h"
#include "gpu/pipeline/pipeline_cache.h"
#include "gpu/pipeline/pso_precache.h"
#include "gpu/pipeline/pso_predictor.h"
#include "gpu/pipeline/pso_recorder.h"
#include "gpu/pipeline/vulkan_pipeline_cache.h"
#include "core/cvar_table.h"
#include "gpu/settings.h"
#include "gpu/surface_registry.h"
#include "gpu/vertex_declaration.h"
#include "platform/platform.h"

namespace plume {
#if defined(REBLUE_D3D12)
extern std::unique_ptr<RenderInterface> CreateD3D12Interface();
#else
extern std::unique_ptr<RenderInterface> CreateVulkanInterface();
#endif
} // namespace plume

namespace bd::gpu {

namespace {

float ChannelFromArgb(u32 argb, int shift) {
  return static_cast<float>((argb >> shift) & 0xFF) / 255.0f;
}

} // namespace

plume::RenderColor ArgbToRenderColor(u32 argb) {
  return plume::RenderColor(ChannelFromArgb(argb, 16), ChannelFromArgb(argb, 8),
                            ChannelFromArgb(argb, 0),
                            ChannelFromArgb(argb, 24));
}

bool BuildFramebuffers(VideoState &s) {
  s.framebuffers.clear();
  const u32 count = s.swap_chain->getTextureCount();
  s.framebuffers.reserve(count);
  for (u32 i = 0; i < count; ++i) {
    plume::RenderTexture *tex = s.swap_chain->getTexture(i);
    const plume::RenderTexture *color_attachments[1] = {tex};
    plume::RenderFramebufferDesc desc(color_attachments, 1);
    auto fb = s.device->createFramebuffer(desc);
    if (!fb) {
      REXBD_ERROR("Plume createFramebuffer failed for back buffer {}", i);
      s.framebuffers.clear(); // never leave a partial set, Present's empty()
                              // gate is all-or-nothing
      return false;
    }
    s.framebuffers.push_back(std::move(fb));
  }
  return true;
}

// Rebuilt alongside BuildFramebuffers, because a resize can change the
// surface's negotiated image count. See render_semaphores for why this is not
// sized to kNumFrames.
bool BuildPresentSemaphores(VideoState &s) {
  s.render_semaphores.clear();
  const u32 count = s.swap_chain->getTextureCount();
  s.render_semaphores.reserve(count);
  for (u32 i = 0; i < count; ++i) {
    auto sem = s.device->createCommandSemaphore();
    if (!sem) {
      REXBD_ERROR("Plume createCommandSemaphore failed for present semaphore {}",
               i);
      s.render_semaphores.clear();
      return false;
    }
    s.render_semaphores.push_back(std::move(sem));
  }
  return true;
}

plume::RenderSampleCounts Video::CvarMSAASampleCount() {
  auto &s = state();
  plume::RenderSampleCounts requested;
  switch (bd::cvars::Get().msaa.Get()) {
  case 2:
    requested = plume::RenderSampleCount::COUNT_2;
    break;
  case 4:
    requested = plume::RenderSampleCount::COUNT_4;
    break;
  case 8:
    requested = plume::RenderSampleCount::COUNT_8;
    break;
  default:
    return plume::RenderSampleCount::COUNT_1;
  }
  // Power-of-two bitmask: a level is supported iff its bit is set in the mask.
  if ((s.supported_sample_mask & requested) == 0)
    return plume::RenderSampleCount::COUNT_1;
  return requested;
}

// Per-signature time throttle, so a sustained failure stays visible for its
// whole duration instead of going dark after a fixed count, and one noisy site
// cannot drown out another. The printed occurrence number carries the
// suppressed volume.
bool DiagShouldLog(u64 site, const GuestTexture *t, u32 *n_out) {
  *n_out = 0;
  if (!::bd::cvars::Get().devmode.Get())
    return false;
  const u64 key =
      (site << 56) |
      (t ? (u64(t->width) << 40) | (u64(t->height) << 24) | u64(t->format) : 0);
  using Clock = std::chrono::steady_clock;
  struct DiagState {
    u32 count = 0;
    Clock::time_point last_log{};
  };
  static std::mutex m;
  static std::unordered_map<u64, DiagState> states;
  std::lock_guard lock(m);
  DiagState &st = states[key];
  const u32 n = st.count++;
  *n_out = n;
  const auto now = Clock::now();
  if (n == 0 || now - st.last_log >= std::chrono::seconds(1)) {
    st.last_log = now;
    return true;
  }
  return false;
}

namespace {

// The dims BD believes its backbuffer has, which the implicit RT[0]
// placeholder and the default viewport must use rather than the raw swapchain
// dims: this size defines full-screen for the posteff chain seeding, and it is
// always the design canvas, since the host owns the scale.
void GuestBackBufferDims(u32 &w, u32 &h) {
  w = static_cast<u32>(kDesignCanvasWidth);
  h = static_cast<u32>(kDesignCanvasHeight);
}

// Caller ensures the old back buffer is idle.
bool CreateBackBufferTexture(VideoState &s, GuestTexture *bb, u32 w, u32 h) {
  float scale_x = 1.0f;
  float scale_y = 1.0f;
  Output::HostScale(scale_x, scale_y);

  const plume::RenderTextureDesc desc = plume::RenderTextureDesc::ColorTarget(
      GuestTexture::HostExtent(w, scale_x),
      GuestTexture::HostExtent(h, scale_y),
      plume::RenderFormat::B8G8R8A8_UNORM);
  auto texture = CreateHostTexture(s.device.get(), desc, "backbuffer-rt");
  if (!texture)
    return false;

  plume::RenderTextureViewDesc view_desc =
      plume::RenderTextureViewDesc::Texture2D(desc.format);
  view_desc.mipLevels = 1;
  auto view = texture->createTextureView(view_desc);
  if (!view
#if !defined(REBLUE_D3D12)
      || static_cast<plume::VulkanTextureView *>(view.get())->vk == VK_NULL_HANDLE
      || static_cast<plume::VulkanTexture *>(texture.get())->imageView ==
             VK_NULL_HANDLE
#endif
  ) {
    REXBD_ERROR("Back-buffer texture view creation failed for {}x{}",
                desc.width, desc.height);
    return false;
  }

  InvalidateTextureFramebuffersLocked(s, bb);
  if (bb->descriptorIndex != kInvalidDescriptorIndex) {
    s.texture_descriptor_set->setTexture(
        bb->descriptorIndex, texture.get(),
        plume::RenderTextureLayout::SHADER_READ, view.get());
  }
  // Destroy the view while its texture is alive.
  bb->textureView.reset();
  bb->textureHolder = std::move(texture);
  bb->texture = bb->textureHolder.get();
  bb->textureView = std::move(view);
  bb->scaleX = scale_x;
  bb->scaleY = scale_y;
  bb->SetSize(w, h);
  bb->format = desc.format;
  bb->mipLevels = desc.mipLevels;
  bb->viewDimension = view_desc.dimension;
  bb->layout = plume::RenderTextureLayout::UNKNOWN;
  return true;
}

// D3D12 has no single version number, so the highest feature level the device
// accepts stands in for one. plume probes shader model 6.0 alone, so its
// cached shaderModel says nothing.
std::string DescribeBackend(plume::RenderDevice *device) {
#if defined(REBLUE_D3D12)
  auto *dev = static_cast<plume::D3D12Device *>(device);
  static const D3D_FEATURE_LEVEL kLevels[] = {
      D3D_FEATURE_LEVEL_12_2, D3D_FEATURE_LEVEL_12_1, D3D_FEATURE_LEVEL_12_0,
      D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
  D3D12_FEATURE_DATA_FEATURE_LEVELS levels = {};
  levels.NumFeatureLevels = static_cast<u32>(std::size(kLevels));
  levels.pFeatureLevelsRequested = kLevels;
  if (dev && dev->d3d &&
      dev->d3d->CheckFeatureSupport(D3D12_FEATURE_FEATURE_LEVELS, &levels,
                                    sizeof(levels)) >= 0) {
    const u32 fl = static_cast<u32>(levels.MaxSupportedFeatureLevel);
    return std::format("D3D12 {}_{}", (fl >> 12) & 0xF, (fl >> 8) & 0xF);
  }
  return "D3D12";
#else
  auto *dev = static_cast<plume::VulkanDevice *>(device);
  if (!dev)
    return "Vulkan";
#if defined(__APPLE__)
  const u32 drv = dev->physicalDeviceProperties.driverVersion;
  const u32 mvk_major = drv / 10000, mvk_minor = (drv / 100) % 100,
            mvk_patch = drv % 100;
  if (mvk_major >= 1 && mvk_major <= 9)
    return std::format("MoltenVK {}.{}.{}", mvk_major, mvk_minor, mvk_patch);
#endif
  // The physical device's own version, not the 1.2 plume asks the instance for:
  // this is the number a driver bug report needs.
  const u32 v = dev->physicalDeviceProperties.apiVersion;
  return std::format("Vulkan {}.{}.{}", VK_API_VERSION_MAJOR(v),
                     VK_API_VERSION_MINOR(v), VK_API_VERSION_PATCH(v));
#endif
}

#if defined(REBLUE_D3D12)
// Adds to the filter plume pushes. Without the debug layer the device has no
// info queue and this does nothing.
void DenyExpectedDebugMessages(plume::RenderDevice *device) {
  auto *dev = static_cast<plume::D3D12Device *>(device);
  ID3D12InfoQueue *queue = nullptr;
  if (!dev || !dev->d3d ||
      FAILED(dev->d3d->QueryInterface(IID_PPV_ARGS(&queue))))
    return;
  D3D12_MESSAGE_ID ids[] = {
      // Short texcoords bind as UINT and the shader sign-extends the raw bits.
      D3D12_MESSAGE_ID_CREATEINPUTLAYOUT_TYPE_MISMATCH,
      // A guest pixel shader that writes depth in a pass with no depth target.
      D3D12_MESSAGE_ID_CREATEGRAPHICSPIPELINESTATE_DEPTHSTENCILVIEW_NOT_SET,
      // Buffers start in COMMON whatever initial state plume asks for.
      D3D12_MESSAGE_ID_CREATERESOURCE_STATE_IGNORED,
  };
  D3D12_INFO_QUEUE_FILTER filter = {};
  filter.DenyList.NumIDs = static_cast<UINT>(std::size(ids));
  filter.DenyList.pIDList = ids;
  queue->AddStorageFilterEntries(&filter);
  queue->Release();
}
#endif

plume::RenderFormat
PickDepthStencilFormat([[maybe_unused]] plume::RenderDevice *device) {
#if defined(REBLUE_D3D12)
  const auto vendor = device->getDescription().vendor;
  if ((vendor == plume::RenderDeviceVendor::NVIDIA ||
       vendor == plume::RenderDeviceVendor::INTEL) &&
      (device->getSampleCountsSupported(
           plume::RenderFormat::D24_UNORM_S8_UINT) &
       plume::RenderSampleCount::COUNT_1)) {
    return plume::RenderFormat::D24_UNORM_S8_UINT;
  }
#endif
  return plume::RenderFormat::D32_FLOAT_S8_UINT;
}

} // namespace

// Never destroyed: globals that own plume objects free them during static
// teardown, so the device must outlive every one of them.
VideoState &state() {
  static VideoState &s = *new VideoState;
  return s;
}

bool Video::CreateHostDevice(const rex::NativeWindow &window, u32 window_w,
                             u32 window_h) {
  auto &s = state();
  std::lock_guard lock(s.mutex);
  if (s.ready) {
    return true;
  }

  if (!s.device) { // pre-Runtime path: no guest memory required
    Output::Init(window_w, window_h);
    const std::optional<plume::RenderWindow> render_window =
        bd::platform::ToRenderWindow(window);
    if (!render_window) {
      return false;
    }

    for (u32 i = 0; i < std::size(s.input_slots); ++i) {
      s.input_slots[i].index = i;
    }

#if defined(REBLUE_D3D12)
    s.render_iface = plume::CreateD3D12Interface();
    if (!s.render_iface) {
      REXBD_ERROR("Plume CreateD3D12Interface failed");
      return false;
    }
    // After the interface, before the device: asking earlier can bind the
    // process-wide settings to the system runtime rather than the Agility
    // D3D12Core.dll that ends up owning the device.
    const bool dred_armed = EnableDred();
#else
    s.render_iface = plume::CreateVulkanInterface();
    if (!s.render_iface) {
      REXBD_ERROR("Plume CreateVulkanInterface failed");
      return false;
    }
#endif
    s.device = s.render_iface->createDevice();
    if (!s.device) {
      REXBD_ERROR("Plume RenderInterface::createDevice failed");
      return false;
    }
#if defined(REBLUE_D3D12)
    DenyExpectedDebugMessages(s.device.get());
#else
    InitVulkanPipelineCache(s.device.get());
#endif
    s.backend_info = DescribeBackend(s.device.get());
    // bd_msaa is clamped to the color/depth intersection. Everything
    // shader-resolves, so no hardware resolve capability is needed.
    s.depth_stencil_format = PickDepthStencilFormat(s.device.get());
    s.scene_color_format = plume::RenderFormat::R16G16B16A16_FLOAT;
    const auto color_counts =
        s.device->getSampleCountsSupported(s.scene_color_format);
    const auto depth_counts =
        s.device->getSampleCountsSupported(s.depth_stencil_format);
    s.supported_sample_mask = color_counts & depth_counts;

    s.queue =
        s.device->createCommandQueue(plume::RenderCommandListType::DIRECT);
    // Each list owns its allocator, so begin() resets independently. present()
    // waits the render semaphore, so the swapchain never scans out an
    // unfinished back buffer.
    for (u32 i = 0; i < kNumFrames; ++i) {
      s.command_lists[i] = s.queue->createCommandList();
      s.fences[i] = s.device->createCommandFence();
      s.acquire_semaphores[i] = s.device->createCommandSemaphore();
    }
    s.command_list = s.command_lists[0].get(); // recording alias -> slot 0
    [[maybe_unused]] const bool dred_breadcrumbs = PrepareDredCommandObjects();

    const bool upload_caps = s.device->getCapabilities().gpuUploadHeap;
    std::string caps = std::format(
        "GPU caps: {} on {} | scene {} {} | MSAA color=0x{:X} depth=0x{:X} "
        "usable=0x{:X} | geometry GPU_UPLOAD {}",
        s.backend_info, s.device->getDescription().name,
        s.scene_color_format == plume::RenderFormat::R11G11B10_FLOAT
            ? "R11G11B10"
            : "RGBA16F",
        s.depth_stencil_format == plume::RenderFormat::D24_UNORM_S8_UINT
            ? "D24S8"
            : "D32S8",
        color_counts, depth_counts, s.supported_sample_mask,
        upload_caps ? "on" : "unsupported");
#if defined(REBLUE_D3D12)
    const char *dred_state = !dred_armed        ? "off"
                             : dred_breadcrumbs ? "on"
                                                : "armed, no breadcrumb writes";
    caps += std::format(" | DRED {}", dred_state);
#endif
    REXBD_INFO("{}", caps);

    // kNumFrames + 1: a flip model swapchain needs one back buffer beyond the
    // frames in flight so acquiring N+1 never waits on scanout.
    plume::RenderSwapChainDesc desc(*render_window,
                                    plume::RenderFormat::B8G8R8A8_UNORM,
                                    kNumFrames + 1, false, kNumFrames);
    s.swap_chain = s.queue->createSwapChain(desc);
#if !defined(REBLUE_D3D12)
    // plume's VulkanSwapChain defers VkSwapchain creation to resize(), so a
    // fresh swapchain is always empty until the first resize. The D3D12 backend
    // creates its swapchain in the constructor, so this stays Vulkan-only.
    if (s.swap_chain) {
      s.swap_chain->resize();
    }
#endif
    if (!s.swap_chain || s.swap_chain->isEmpty()) {
      REXBD_ERROR("Plume createSwapChain failed");
      return false;
    }
    if (!BuildFramebuffers(s)) {
      return false;
    }
    if (!BuildPresentSemaphores(s)) {
      return false;
    }
    if (!BuildPipelineLayout(s)) {
      return false;
    }
    if (!BuildCopyPipeline(s)) {
      return false;
    }
    // overlay drawer uploads textures through this
    if (!TryInit()) {
      REXBD_ERROR("TryInit failed, shader constants disabled");
    }
  }

  if (!REX_RUNTIME()) {
    return true; // guest tail waits for the post-Runtime call
  }

  // Must precede any HostResourceHeap::Alloc.
  if (!bd::gpu::HostHeap::Get().Init()) {
    REXBD_ERROR("HostHeap init failed");
    return false;
  }

  // Implicit back buffer placeholder. BD draws post-bloom menu/UI without ever
  // calling SetRenderTarget (RT[0] is implicitly the back buffer on X360), so
  // BindDrawFramebuffer falls back to s.back_buffer_surface for such draws.
  {
    auto *bb = bd::gpu::HostResourceHeap::Alloc<bd::gpu::GuestTexture>(
        bd::gpu::ResourceType::RenderTarget);
    if (!bb) {
      REXBD_ERROR("HostResourceHeap::Alloc for back-buffer GuestTexture failed");
      return false;
    }
    u32 bb_w = 0, bb_h = 0;
    GuestBackBufferDims(bb_w, bb_h);
    if (!CreateBackBufferTexture(s, bb, bb_w, bb_h)) {
      REXBD_ERROR("Back-buffer initialization failed");
      HostResourceHeap::Free(bb);
      return false;
    }

    // Inline SRV register (BindTextureSRV would re-take the held s.mutex) so
    // the per-Present blit can sample this back buffer.
    const u32 slot = AllocateSlot(s);
    if (slot == kInvalidDescriptorIndex) {
      REXBD_ERROR("Back-buffer SRV bind failed: bindless heap full");
      HostResourceHeap::Free(bb);
      return false;
    }
    s.texture_descriptor_set->setTexture(
        slot, bb->texture, plume::RenderTextureLayout::SHADER_READ,
        bb->textureView.get());
    bb->descriptorIndex = slot;

    s.back_buffer_surface = bb;
  }
  // Default viewport = the BD-believed backbuffer, not the raw swapchain.
  s.viewport.width = static_cast<float>(s.back_buffer_surface->width);
  s.viewport.height = static_cast<float>(s.back_buffer_surface->height);
  s.dirtyStates.viewport = true;
#if defined(REXGLUE_ENABLE_PROFILING) && defined(REBLUE_D3D12)
  InitGPUProfiler(static_cast<plume::D3D12Device *>(s.device.get())->d3d,
                  static_cast<plume::D3D12CommandQueue *>(s.queue.get())->d3d);
#endif
  s.ready = true;
  REXBD_DEBUG("Plume backend ready: {}x{} ({} buffers, {} bindless slots)",
           static_cast<u32>(s.viewport.width),
           static_cast<u32>(s.viewport.height),
           static_cast<u32>(s.framebuffers.size()), kBindlessTextureCount);

  // Background-precompile the static PSO cache. Entries whose shaders/decls do
  // not exist yet are deferred until CreateShader/CreateVertexDeclaration.
  ReplayBootCache();
  return true;
}

void Video::SyncBackBufferSizeLocked() {
  auto &s = state();
  GuestTexture *bb = s.back_buffer_surface;
  if (!bb)
    return;
  u32 w = 0;
  u32 h = 0;
  GuestBackBufferDims(w, h);
  float kx = 1.0f;
  float ky = 1.0f;
  Output::HostScale(kx, ky);
  if (bb->width == w && bb->height == h &&
      bb->hostWidth == GuestTexture::HostExtent(w, kx) &&
      bb->hostHeight == GuestTexture::HostExtent(h, ky))
    return;

  SubmitOpenListLocked(s);
  WaitSubmittedLists(s);

  if (!CreateBackBufferTexture(s, bb, w, h)) {
    REXBD_ERROR("Back-buffer resize to {}x{} failed", w, h);
    return;
  }
  s.viewport.width = static_cast<float>(w);
  s.viewport.height = static_cast<float>(h);
  s.dirtyStates.viewport = true;
  REXBD_INFO("output-res back buffer -> {}x{}", w, h);
}

void Video::ResizeTexture(GuestTexture *tex, u32 width, u32 height) {
  if (!tex || !tex->texture || (tex->width == width && tex->height == height))
    return;
  if (tex->viewDimension != plume::RenderTextureViewDimension::TEXTURE_2D)
    return;
  tex->width = width;
  tex->height = height;
  RecreateTexture(tex);
}

namespace {
std::mutex g_promoted_mutex;
std::unordered_set<GuestTexture *> g_promoted;
} // namespace

void Video::ForgetPromoted(GuestTexture *tex) {
  std::lock_guard lock(g_promoted_mutex);
  g_promoted.erase(tex);
}

void Video::ApplyHostScaleChange() {
  static u32 applied = ~0u;
  const u32 generation = Output::Generation();
  if (generation == applied)
    return;
  applied = generation;

  float kx = 1.0f;
  float ky = 1.0f;
  Output::HostScale(kx, ky);

  std::vector<GuestTexture *> promoted;
  {
    std::lock_guard lock(g_promoted_mutex);
    promoted.assign(g_promoted.begin(), g_promoted.end());
  }
  u32 textures = 0;
  u32 cpu_written = 0;
  for (GuestTexture *tex : promoted) {
    if (!tex->texture || tex->scaleExempt || tex->registered ||
        (tex->scaleX == kx && tex->scaleY == ky))
      continue;
    if (tex->cpuWritten) {
      ++cpu_written;
      continue;
    }
    tex->scaleX = kx;
    tex->scaleY = ky;
    RecreateTexture(tex);
    // A reflection texture is seeded opaque when created, since it can be
    // sampled before it is ever rendered.
    if (tex->reflection && !IsDepthFormat(tex->format))
      ClearTexture(tex, kOpaqueBlackArgb);
    ++textures;
  }
  const u32 surfaces = SurfaceRegistry::Rescale(kx, ky);

  auto &s = state();
  {
    std::lock_guard lock(s.mutex);
    s.draw_framebuffer_bound = false;
    s.dirtyStates.viewport = true;
  }
  REXBD_INFO(
              "host scale -> {:.3f}x{:.3f}: {} texture(s), {} surface(s), {} "
              "cpu-written left at the old scale",
              kx, ky, textures, surfaces, cpu_written);
}

void Video::PromoteForGPUWrite(GuestTexture *tex) {
  if (!tex || tex->scaleDecided)
    return;
  tex->scaleDecided = true;
  float kx = 1.0f;
  float ky = 1.0f;
  Output::HostScale(kx, ky);
  const bool depth = IsDepthFormat(tex->format);
  const bool eligible =
      tex->type == ResourceType::Texture && tex->texture &&
      tex->viewDimension == plume::RenderTextureViewDimension::TEXTURE_2D &&
      tex->mipLevels <= 1 && tex->depth <= 1 &&
      tex->sampleCount == plume::RenderSampleCount::COUNT_1 &&
      !tex->scaleExempt && !tex->cpuWritten && tex->scaleX == 1.0f &&
      tex->scaleY == 1.0f && (depth || IsRenderTargetCapable(tex->format));
  if (!eligible)
    return;
  {
    std::lock_guard lock(g_promoted_mutex);
    g_promoted.insert(tex);
  }
  if (kx == 1.0f && ky == 1.0f)
    return;
  tex->scaleX = kx;
  tex->scaleY = ky;
  RecreateTexture(tex);
}

void Video::DemoteForCPUWrite(GuestTexture *tex) {
  if (!tex || !tex->texture)
    return;
  if (tex->scaleX == 1.0f && tex->scaleY == 1.0f)
    return;
  tex->scaleX = 1.0f;
  tex->scaleY = 1.0f;
  ForgetPromoted(tex);
  RecreateTexture(tex);
}

void Video::RecreateTexture(GuestTexture *tex) {
  const u32 width = tex->width;
  const u32 height = tex->height;
  auto *device = HostDevice();
  if (!device)
    return;

  RetireTextureBindings(tex);
  ParkTextureGPUObjects(tex);

  const bool is_depth = IsDepthFormat(tex->format);
  plume::RenderTextureFlags flags = plume::RenderTextureFlag::NONE;
  if (is_depth) {
    flags = plume::RenderTextureFlag::DEPTH_TARGET;
  } else if (IsRenderTargetCapable(tex->format)) {
    flags = plume::RenderTextureFlag::RENDER_TARGET;
  }
  plume::RenderTextureDesc desc = plume::RenderTextureDesc::Texture2D(
      GuestTexture::HostExtent(width, tex->scaleX),
      GuestTexture::HostExtent(height, tex->scaleY),
      tex->mipLevels ? tex->mipLevels : 1, tex->format, flags);
  desc.multisampling.sampleCount = tex->sampleCount;

  tex->textureHolder = CreateHostTexture(device, desc, "resized-texture");
  tex->texture = tex->textureHolder.get();
  tex->roleNamed = false;
  if (!tex->texture) {
    REXBD_ERROR("Texture resize to {}x{} failed", width, height);
    return;
  }
  tex->SetSize(width, height);
  tex->layout = plume::RenderTextureLayout::UNKNOWN;
  tex->framebufferAttached = false;
  if (!is_depth)
    BindTextureSRV(tex);
}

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
  ShutdownVulkanPipelineCache();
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

namespace {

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
  for (GuestTexture *&slot : s.textures)
    slot = nullptr;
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
    std::lock_guard lock(g_promoted_mutex);
    g_promoted.clear();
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
  InvalidateStageCaches();
  SetAlphaThreshold(0.0f);
  SetColorWriteOverride(-1);
}

// Substituted for content textures reblue cannot resolve, so the draw renders
// with its vertex color instead of sampling an unbound slot.
namespace {
GuestTexture *g_debug_texture = nullptr;
} // namespace

GuestTexture *GetOrCreateDebugTexture() {
  auto &s = state();
  std::lock_guard lock(s.mutex);
  if (g_debug_texture)
    return g_debug_texture;
  if (!s.ready)
    return nullptr;
  BeginCommandList(s);
  if (!s.command_list_open)
    return nullptr;

  auto *t = new GuestTexture(ResourceType::RenderTarget);
  t->SetSize(4, 4);
  t->format = plume::RenderFormat::R8G8B8A8_UNORM;
  t->mipLevels = 1;
  t->viewDimension = plume::RenderTextureViewDimension::TEXTURE_2D;

  const plume::RenderTextureDesc desc = plume::RenderTextureDesc::ColorTarget(
      t->hostWidth, t->hostHeight, t->format);
  t->textureHolder = CreateHostTexture(s.device.get(), desc, "debug-fallback");
  if (!t->textureHolder) {
    REXBD_ERROR(
        "GetOrCreateDebugTexture: createTexture for fallback texture failed");
    delete t;
    return nullptr;
  }
  t->texture = t->textureHolder.get();

  plume::RenderTextureViewDesc view_desc =
      plume::RenderTextureViewDesc::Texture2D(t->format);
  view_desc.mipLevels = 1;
  t->textureView = t->texture->createTextureView(view_desc);

  const u32 slot = AllocateSlot(s);
  if (slot == kInvalidDescriptorIndex) {
    REXBD_ERROR("GetOrCreateDebugTexture: bindless heap full, fallback texture "
             "dropped");
    delete t;
    return nullptr;
  }
  s.texture_descriptor_set->setTexture(slot, t->texture,
                                       plume::RenderTextureLayout::SHADER_READ,
                                       t->textureView.get());
  t->descriptorIndex = slot;

  plume::RenderTextureBarrier to_rt(t->texture,
                                    plume::RenderTextureLayout::COLOR_WRITE);
  s.command_list->barriers(plume::RenderBarrierStage::GRAPHICS, &to_rt, 1);
  if (plume::RenderFramebuffer *fb = GetOrCreateFramebuffer(s, t, nullptr)) {
    s.command_list->setFramebuffer(fb);
    s.command_list->clearColor(0, plume::RenderColor(1.0f, 1.0f, 1.0f, 1.0f));
    s.command_list->setFramebuffer(nullptr);
  }
  plume::RenderTextureBarrier to_read(t->texture,
                                      plume::RenderTextureLayout::SHADER_READ);
  s.command_list->barriers(plume::RenderBarrierStage::GRAPHICS, &to_read, 1);
  t->layout = plume::RenderTextureLayout::SHADER_READ;

  g_debug_texture = t;
  return g_debug_texture;
}

namespace {
// Quad list expansion index buffer capacity, matching Video::QuadlistMaxQuads.
constexpr u32 kQuadlistMaxQuads = 16384;
} // namespace

// Quad q's four vertices {4q..4q+3} become {4q+0,4q+1,4q+2, 4q+0,4q+2,4q+3}.
// Fixed capacity, built once: rebuilding mid-frame would free a buffer the
// open command list still references.
const plume::RenderIndexBufferView *Video::QuadlistExpansionIBView() {
  static std::unique_ptr<plume::RenderBuffer> s_buffer;
  static plume::RenderIndexBufferView s_view{};
  static std::once_flag s_once;
  std::call_once(s_once, []() {
    auto *device = HostDevice();
    if (!device)
      return;
    constexpr u32 kBytes = kQuadlistMaxQuads * 6 * sizeof(u32);
    auto desc = plume::RenderBufferDesc::IndexBuffer(
        kBytes, GeometryHeapType(device, GeometryClass::Static));
    s_buffer = CreateHostBuffer(device, desc, "quadlist-ib");
    if (!s_buffer)
      return;
    auto *mapped = static_cast<u32 *>(s_buffer->map());
    if (!mapped) {
      REXBD_ERROR("QuadlistExpansionIBView: map() null (resource null-backed?), "
               "quad-list draws will be unindexed");
      s_buffer.reset();
      return;
    }
    for (u32 q = 0; q < kQuadlistMaxQuads; ++q) {
      const u32 v = q * 4;
      u32 *o = mapped + q * 6;
      o[0] = v + 0;
      o[1] = v + 1;
      o[2] = v + 2;
      o[3] = v + 0;
      o[4] = v + 2;
      o[5] = v + 3;
    }
    s_buffer->unmap();
    s_view.buffer = s_buffer->at(0);
    s_view.size = kBytes;
    s_view.format = plume::RenderFormat::R32_UINT;
  });
  return s_buffer ? &s_view : nullptr;
}

u32 Video::QuadlistMaxQuads() { return kQuadlistMaxQuads; }

std::unique_ptr<plume::RenderBuffer>
CreateHostBuffer(plume::RenderDevice *device,
                 const plume::RenderBufferDesc &desc, const char *tag) {
  if (!device) {
    REXBD_ERROR("CreateHostBuffer({}): no host device", tag ? tag : "?");
    return nullptr;
  }
  auto buffer = device->createBuffer(desc);
  // plume returns a non-null wrapper even when the allocation failed, so probe
  // the backend handle. GPU_UPLOAD makes that reachable: DEVICE_LOCAL and
  // HOST_VISIBLE are requiredFlags, so unlike UPLOAD it has no fallback heap.
  if (!buffer
#if defined(REBLUE_D3D12)
      || static_cast<plume::D3D12Buffer *>(buffer.get())->d3d == nullptr
#else
      || static_cast<plume::VulkanBuffer *>(buffer.get())->vk == VK_NULL_HANDLE
#endif
  ) {
    REXBD_ERROR(
        "CreateHostBuffer({}) failed: backend resource null (size={} bytes)",
        tag ? tag : "?", desc.size);
    // A whole-device failure (driver reset/TDR/sleep) nulls every create, so
    // turn that into an explicit device-lost dialog instead of a silent
    // cascade.
    CheckDeviceRemoved(tag ? tag : "buffer");
    return nullptr;
  }
  return buffer;
}

std::unique_ptr<plume::RenderTexture>
CreateHostTexture(plume::RenderDevice *device,
                  const plume::RenderTextureDesc &desc, std::string_view tag) {
  const std::string name(tag.empty() ? "?" : tag);
  if (!device) {
    REXBD_ERROR("CreateHostTexture({}): no host device", name);
    return nullptr;
  }
  auto texture = device->createTexture(desc);
  if (!texture
#if defined(REBLUE_D3D12)
      || static_cast<plume::D3D12Texture *>(texture.get())->d3d == nullptr
#else
      ||
      static_cast<plume::VulkanTexture *>(texture.get())->vk == VK_NULL_HANDLE
#endif
  ) {
    REXBD_ERROR(
        "CreateHostTexture({}) failed: backend resource null ({}x{} fmt={})",
        name, desc.width, desc.height, static_cast<u32>(desc.format));
    CheckDeviceRemoved(tag.empty() ? "texture" : name.c_str());
    return nullptr;
  }
  texture->setName(name);
  return texture;
}

std::unique_ptr<plume::RenderPipeline>
CreateHostGraphicsPipeline(plume::RenderDevice *device,
                           const plume::RenderGraphicsPipelineDesc &desc,
                           std::string_view tag) {
  const std::string name(tag.empty() ? "?" : tag);
  if (!device) {
    REXBD_ERROR("CreateHostGraphicsPipeline({}): no host device", name);
    return nullptr;
  }
  auto pipeline = device->createGraphicsPipeline(desc);
  // Both backends fail soft: a failed
  // vkCreateGraphicsPipelines/CreatePipelineState still hands back a live
  // wrapper holding a null pipeline, which only faults later at bind time.
  if (!pipeline
#if defined(REBLUE_D3D12)
      || static_cast<plume::D3D12GraphicsPipeline *>(pipeline.get())->d3d ==
             nullptr
#else
      || static_cast<plume::VulkanGraphicsPipeline *>(pipeline.get())->vk ==
             VK_NULL_HANDLE
#endif
  ) {
    REXBD_ERROR("CreateHostGraphicsPipeline({}) failed: backend pipeline null",
             name);
    CheckDeviceRemoved(tag.empty() ? "pipeline" : name.c_str());
    return nullptr;
  }
  pipeline->setName(name);
  return pipeline;
}

plume::RenderHeapType GeometryHeapType(plume::RenderDevice *device,
                                       GeometryClass cls) {
  // plume reports gpuUploadHeap as plain UMA on Vulkan, so this branch is
  // APU-only there. On D3D12 it also covers ReBAR discrete.
  const bool gpu_upload =
      device != nullptr && device->getCapabilities().gpuUploadHeap;
  return gpu_upload && cls == GeometryClass::Static
             ? plume::RenderHeapType::GPU_UPLOAD
             : plume::RenderHeapType::UPLOAD;
}

void Video::SetOverlayDrawHook(OverlayDrawHook hook) {
  state().overlay_draw_hook = std::move(hook);
}

plume::RenderDevice *Video::HostDevice() { return state().device.get(); }

plume::RenderFormat Video::DepthStencilFormat() {
  return state().depth_stencil_format;
}

plume::RenderFormat Video::SceneColorFormat() {
  return state().scene_color_format;
}

u32 Video::OutputWidth() {
  auto &s = state();
  return s.swap_chain ? s.swap_chain->getWidth() : 0;
}

u32 Video::OutputHeight() {
  auto &s = state();
  return s.swap_chain ? s.swap_chain->getHeight() : 0;
}

const char *Video::BackendName() {
#if defined(REBLUE_D3D12)
  return "D3D12";
#else
  return "Vulkan";
#endif
}

plume::RenderPipelineLayout *Video::MainPipelineLayout() {
  return state().pipeline_layout.get();
}

REX_GUEST_GLOBAL(be_u32, kCurrentRenderPassId, 0x82777474);

u32 CurrentRenderPassId() {
  return bd::mem::global_load_fast(kCurrentRenderPassId);
}

u32 ComputeTexturePitch(const GuestTexture *tex) {
  // X360 texture pitch alignment is 0x100. RenderFormatSize is the per-texel
  // (uncompressed) byte size, and UNKNOWN -> 0, which the callers treat as
  // "skip this texture".
  constexpr u32 kPitchAlignment = 0x100u;
  const u32 texel = plume::RenderFormatSize(tex->format);
  return rex::RoundUpPow2(tex->width * texel, kPitchAlignment);
}

} // namespace bd::gpu
