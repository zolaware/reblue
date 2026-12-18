/**
 * @file    gpu/device.cpp
 * @brief   Starting the host device. The plume interface, the swap chain and
 *          its framebuffers, the back buffer placeholder, and the device
 *          accessors.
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
#include <unordered_map>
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
#include <rex/platform.h>
#include <rex/platform/native_window.h>

#include "gpu/gpu_profiling.h"

#include "core/logging.h"
#include "core/mem.h"
#include "gpu/bindless_allocator.h"
#include "gpu/constant_buffers.h"
#include "gpu/dred.h"
#include "gpu/frame.h"
#include "gpu/host_heap.h"
#include "gpu/host_resource_heap.h"
#include "gpu/output.h"
#include "gpu/pipeline/pso_recorder.h"
#include "gpu/pipeline/vulkan_pipeline_cache.h"
#include "core/cvar_table.h"
#include "gpu/settings.h"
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

  RemoveTextureFramebuffersLocked(s, bb);
  if (bb->descriptorIndex != kInvalidDescriptorIndex) {
    s.texture_descriptor_set->setTexture(
        bb->descriptorIndex, texture.get(),
        plume::RenderTextureLayout::SHADER_READ, view.get());
  }
  // Destroy the view while its texture is alive.
  bb->textureView.reset();
  bb->textureHolder = std::move(texture);
  bb->SetTexture(bb->textureHolder.get());
  bb->textureView = std::move(view);
  bb->SetScale(scale_x, scale_y);
  bb->SetSize(w, h);
  bb->format = desc.format;
  bb->mipLevels = desc.mipLevels;
  bb->SetViewDimension(view_desc.dimension);
  bb->SetLayout(plume::RenderTextureLayout::UNKNOWN);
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
#if REX_PLATFORM_MAC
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
void DenyDebugMessages(plume::RenderDevice *device) {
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

bool SupportsShadowComparison(plume::RenderDevice *device,
                              [[maybe_unused]] plume::RenderFormat format) {
#if defined(REBLUE_D3D12)
  D3D12_FEATURE_DATA_FORMAT_SUPPORT support{};
  support.Format = format == plume::RenderFormat::D24_UNORM_S8_UINT
                       ? DXGI_FORMAT_R24_UNORM_X8_TYPELESS
                       : DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
  auto *dev = static_cast<plume::D3D12Device *>(device);
  return SUCCEEDED(dev->d3d->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT,
                                                &support, sizeof(support))) &&
         (support.Support1 & D3D12_FORMAT_SUPPORT1_SHADER_SAMPLE_COMPARISON);
#else
  // PickDepthStencilFormat takes D32 on Vulkan.
  const auto *dev = static_cast<plume::VulkanDevice *>(device);
  VkFormatProperties props{};
  vkGetPhysicalDeviceFormatProperties(dev->physicalDevice,
                                      VK_FORMAT_D32_SFLOAT_S8_UINT, &props);
  constexpr auto required = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
                            VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
  return (props.optimalTilingFeatures & required) == required;
#endif
}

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
    DenyDebugMessages(s.device.get());
#else
    InitVulkanCache(s.device.get());
#endif
    s.backend_info = DescribeBackend(s.device.get());
    // bd_msaa is clamped to the color/depth intersection. Everything
    // shader-resolves, so no hardware resolve capability is needed.
    s.depth_stencil_format = PickDepthStencilFormat(s.device.get());
    s.shadow_comparison_supported =
        SupportsShadowComparison(s.device.get(), s.depth_stencil_format);
    if (!s.shadow_comparison_supported)
      REXBD_WARN("Sun shadow comparison unavailable, using manual PCF");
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
    [[maybe_unused]] const bool dred_breadcrumbs = PrepareDredObjects();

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
    bb->SetDescriptorIndex(slot);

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

namespace addr {
REX_GUEST_GLOBAL(be_u32, kCurrentRenderPassId, 0x82777474);
} // namespace addr

u32 CurrentRenderPassId() {
  return bd::mem::global_load_fast(addr::kCurrentRenderPassId);
}

} // namespace bd::gpu
