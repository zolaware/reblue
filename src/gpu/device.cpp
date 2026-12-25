/**
 * @file    gpu/device.cpp
 * @brief   Starting the host device. The adapter choice, the NRI device and
 *          its queue, the per-frame objects, the back buffer placeholder,
 *          host resource creation, the device loss report, and the device
 *          accessors.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "gpu/device.h"

#include <atomic>
#include <chrono>
#include <cstring>
#include <format>
#include <iterator>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>

#include <rex/app/app.h>
#include <rex/kernel/title_runtime.h>
#include <rex/platform/native_window.h>
#include <rex/ui/style.h>
#if defined(REBLUE_D3D12)
#include "core/windows_lean.h"

#include <d3d12.h>
#endif

#include "core/cvar_table.h"
#include "core/logging.h"
#include "core/mem.h"
#include "gpu/backend.h"
#include "gpu/constant_buffers.h"
#include "gpu/format.h"
#include "gpu/frame.h"
#include "gpu/gpu_profiling.h"
#include "gpu/host_heap.h"
#include "gpu/output.h"
#include "gpu/pipeline/pipeline_cache.h"
#include "gpu/pipeline/pipeline_precache.h"
#include "platform/platform.h"

#if defined(REBLUE_D3D12)
// Read by d3d12.dll, which then loads D3D12Core.dll from this folder.
extern "C" {
__declspec(dllexport) extern const UINT D3D12SDKVersion =
    REBLUE_AGILITY_SDK_VERSION;
__declspec(dllexport) extern const char *D3D12SDKPath = ".\\D3D12\\";
}
#endif

namespace bd::gpu {

namespace {

constexpr nri::GraphicsAPI kGraphicsAPI =
    g_vulkan ? nri::GraphicsAPI::VK : nri::GraphicsAPI::D3D12;
constexpr u64 kZeroBufferSize = 4096;

std::atomic<bool> g_device_lost_reported{false};

#if defined(NDEBUG)
constexpr bool kDebugLayers = false;
#else
constexpr bool kDebugLayers = true;
#endif

void NRI_CALL OnNRIMessage(nri::Message type, const char * /*file*/,
                           uint32_t /*line*/, const char *message,
                           void * /*userArg*/) {
  // Device loss diagnostics arrive as INFO with this tag.
  if (std::string_view(message).find("[DeviceLost]") != std::string_view::npos) {
    REXBD_CRITICAL("{}", message);
    return;
  }
  switch (type) {
  case nri::Message::ERROR:
    REXBD_ERROR("{}", message);
    break;
  case nri::Message::WARNING:
    REXBD_WARN("{}", message);
    break;
  default:
    REXBD_DEBUG("{}", message);
    break;
  }
}

// NRI's default aborts the process on any failed call.
void NRI_CALL OnNRIAbort(void * /*userArg*/) {}

bool CreateDevice(VideoState &s) {
  nri::AdapterDesc adapter{};
  u32 count = 1;
  const bool found = nri::nriEnumerateAdapters(&adapter, count, kGraphicsAPI) ==
                     nri::Result::SUCCESS;
  const bool hardware = adapter.architecture != nri::Architecture::SOFTWARE &&
                        adapter.architecture != nri::Architecture::VIRTUAL;
  if (!found || (!g_vulkan && !hardware)) {
    REXBD_ERROR("No graphics adapter supports {}", Video::BackendName());
    return false;
  }

  const nri::QueueFamilyDesc queue_family{
      .queueNum = 1, .queueType = nri::QueueType::GRAPHICS};
  nri::DeviceCreationDesc desc{};
  desc.graphicsAPI = kGraphicsAPI;
  desc.deviceLostInfoLevel = nri::DeviceLostInfoLevel::VERBOSE;
  desc.adapterDesc = &adapter;
  desc.callbackInterface.MessageCallback = OnNRIMessage;
  desc.callbackInterface.AbortExecution = OnNRIAbort;
  desc.queueFamilies = &queue_family;
  desc.queueFamilyNum = 1;
  desc.enableNRIValidation = kDebugLayers;
  desc.enableGraphicsAPIValidation = kDebugLayers;
  desc.disableD3D12BreakOnError = true;

  nri::Device *device = nullptr;
  if (const nri::Result result = nri::nriCreateDevice(desc, device);
      result != nri::Result::SUCCESS) {
    REXBD_ERROR("Creating a {} device on {} failed with result {}. {}",
                Video::BackendName(), adapter.name, static_cast<i32>(result),
                g_vulkan ? "The driver must support Vulkan 1.2 and "
                           "synchronization2"
                         : "The driver must support D3D12 feature level 11_0");
    return false;
  }
  if (!NRIInterface::Get().Load(*device) ||
      NRIInterface::Get().GetQueue(*device, nri::QueueType::GRAPHICS, 0,
                                   s.queue) != nri::Result::SUCCESS) {
    REXBD_ERROR("The {} device has no usable interface or graphics queue",
                Video::BackendName());
    nri::nriDestroyDevice(device);
    return false;
  }
  s.device.reset(device);
  return true;
}

