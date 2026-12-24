/**
 * @file    gpu/device.h
 * @brief   The VideoState mirror behind Video, and what the device's own TUs
 *          share.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <rex/platform/native_window.h>
#include <rex/types.h>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "gpu/nri_interface.h"

#include "gpu/command_list.h"
#include "gpu/occlusion.h"
#include "gpu/output.h"
#include "gpu/pipeline/pipeline_state.h"
#include "gpu/resources.h"
#include "gpu/video.h"

namespace bd::gpu {

inline constexpr u32 kOpaqueBlackArgb = 0xFF000000u;

constexpr nri::ShaderDesc ShaderStage(nri::StageBits stage,
                                      const void *bytecode, u64 size) {
  return {.stage = stage,
          .bytecode = bytecode,
          .size = size,
          .entryPointName = "main"};
}

bool FinishCreate(nri::Result result, nri::Object *object, const char *kind,
                  std::string_view tag);

template <typename T, typename Create>
NRIPtr<T> CreateHostObject(const char *kind, std::string_view tag,
                           Create &&create) {
  T *object = nullptr;
  nri::Device *device = Video::HostDevice();
  const nri::Result result =
      device ? create(*device, object) : nri::Result::FAILURE;
  return NRIPtr<T>(FinishCreate(result, object, kind, tag) ? object : nullptr);
}

// Null on failure, with the error logged and a lost device reported through
// CheckDeviceRemoved. The memory is suballocated.
NRIPtr<nri::Buffer> CreateHostBuffer(const nri::BufferDesc &desc,
                                     nri::MemoryLocation location,
                                     const char *tag);
NRIPtr<nri::Texture> CreateHostTexture(const nri::TextureDesc &desc,
                                       std::string_view tag);
NRIPtr<nri::Descriptor> CreateHostTextureView(const nri::TextureViewDesc &desc,
                                              const char *tag);
NRIPtr<nri::Descriptor> CreateHostBufferView(const nri::BufferViewDesc &desc,
                                             const char *tag);
// Takes nri::SWAPCHAIN_SEMAPHORE for a swap chain semaphore.
NRIPtr<nri::Fence> CreateHostFence(u64 initial, const char *tag);
// Any thread.
NRIPtr<nri::Pipeline>
CreateHostGraphicsPipeline(const nri::GraphicsPipelineDesc &desc,
                           std::string_view tag);

// Device removal makes every later create* and map() fail, which otherwise
// cascades into a silent null resource deref. Safe before device creation.
bool CheckDeviceRemoved(const char *context);
// True and reported when the result is DEVICE_LOST.
bool ReportDeviceLostResult(nri::Result result, const char *context);

// True once a device-removed event has been reported. Render/present paths gate
// on it to stop recording against a dead device, and to not race the fatal
// dialog before the process terminates.
bool DeviceIsLost();

// Split by rewrite frequency because both single-heap choices hit a vendor
// floor on discrete AMD: GPU_UPLOAD makes the per-unlock CPU byte swap
// catastrophically slow, UPLOAD makes the GPU re-read every fetch over PCIe.
enum class GeometryClass { Static, Dynamic };
nri::MemoryLocation GeometryMemory(GeometryClass cls);

// Guest global g_currentRenderPassId at 0x82777474 (set by bdBeginRenderPass).
// Recorded alongside each PSO so the load-time predictor learns per-pass state.
// 0 outside a render pass.
u32 CurrentRenderPassId();

// Frames in flight. Two lets the CPU record N+1 while the GPU runs N, which
// hides the swap hook stall. One would block on the GPU between every frame.
constexpr u32 kNumFrames = 2;

// Guest resources waiting for the fence of the frame slot they were released
// in.
class DeferredDestroyQueue {
public:
  void Queue(u32 slot, u32 guest_va, ResourceType type) {
    if (!guest_va)
      return;
    std::lock_guard lock(mutex_);
    if (pending_.insert(guest_va).second)
      entries_[slot].push_back({guest_va, type});
  }

  std::vector<ResourceEntry> Take(u32 slot) {
    std::lock_guard lock(mutex_);
    return std::exchange(entries_[slot], {});
  }

  // Before the resource is freed, whose address can then be queued again.
  void Done(u32 guest_va) {
    std::lock_guard lock(mutex_);
    pending_.erase(guest_va);
  }

  void Clear() {
    std::lock_guard lock(mutex_);
    pending_.clear();
    for (std::vector<ResourceEntry> &entries : entries_)
      entries.clear();
  }

private:
  std::mutex mutex_;
  std::unordered_set<u32> pending_;
  std::vector<ResourceEntry> entries_[kNumFrames];
};

// One image of the swap chain, tracked like a guest texture.
struct SwapChainImage {
  nri::Texture *texture = nullptr;
  NRIPtr<nri::Descriptor> view;
  // Signaled by the submit that renders the image, waited on by its present.
  // Per image because it stays in use until the image is acquired again.
  NRIPtr<nri::Fence> release;
  nri::AccessLayoutStage state = kStateUndefined;

  Attachment Target() { return {texture, view.get(), &state}; }
};

struct SwapChain {
  // Declared first, so the images' views are destroyed before it.
  NRIPtr<nri::SwapChain> chain;
  std::vector<SwapChainImage> images;
  // UNORM. The surface can offer only the sRGB format of the same layout, and
  // the gamma pass writes encoded values.
  nri::Format format = nri::Format::UNKNOWN;
  u32 width = 0;
  u32 height = 0;
  // The window size it was built for. A Vulkan surface can pick another size.
  u32 requested_width = 0;
  u32 requested_height = 0;
  bool vsync = false;
};

struct VideoState {
  // Released, never destroyed, by Shutdown.
  NRIPtr<nri::Device> device;
  nri::Queue *queue = nullptr;
  // command_list is a NON-owning alias to command_lists[frame], repointed on
  // every advance so intra-frame s.command_list-> sites are unchanged. frame is
  // read on guest threads (QueueResourceDestroy) so it is atomic.
  CommandList command_lists[kNumFrames];
  CommandList *command_list = nullptr;
  // See CommandList::Init.
  NRIPtr<nri::Buffer> zero_buffer;
  // Timeline of every submit. A slot is idle once the fence reaches its value.
  NRIPtr<nri::Fence> frame_fence;
  u64 last_submitted_value = 0;
  u64 slot_fence_value[kNumFrames] = {};
  NRIPtr<nri::Fence> acquire_semaphores[kNumFrames];
  std::atomic<u32> frame{0};
  u32 next_frame = 1 % kNumFrames;
  // The slot AdvanceFrame is waiting for and draining, or -1.
  std::atomic<i32> reclaiming_slot{-1};
  // Per-slot history mirrors index by this.
  u32 recording_slot() const { return frame.load(std::memory_order_relaxed); }

  nri::Window window{};
  SwapChain swap_chain;

  // The one layout every pipeline uses, see gpu/backend.h for its slots. The
  // shadow comparison sampler is part of it.
  NRIPtr<nri::PipelineLayout> pipeline_layout;
  bool shadow_comparison_supported = false;
  // The near sun map the view being drawn samples, set by
  // Video::SetSunShadowNear. A null texture means the view has none.
  struct SunShadowNear {
    GuestTexture *texture = nullptr;
    f32 uv[4]{};
    f32 depth[2]{};
    f32 band = 0.0f;
  } sun_shadow_near;
  NRIPtr<nri::Pipeline> gamma_correction_pipeline;
  // Exponent of the guest's scanout gamma ramp, captured by the
  // bdBuildGammaRampLUT hook: BD uploads ramp(x) = x^((2-sub)*mul/2) via
  // SetGammaRamp, default settings give x^0.5. Applied at present.
  float guest_gamma = 0.5f;

  // Per slot, so a pipelined frame cannot clobber an in-flight copy.
  NRIPtr<nri::Buffer> occlusion_counter[kNumFrames];
  NRIPtr<nri::Descriptor> occlusion_counter_view[kNumFrames];
  NRIPtr<nri::Buffer> occlusion_readback[kNumFrames];
  bool occlusion_counting = false; // between D3DQuery_Issue BEGIN and END
  bool occlusion_result_pending[kNumFrames] =
      {}; // per-slot: counter->readback copy in flight
  u32 occlusion_last_count = kOcclusionFullCount; // default = visible
  // Keyed by destination depth format.
  std::unordered_map<nri::Format, NRIPtr<nri::Pipeline>>
      copy_depth_pipelines_by_format;
  std::unordered_map<nri::Format, NRIPtr<nri::Pipeline>>
      resolve_msaa_pipelines_by_format;
  // Keyed by destination RT format (resolve destinations often differ from the
  // back buffer). Built on demand by ResolveRtToTexture.
  std::unordered_map<nri::Format, NRIPtr<nri::Pipeline>>
      resolve_pipelines_by_format;
  NRIPtr<nri::Pipeline> ao_occlusion_pipeline;
  NRIPtr<nri::Pipeline> gtao_occlusion_pipeline;
  NRIPtr<nri::Pipeline> ao_blur_pipeline;
  // Keyed by AOCompositeKey(target format, sample count, view).
  std::unordered_map<u64, NRIPtr<nri::Pipeline>> ao_composite_pipelines;

  // Bit N set means N samples per pixel work for color and depth targets.
  u32 supported_sample_mask = 1;

  NRIPtr<nri::DescriptorPool> descriptor_pool;
  // Slots 0..2 are valid null Texture2D/3D/Cube descriptors, and real
  // allocation starts after kNullTextureDescriptorCount.
  nri::DescriptorSet *texture_descriptor_set = nullptr;
  std::vector<bool> descriptor_slot_used;
  NRIPtr<nri::Texture> null_textures[kNullTextureDescriptorCount];
  NRIPtr<nri::Descriptor> null_texture_views[kNullTextureDescriptorCount];
  nri::AccessLayoutStage null_texture_states[kNullTextureDescriptorCount] = {
      kStateUndefined, kStateUndefined, kStateUndefined};

  // Slot 0 holds a default linear-clamp sampler used by every draw.
  nri::DescriptorSet *sampler_descriptor_set = nullptr;
  std::vector<bool> sampler_descriptor_used;
  NRIPtr<nri::Descriptor> default_sampler;
  NRIPtr<nri::Descriptor> point_sampler;

  Video::OverlayDrawHook overlay_draw_hook;

  nri::Viewport viewport{0.0f, 0.0f, kDesignCanvasWidth, kDesignCanvasHeight,
                         0.0f, 1.0f};
  bool design_canvas_drain = false;
  PipelineState pipelineState{};
  DirtyStates dirtyStates{true};
  // The engine's pending masks folded since the last VS and PS upload, one bit
  // per 4-register group, c0 to c3 in the top bit.
  u64 vsConstantGroups = 0;
  u64 psConstantGroups = 0;
  // Last PSO bound to the open list, so FlushRenderState can skip lookup +
  // setPipeline when pipelineState is clean. Reset in BeginCommandList (list
  // begin drops the bound pipeline).
  const nri::Pipeline *current_pso = nullptr;
  // The sanitized state current_pso was bound for, stencil reference included.
  // Valid while current_pso is set.
  PipelineState bound_pipeline_state{};

  std::mutex mutex;
  bool ready = false;

  // Deliberately not 'ready': clearing that would switch Present over to the
  // pre-Runtime overlay path instead of stopping it.
  std::atomic<bool> shutting_down{false};

  // True between BeginCommandList() and executeCommandLists() in Present().
  // Lets Present() begin on demand if no Clear/draw opened it yet (the first
  // few boot frames).
  bool command_list_open = false;

  // Sampled from bd.devmode at present. open_events is the stack of group names
  // and is touched only under mutex.
  std::atomic<bool> events_enabled{false};
  std::vector<std::string> open_events;
  bool command_list_submitted[kNumFrames] =
      {}; // per-slot: submitted, fence value not yet awaited at reuse

  bool draw_framebuffer_bound = false;
  // What the last sampled texture transition walk ran against.
  bool sources_transitioned = false;
  u64 sources_generation = 0;
  GuestTexture *sources_rt = nullptr;
  GuestTexture *sources_ds = nullptr;
  GuestTexture *bound_fb_rt = nullptr;
  GuestTexture *bound_fb_ds = nullptr;

  bool frame_present_committed = false;

  // Set by Video::RequestResize from the UI thread, consumed by Present at the
  // frame boundary alongside its own window size check.
  std::atomic<bool> resize_requested{false};

  // Shadows the engine's guest device intent so draws have a coherent pipeline
  // state to lower.
  GuestTexture *render_target = nullptr;
  GuestTexture *depth_stencil = nullptr;

  // Allocated by CreateHostDevice at each title launch and destroyed by
  // DetachTitle. BD binds its own HDR intermediates as RT[0]. This is only a
  // Present fallback for when nothing has been drawn yet.
  GuestTexture *back_buffer_surface = nullptr;

  GuestTexture *last_drawn_rt = nullptr;

  GuestTexture *last_resolved_dst = nullptr;

  GuestTexture *fullscreen_chain_head = nullptr;

  // Sampled in place of slot 0 for the one draw PrefilterBlurSourceLocked
  // prepared it for.
  GuestTexture *prefiltered_slot0 = nullptr;

  // Written only through BindTextureSlot.
  GuestTexture *textures[16] = {};

  nri::VertexBufferDesc vertex_views[16]{};
  BufferRef index_view;
  // The first index of the bound index buffer within index_view.
  u32 index_base = 0;
  nri::IndexType index_type = nri::IndexType::UINT16;

  // Textures PromoteForGPUWrite accepted, rescaled by ApplyHostScaleChange.
  // Guarded by promoted_mutex, never by mutex.
  std::mutex promoted_mutex;
  std::unordered_set<GuestTexture *> promoted;

  // Video::Reset leaves this in place. The texture lives for the whole process.
  GuestTexture *debug_texture = nullptr;

  DeferredDestroyQueue deferred_destroy;

  // Cleared on the slot's fence, which on a single queue also covers the other
  // slot's earlier submission.
  std::vector<NRIPtr<nri::Texture>> texture_graveyard[kNumFrames];
  std::vector<NRIPtr<nri::Descriptor>> texture_view_graveyard[kNumFrames];

  // Vertex and index buffers released while this slot recorded, held one extra
  // cycle for the same reason as texture_graveyard.
  std::vector<NRIPtr<nri::Buffer>> buffer_graveyard[kNumFrames];

  std::vector<NRIPtr<nri::Texture>> texture_free_backlog;

  // The null rewrite must not happen at release: descriptors are read at GPU
  // execution, and the other in-flight list holds draws whose SharedConstants
  // still index the slot.
  struct RetiredDescriptorSlot {
    u32 slot;
    u32 null_index; // dimension-matched null sentinel to install
  };
  std::vector<RetiredDescriptorSlot> descriptor_graveyard[kNumFrames];

  void BindTextureSlot(u32 index, GuestTexture *texture) {
    if (textures[index] == texture)
      return;
    textures[index] = texture;
    GuestTexture::MarkStateChanged();
  }
};

// Reference stable for program lifetime.
VideoState &state();

// Shared by the device's own TUs. The frame path declares its own.

bool BuildPipelineLayout(VideoState &s);
bool BuildCopyPipeline(VideoState &s);
// Waits for the GPU, then replaces the swap chain and its semaphores. Leaves no
// images while the window has no area. The open command list must not use an
// image. False on an error.
bool BuildSwapChain(VideoState &s, u32 width, u32 height);
bool BuildHostTexture(GuestTexture *tex, std::string_view tag);
u32 BindTextureSRVLocked(VideoState &s, GuestTexture *tex);
void ReleaseTextureSRVLocked(VideoState &s, GuestTexture *tex);
void RetireTextureBindingsLocked(VideoState &s, GuestTexture *dead);
// Null-rewrite and free every slot parked in descriptor_graveyard[slot].
// Callable only once that slot's fence has been awaited.
void DrainDescriptorSlotsLocked(VideoState &s, u32 slot);
const nri::Pipeline *GetOrCreateCopyDepthPipeline(VideoState &s,
                                                  nri::Format fmt);
const nri::Pipeline *GetOrCreateResolvePipeline(VideoState &s,
                                                nri::Format format);
const nri::Pipeline *GetOrCreateResolveMSAAPipeline(VideoState &s,
                                                    nri::Format format);
const nri::Pipeline *GetOrCreateAOOcclusionPipeline(VideoState &s, bool gtao);
const nri::Pipeline *GetOrCreateAOBlurPipeline(VideoState &s);
// With view set, the composite writes the occlusion term in place of the
// scene instead of multiplying the scene by it.
const nri::Pipeline *
GetOrCreateAOCompositePipeline(VideoState &s, nri::Format format,
                               nri::Sample_t samples, bool view);
enum class DroppedDraw : u8 { NoShader, NoPipeline, NoTarget, NoSeed };
bool DiagShouldLog(DroppedDraw kind, const GuestTexture *t, u32 *n_out);
// Only once the GPU finished with them. Takes state().mutex.
void DestroyResources(std::span<const ResourceEntry> entries);
// Each sets a hook file's state to its value before the first title launch.
// Addresses are zeroed, never freed.
void ResetBlitShaders();
void ResetSurfaceLevels();
void ResetBeginVertices();
void ParkTextureGPUObjects(GuestTexture *tex);
nri::Color32f ArgbToColor(u32 argb);

} // namespace bd::gpu