#if defined(REBLUE_D3D12)
ID3D12Device *NativeDevice(const nri::Device &device) {
  return static_cast<ID3D12Device *>(
      NRIInterface::Get().GetDeviceNativeObject(&device));
}
#endif

// D3D12 has no single version number, so the highest feature level the device
// accepts stands in for one. NRI does not expose the Vulkan device version, so
// that backend gives the driver version.
std::string DescribeBackend(const nri::Device &device) {
#if defined(REBLUE_D3D12)
  static const D3D_FEATURE_LEVEL kLevels[] = {
      D3D_FEATURE_LEVEL_12_2, D3D_FEATURE_LEVEL_12_1, D3D_FEATURE_LEVEL_12_0,
      D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
  D3D12_FEATURE_DATA_FEATURE_LEVELS levels = {};
  levels.NumFeatureLevels = static_cast<u32>(std::size(kLevels));
  levels.pFeatureLevelsRequested = kLevels;
  if (NativeDevice(device)->CheckFeatureSupport(
          D3D12_FEATURE_FEATURE_LEVELS, &levels, sizeof(levels)) >= 0) {
    const u32 fl = static_cast<u32>(levels.MaxSupportedFeatureLevel);
    return std::format("D3D12 {}_{}", (fl >> 12) & 0xF, (fl >> 8) & 0xF);
  }
  return "D3D12";
#else
  const nri::AdapterDesc &adapter =
      NRIInterface::Get().GetDeviceDesc(device).adapterDesc;
  const u32 drv = adapter.driverVersion;
  const u32 mvk_major = drv / 10000;
  if (g_mvk && mvk_major >= 1 && mvk_major <= 9) {
    return std::format("MoltenVK {}.{}.{}", mvk_major, (drv / 100) % 100,
                       drv % 100);
  }
  // NVIDIA packs 10.8.8.6 bits, the others mostly use VK_MAKE_API_VERSION.
  if (adapter.vendor == nri::Vendor::NVIDIA)
    return std::format("Vulkan, driver {}.{:02}", drv >> 22, (drv >> 14) & 0xFF);
  return std::format("Vulkan, driver {}.{}.{}", drv >> 22, (drv >> 12) & 0x3FF,
                     drv & 0xFFF);
#endif
}

#if defined(REBLUE_D3D12)
// Adds to the filter NRI pushes. Without the debug layer the device has no info
// queue and this does nothing.
void DenyDebugMessages(const nri::Device &device) {
  ID3D12InfoQueue *queue = nullptr;
  if (FAILED(NativeDevice(device)->QueryInterface(IID_PPV_ARGS(&queue))))
    return;
  D3D12_MESSAGE_SEVERITY severities[] = {D3D12_MESSAGE_SEVERITY_INFO};
  D3D12_MESSAGE_ID ids[] = {
      D3D12_MESSAGE_ID_COMMAND_LIST_DRAW_VERTEX_BUFFER_NOT_SET,
      D3D12_MESSAGE_ID_DRAW_EMPTY_SCISSOR_RECTANGLE,
      // Suballocated buffers share a heap.
      D3D12_MESSAGE_ID_HEAP_ADDRESS_RANGE_INTERSECTS_MULTIPLE_BUFFERS,
      // A guest pixel shader that writes color or depth in a pass without that
      // target.
      D3D12_MESSAGE_ID_CREATEGRAPHICSPIPELINESTATE_RENDERTARGETVIEW_NOT_SET,
      D3D12_MESSAGE_ID_CREATEGRAPHICSPIPELINESTATE_DEPTHSTENCILVIEW_NOT_SET,
  };
  D3D12_INFO_QUEUE_FILTER filter = {};
  filter.DenyList.NumSeverities = static_cast<UINT>(std::size(severities));
  filter.DenyList.pSeverityList = severities;
  filter.DenyList.NumIDs = static_cast<UINT>(std::size(ids));
  filter.DenyList.pIDList = ids;
  queue->AddStorageFilterEntries(&filter);
  queue->Release();
}
#endif

bool SupportsShadowComparison(const nri::Device &device) {
#if defined(REBLUE_D3D12)
  D3D12_FEATURE_DATA_FORMAT_SUPPORT support{};
  support.Format = DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
  return SUCCEEDED(NativeDevice(device)->CheckFeatureSupport(
             D3D12_FEATURE_FORMAT_SUPPORT, &support, sizeof(support))) &&
         (support.Support1 & D3D12_FORMAT_SUPPORT1_SHADER_SAMPLE_COMPARISON);
#else
  // NRI reports sampling support but not linear filtering.
  return (NRIInterface::Get().GetFormatSupport(device, kDepthStencilFormat) &
          nri::FormatSupportBits::TEXTURE) != 0;
#endif
}

// Bit N set means N samples per pixel.
u32 SampleCounts(const nri::Device &device, nri::Format format) {
  const nri::FormatSupportBits support =
      NRIInterface::Get().GetFormatSupport(device, format);
  u32 mask = 1;
  if (support & nri::FormatSupportBits::MULTISAMPLE_2X)
    mask |= 2;
  if (support & nri::FormatSupportBits::MULTISAMPLE_4X)
    mask |= 4;
  if (support & nri::FormatSupportBits::MULTISAMPLE_8X)
    mask |= 8;
  return mask;
}

bool CreateFrameObjects(VideoState &s) {
  const auto &nri = NRIInterface::Get();
  s.zero_buffer = CreateHostBuffer(
      {.size = kZeroBufferSize, .usage = nri::BufferUsageBits::VERTEX},
      nri::MemoryLocation::HOST_UPLOAD, "zero-buffer");
  if (!s.zero_buffer)
    return false;
  void *zero = nri.MapBuffer(*s.zero_buffer, 0, nri::WHOLE_SIZE);
  if (!zero) {
    REXBD_ERROR("Mapping the zero buffer failed");
    return false;
  }
  std::memset(zero, 0, kZeroBufferSize);
  nri.UnmapBuffer(*s.zero_buffer);

  // The names identify the queue and the lists in device loss diagnostics.
  nri.SetDebugName(s.queue, "reblue direct queue");
  for (u32 i = 0; i < kNumFrames; ++i) {
    CommandList &list = s.slots[i].command_list;
    if (!list.Init(*s.queue, *s.zero_buffer)) {
      REXBD_ERROR("Creating the command list of frame slot {} failed", i);
      return false;
    }
    nri.SetDebugName(list.Buffer(),
                     std::format("reblue frame list {}", i).c_str());
  }
  s.command_list = &s.slots[0].command_list;

  s.frame_fence = CreateHostFence(0, "frame");
  if (!s.frame_fence)
    return false;

  // One texture set and one sampler set, allocated by BuildPipelineLayout.
  s.descriptor_pool = CreateHostObject<nri::DescriptorPool>(
      "descriptor pool", "bindless",
      [&](nri::Device &device, nri::DescriptorPool *&pool) {
        return nri.CreateDescriptorPool(
            device,
            {.descriptorSetMaxNum = 2,
             .samplerMaxNum = kBindlessSamplerCount,
             .textureMaxNum = kBindlessTextureCount,
             .flags = nri::DescriptorPoolBits::ALLOW_UPDATE_AFTER_SET},
            pool);
      });
  return s.descriptor_pool != nullptr;
}

} // namespace

nri::Color32f ArgbToColor(u32 argb) {
  const rex::ui::Color color = rex::ui::Color::FromARGB8(argb);
  return {color.r, color.g, color.b, color.a};
}

nri::Sample_t Video::CvarMSAASampleCount() {
  const u32 requested = static_cast<u32>(bd::cvars::Get().msaa.Get());
  const bool usable =
      requested > 1 && (state().supported_sample_mask & requested) != 0;
  return usable ? static_cast<nri::Sample_t>(requested) : nri::Sample_t{1};
}

// Per-signature time throttle, so a sustained failure stays visible for its
// whole duration instead of going dark after a fixed count, and one noisy site
// cannot drown out another. The printed occurrence number carries the
// suppressed volume.
bool DiagShouldLog(DroppedDraw kind, const GuestTexture *t, u32 *n_out) {
  *n_out = 0;
  if (!state().events_enabled.load(std::memory_order_relaxed))
    return false;
  const u64 key =
      (static_cast<u64>(kind) << 56) |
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

// Never destroyed: globals that own NRI objects free them during static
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
    const std::optional<nri::Window> native_window =
        bd::platform::ToNRIWindow(window);
    if (!native_window)
      return false;
    s.window = *native_window;

    if (!CreateDevice(s))
      return false;
#if defined(REBLUE_D3D12)
    DenyDebugMessages(*s.device);
#else
    PipelineCache::Get().InitVulkanCache(*s.device);
#endif
    s.shadow_comparison_supported = SupportsShadowComparison(*s.device);
    if (!s.shadow_comparison_supported)
      REXBD_WARN("Sun shadow comparison unavailable, using manual PCF");
    // NRI marks every depth biased pipeline as dynamic without checking this.
    if (!NRIInterface::Get()
             .GetDeviceDesc(*s.device)
             .features.dynamicDepthBias)
      REXBD_WARN("Dynamic depth bias unavailable, shadow pipelines can fail");
    // bd_msaa is clamped to the color/depth intersection. Everything
    // shader-resolves, so no hardware resolve capability is needed.
    const u32 color_counts = SampleCounts(*s.device, kSceneColorFormat);
    const u32 depth_counts = SampleCounts(*s.device, kDepthStencilFormat);
    s.supported_sample_mask = color_counts & depth_counts;

    REXBD_INFO("GPU caps: {} on {} | scene RGBA16F D32S8 | MSAA color=0x{:X} "
               "depth=0x{:X} usable=0x{:X} | geometry GPU_UPLOAD {}",
               DescribeBackend(*s.device),
               NRIInterface::Get().GetDeviceDesc(*s.device).adapterDesc.name,
               color_counts, depth_counts, s.supported_sample_mask,
               GeometryMemory(GeometryClass::Static) ==
                       nri::MemoryLocation::DEVICE_UPLOAD
                   ? "on"
                   : "unsupported");

    if (!CreateFrameObjects(s))
      return false;

    const rex::ui::WindowSize size = bd::platform::WindowPixelSize(window);
    if (!BuildSwapChain(s, size.width_px, size.height_px)) {
      REXBD_ERROR("Creating the swap chain failed");
      return false;
    }
    if (!BuildPipelineLayout(s)) {
      return false;
    }
    if (!BuildCopyPipeline(s)) {
      return false;
    }
    InitConstantBuffers();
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
    f32 scale_x = 1.0f;
    f32 scale_y = 1.0f;
    Output::HostScale(scale_x, scale_y);
    bb->SetScale(scale_x, scale_y);
    bb->SetSize(static_cast<u32>(kDesignCanvasWidth),
                static_cast<u32>(kDesignCanvasHeight));
    bb->format = nri::Format::BGRA8_UNORM;
    bb->SetViewDimension(TextureDimension::k2D);
    // The per-Present blit samples this back buffer.
    if (!bb->SetTexture(CreateHostTexture(bb->HostDesc(), "backbuffer-rt")) ||
        BindTextureSRVLocked(s, bb) == kInvalidDescriptorIndex) {
      REXBD_ERROR("Back-buffer initialization failed");
      HostResourceHeap::Free(bb);
      return false;
    }

    s.back_buffer_surface = bb;
  }
  // Default viewport = the BD-believed backbuffer, not the raw swapchain.
  s.viewport.width = static_cast<float>(s.back_buffer_surface->width);
  s.viewport.height = static_cast<float>(s.back_buffer_surface->height);
  s.dirtyStates.viewport = true;
#if defined(REXGLUE_ENABLE_PROFILING) && defined(REBLUE_D3D12)
  InitGPUProfiler(*s.device, *s.queue);
#endif
  s.ready = true;
  REXBD_DEBUG("{} backend ready: {}x{} ({} buffers, {} bindless slots)",
           BackendName(), static_cast<u32>(s.viewport.width),
           static_cast<u32>(s.viewport.height),
           s.swap_chain.images.size(), kBindlessTextureCount);

  // Background-precompile the static PSO cache. Entries whose shaders/decls do
  // not exist yet are deferred until CreateShader/CreateVertexDeclaration.
  PipelinePrecache::Get().Replay();
  return true;
}

void Video::SetOverlayDrawHook(OverlayDrawHook hook) {
  state().overlay_draw_hook = std::move(hook);
}

nri::Device *Video::HostDevice() { return state().device.get(); }

u32 Video::OutputWidth() { return state().swap_chain.width; }

u32 Video::OutputHeight() { return state().swap_chain.height; }

const char *Video::BackendName() {
#if defined(REBLUE_D3D12)
  return "D3D12";
#else
  return "Vulkan";
#endif
}

const nri::PipelineLayout *Video::MainPipelineLayout() {
  return state().pipeline_layout.get();
}

u32 CurrentRenderPassId() {
  return bd::mem::global_load_fast(addr::kCurrentRenderPassId);
}

bool ReportDeviceLostResult(nri::Result result, const char *context) {
  if (result != nri::Result::DEVICE_LOST)
    return false;
  if (g_device_lost_reported.exchange(true, std::memory_order_acq_rel))
    return true;

  REXBD_CRITICAL("graphics device removed (at {})", context);
  // Before the dialog: this is the only window in which the runtime still holds
  // the breadcrumb and page fault data for the dead device. NRI logs them
  // through the message callback.
  nri::DeviceLostDump dump{};
  if (nri::nriReportDeviceLostInfo(*state().device, dump) !=
      nri::Result::SUCCESS)
    REXBD_WARN("No device lost diagnostics from this device");
  rex::log::Flush();
  bd::platform::HostUI::ShowFatal(
      "Graphics Device Lost",
      "The graphics device was lost. re:Blue has to close.\n\n"
      "See the log file for details.");
  rex::app::RequestShutdown(1);
  return true;
}

bool CheckDeviceRemoved(const char *context) {
  if (DeviceIsLost())
    return true;
  const auto &s = state();
  if (!s.device || !s.queue)
    return false;
  return ReportDeviceLostResult(
      NRIInterface::Get().QueueSubmit(*s.queue, nri::QueueSubmitDesc{}),
      context);
}

bool DeviceIsLost() {
  return g_device_lost_reported.load(std::memory_order_acquire);
}

bool FinishCreate(nri::Result result, nri::Object *object, const char *kind,
                  std::string_view tag) {
  if (result != nri::Result::SUCCESS) {
    REXBD_ERROR("Creating {} '{}' failed with result {}", kind, tag,
                static_cast<i32>(result));
    // Every create fails on a removed device, so the loss is reported here
    // instead of at the first null resource.
    if (!ReportDeviceLostResult(result, kind))
      CheckDeviceRemoved(kind);
    return false;
  }
  NRIInterface::Get().SetDebugName(object, std::string(tag).c_str());
  return true;
}

GuestTexture *GetOrCreateDebugTexture() {
  auto &s = state();
  std::lock_guard lock(s.mutex);
  if (s.debug_texture)
    return s.debug_texture;
  if (!s.ready || !BeginCommandList(s))
    return nullptr;

  auto *t = new GuestTexture(ResourceType::RenderTarget);
  t->SetSize(4, 4);
  t->format = nri::Format::RGBA8_UNORM;
  t->mipLevels = 1;
  t->SetViewDimension(TextureDimension::k2D);

  if (!t->SetTexture(CreateHostTexture(t->HostDesc(), "debug-fallback"))) {
    delete t;
    return nullptr;
  }

  // The slot comes last, so a failure has none to give back.
  const Attachment target = t->Target();
  if (!target || BindTextureSRVLocked(s, t) == kInvalidDescriptorIndex) {
    REXBD_ERROR("GetOrCreateDebugTexture: no view or bindless slot for the "
                "fallback texture");
    delete t;
    return nullptr;
  }

  s.command_list->SetTargets(target, {});
  s.command_list->ClearColor({1.0f, 1.0f, 1.0f, 1.0f});
  s.command_list->ClearTargets();
  s.command_list->Transition(*t, kStateShaderRead);
  s.draw_framebuffer_bound = false;

  s.debug_texture = t;
  return s.debug_texture;
}

NRIPtr<nri::Buffer> CreateHostBuffer(const nri::BufferDesc &desc,
                                     nri::MemoryLocation location,
                                     const char *tag) {
  // The NRI heap macros expand to a null memory object with the location as the
  // offset.
  return CreateHostObject<nri::Buffer>(
      "buffer", tag, [&](nri::Device &device, nri::Buffer *&buffer) {
        return NRIInterface::Get().CreatePlacedBuffer(
            device, nullptr, static_cast<u64>(location), desc, buffer);
      });
}

NRIPtr<nri::Texture> CreateHostTexture(const nri::TextureDesc &desc,
                                       std::string_view tag) {
  nri::TextureDesc cleared = desc;
  const bool depth =
      (desc.usage & nri::TextureUsageBits::DEPTH_STENCIL_ATTACHMENT) != 0;
  const bool color =
      (desc.usage & nri::TextureUsageBits::COLOR_ATTACHMENT) != 0;
  if (depth)
    cleared.optimizedClearValue.depthStencil = {1.0f, 0};

  return CreateHostObject<nri::Texture>(
      "texture", tag, [&](nri::Device &device, nri::Texture *&texture) {
        const auto &nri = NRIInterface::Get();
        // Legacy D3D12 barriers cannot discard, and a suballocated attachment
        // needs a discard or a clear of each subresource before its first use.
        const bool committed =
            !g_vulkan && (depth || color) &&
            (desc.mipNum > 1 || desc.layerNum > 1) &&
            !nri.GetDeviceDesc(device).features.enhancedBarriers;
        const nri::Result result =
            committed ? nri.CreateCommittedTexture(
                            device, nri::MemoryLocation::DEVICE, 0.0f, cleared,
                            texture)
                      : nri.CreatePlacedTexture(device, NriDeviceHeap, cleared,
                                                texture);
        if (result != nri::Result::SUCCESS)
          REXBD_ERROR("CreateHostTexture({}): {}x{} fmt={}", tag, desc.width,
                      desc.height, static_cast<u32>(desc.format));
        return result;
      });
}

NRIPtr<nri::Descriptor> CreateHostTextureView(const nri::TextureViewDesc &desc,
                                              const char *tag) {
  return CreateHostObject<nri::Descriptor>(
      "texture view", tag, [&](nri::Device &, nri::Descriptor *&view) {
        return NRIInterface::Get().CreateTextureView(desc, view);
      });
}

NRIPtr<nri::Descriptor> CreateHostBufferView(const nri::BufferViewDesc &desc,
                                             const char *tag) {
  return CreateHostObject<nri::Descriptor>(
      "buffer view", tag, [&](nri::Device &, nri::Descriptor *&view) {
        return NRIInterface::Get().CreateBufferView(desc, view);
      });
}

NRIPtr<nri::Fence> CreateHostFence(u64 initial, const char *tag) {
  return CreateHostObject<nri::Fence>(
      "fence", tag, [&](nri::Device &device, nri::Fence *&fence) {
        return NRIInterface::Get().CreateFence(
            device, {.initialValue = initial}, fence);
      });
}

NRIPtr<nri::Pipeline>
CreateHostGraphicsPipeline(const nri::GraphicsPipelineDesc &desc,
                           std::string_view tag) {
  return CreateHostObject<nri::Pipeline>(
      "pipeline", tag, [&](nri::Device &device, nri::Pipeline *&pipeline) {
        return PipelineCache::Get().CreatePipeline(device, desc, pipeline);
      });
}

nri::MemoryLocation GeometryMemory(GeometryClass cls) {
  const nri::Device *device = Video::HostDevice();
  if (!device || cls != GeometryClass::Static)
    return nri::MemoryLocation::HOST_UPLOAD;
  // Without resizable BAR, Vulkan reports a window of about 256 MB as the
  // device upload heap, which is too small for the static geometry.
  const nri::DeviceDesc &desc = NRIInterface::Get().GetDeviceDesc(*device);
  const bool device_upload =
      desc.adapterDesc.architecture == nri::Architecture::INTEGRATED ||
      (desc.memory.deviceUploadHeapSize != 0 &&
       desc.memory.deviceUploadHeapSize >= desc.adapterDesc.videoMemorySize / 2);
  return device_upload ? nri::MemoryLocation::DEVICE_UPLOAD
                       : nri::MemoryLocation::HOST_UPLOAD;
}

} // namespace bd::gpu
