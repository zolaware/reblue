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
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <plume_render_interface.h>

#include "gpu/deferred_destroy.h"
#include "gpu/occlusion.h"
#include "gpu/output.h"
#include "gpu/pipeline/pipeline_state.h"
#include "gpu/resources.h"
#include "gpu/video.h"

namespace bd::gpu {

inline constexpr u32 kOpaqueBlackArgb = 0xFF000000u;

// plume's createBuffer/createTexture hand back a non-null wrapper around a null
// backend resource on failure. Use these rather than device->create* directly.
std::unique_ptr<plume::RenderBuffer>
CreateHostBuffer(plume::RenderDevice *device,
                 const plume::RenderBufferDesc &desc, const char *tag);
std::unique_ptr<plume::RenderTexture>
CreateHostTexture(plume::RenderDevice *device,
                  const plume::RenderTextureDesc &desc, std::string_view tag);
// Same false-safety for graphics pipelines, where binding the null-backed
// wrapper derefs inside SetPipelineState. Routes device loss to
// CheckDeviceRemoved. Every host createGraphicsPipeline call goes through this.
std::unique_ptr<plume::RenderPipeline>
CreateHostGraphicsPipeline(plume::RenderDevice *device,
                           const plume::RenderGraphicsPipelineDesc &desc,
                           std::string_view tag);

// Device removal makes every later create* and map() fail, which otherwise
// cascades into a silent null resource deref. Safe before device creation.
bool CheckDeviceRemoved(const char *context);

// True once a device-removed event has been reported. Render/present paths gate
// on it to stop recording against a dead device, and to not race the fatal
// dialog before the process terminates.
bool DeviceIsLost();

// Split by rewrite frequency because both single-heap choices hit a vendor
// floor on discrete AMD: GPU_UPLOAD makes the per-unlock CPU byte swap
// catastrophically slow, UPLOAD makes the GPU re-read every fetch over PCIe.
enum class GeometryClass { Static, Dynamic };
plume::RenderHeapType GeometryHeapType(plume::RenderDevice *device,
                                       GeometryClass cls);

// Guest global g_currentRenderPassId at 0x82777474 (set by bdBeginRenderPass).
// Recorded alongside each PSO so the load-time predictor learns per-pass state.
// 0 outside a render pass.
u32 CurrentRenderPassId();

// Frames in flight. Two lets the CPU record N+1 while the GPU runs N, which
// hides the swap hook stall. One would block on the GPU between every frame.
constexpr u32 kNumFrames = 2;

struct VideoState {
  // 'interface' is a Windows.h macro (#define interface struct).
  std::unique_ptr<plume::RenderInterface> render_iface;
  std::unique_ptr<plume::RenderDevice> device;
  std::unique_ptr<plume::RenderCommandQueue> queue;
  // command_list is a NON-owning alias to command_lists[frame], repointed on
  // every advance so intra-frame s.command_list-> sites are unchanged. frame is
  // read on guest threads (QueueResourceDestroy) so it is atomic.
  std::unique_ptr<plume::RenderCommandList> command_lists[kNumFrames];
  std::unique_ptr<plume::RenderCommandFence> fences[kNumFrames];
  std::unique_ptr<plume::RenderCommandSemaphore> acquire_semaphores[kNumFrames];
  // Sized to the swapchain image count, not kNumFrames, and indexed by
  // acquired image: a binary semaphore may not be resignaled while outstanding,
  // and re-acquiring the image is the only point that proves it is not.
  std::vector<std::unique_ptr<plume::RenderCommandSemaphore>> render_semaphores;
  plume::RenderCommandList *command_list = nullptr;
  std::atomic<u32> frame{0};
  u32 next_frame = 1 % kNumFrames;
  // The slot between 'frame advanced onto it' and 'its DrainSlot cleared its
  // graveyards', or -1. Retiring into it is unsafe (see Video::RetireSlot). The
  // frame advances before the fence wait, so it stays open for the whole wait.
  std::atomic<i32> reclaiming_slot{-1};
  // Per-slot history mirrors index by this.
  u32 recording_slot() const { return frame.load(std::memory_order_relaxed); }
  std::unique_ptr<plume::RenderSwapChain> swap_chain;

  std::vector<std::unique_ptr<plume::RenderFramebuffer>> framebuffers;

  // Every host pipeline shares slots 0..2 as the texture descriptor set
  // (spaces 0,1,2 for Texture2D/Texture3D/TextureCube[], one physical set) and
  // slot 3 as the sampler descriptor set (space 3). D3D12 roots are in space4
  // unless noted. Root 0 is VS float constants (b0), 1 PS float constants (b1),
  // 2 SharedConstants (b2), 3 the occlusion counter UAV (u0, space5). Push 0 is
  // the 64 byte helper block at (b3, space4), PIXEL stage. Copy and resolve
  // passes write CopyPushConstants into its first 16 bytes, the ambient
  // occlusion passes AOPushConstants into all of it.

  // Vulkan push 0 is bytes [0,88), VERTEX|PIXEL. [0,24) holds the VS/PS/Shared
  // constant buffer device addresses that the guest shaders' push constant
  // block reads via vk::RawBufferLoad, and [24,88) is the helper block. Slot 4
  // is the occlusion counter UAV (per-frame set, bound only for the occlusion
  // count draw).
  // The immutable sampler must outlive the layout and its descriptor set.
  std::unique_ptr<plume::RenderSampler> shadow_sampler;
  std::unique_ptr<plume::RenderDescriptorSet> shadow_sampler_set;
  bool shadow_comparison_supported = false;
  // The near sun map the view being drawn samples, set by
  // Video::SetSunShadowNear. A null texture means the view has none.
  struct SunShadowNear {
    GuestTexture *texture = nullptr;
    f32 uv[4]{};
    f32 depth[2]{};
    f32 band = 0.0f;
  } sun_shadow_near;
  std::unique_ptr<plume::RenderPipelineLayout> pipeline_layout;
  std::unique_ptr<plume::RenderPipeline> gamma_correction_pipeline;
  std::unique_ptr<plume::RenderShader> gamma_correction_ps;
  // Exponent of the guest's scanout gamma ramp, captured by the
  // bdBuildGammaRampLUT hook: BD uploads ramp(x) = x^((2-sub)*mul/2) via
  // SetGammaRamp, default settings give x^0.5. Applied at present.
  float guest_gamma = 0.5f;

  // Per slot, so a pipelined frame cannot clobber an in-flight copy.
  std::unique_ptr<plume::RenderShader> occlusion_count_ps;
  // Vulkan stand-in for the D3D12 root UAV (main layout set 4). Unconditional
  // so VideoState has one layout for both backends.
  std::unique_ptr<plume::RenderDescriptorSet>
      occlusion_descriptor_set[kNumFrames];
  std::unique_ptr<plume::RenderBuffer> occlusion_counter[kNumFrames];
  std::unique_ptr<plume::RenderBuffer> occlusion_readback[kNumFrames];
  std::unique_ptr<plume::RenderBuffer> occlusion_zero; // UploadBuffer 4B (=0)
  bool occlusion_counting = false; // between D3DQuery_Issue BEGIN and END
  bool occlusion_result_pending[kNumFrames] =
      {}; // per-slot: counter->readback copy in flight
  u32 occlusion_last_count = kOcclusionFullCount; // default = visible
  // Keyed by destination depth format, so D32_FLOAT and D32_FLOAT_S8_UINT both
  // work without a PSO/DSV mismatch.
  std::unordered_map<plume::RenderFormat,
                     std::unique_ptr<plume::RenderPipeline>>
      copy_depth_pipelines_by_format;
  std::unique_ptr<plume::RenderShader> copy_vs;
  std::unique_ptr<plume::RenderShader> copy_color_ps;
  std::unique_ptr<plume::RenderShader> copy_depth_ps;

  // Indexed by tier: [0]=2x, [1]=4x, [2]=8x.
  std::unique_ptr<plume::RenderShader> resolve_msaa_color_ps[3];
  std::unique_ptr<plume::RenderShader> resolve_msaa_depth_ps[3];
  // Keyed by MsaaResolveKey(dst format, tier, depth).
  std::unordered_map<u64, std::unique_ptr<plume::RenderPipeline>>
      resolve_msaa_pipelines;

  // Keyed by destination RT format (resolve destinations often differ from the
  // back buffer). Built on demand by ResolveRtToTexture.
  std::unordered_map<plume::RenderFormat,
                     std::unique_ptr<plume::RenderPipeline>>
      resolve_pipelines_by_format;

  std::unique_ptr<plume::RenderShader> ao_occlusion_ps;
  std::unique_ptr<plume::RenderShader> gtao_occlusion_ps;
  std::unique_ptr<plume::RenderShader> ao_blur_ps;
  std::unique_ptr<plume::RenderShader> ao_composite_ps;
  std::unique_ptr<plume::RenderPipeline> ao_occlusion_pipeline;
  std::unique_ptr<plume::RenderPipeline> gtao_occlusion_pipeline;
  std::unique_ptr<plume::RenderPipeline> ao_blur_pipeline;
  // Keyed by AOCompositeKey(target format, sample count, view).
  std::unordered_map<u64, std::unique_ptr<plume::RenderPipeline>>
      ao_composite_pipelines;

  std::string backend_info;

  plume::RenderFormat depth_stencil_format =
      plume::RenderFormat::D32_FLOAT_S8_UINT;
  plume::RenderFormat scene_color_format =
      plume::RenderFormat::R16G16B16A16_FLOAT;

  plume::RenderSampleCounts supported_sample_mask =
      plume::RenderSampleCount::COUNT_1;

  // Slots 0..2 are valid null Texture2D/3D/Cube descriptors, and real
  // allocation starts after kNullTextureDescriptorCount.
  std::unique_ptr<plume::RenderDescriptorSet> texture_descriptor_set;
  std::vector<bool> descriptor_slot_used;
  std::unique_ptr<plume::RenderTexture>
      null_textures[kNullTextureDescriptorCount];
  std::unique_ptr<plume::RenderTextureView>
      null_texture_views[kNullTextureDescriptorCount];
  bool null_texture_barriers_submitted = false;

  // Slot 0 holds a default linear-clamp sampler used by every draw.
  std::unique_ptr<plume::RenderDescriptorSet> sampler_descriptor_set;
  std::vector<bool> sampler_descriptor_used;
  std::unique_ptr<plume::RenderSampler> default_sampler;
  std::unique_ptr<plume::RenderSampler> point_sampler;

  Video::OverlayDrawHook overlay_draw_hook;

  plume::RenderViewport viewport{0.0f, 0.0f, kDesignCanvasWidth,
                                 kDesignCanvasHeight, 0.0f, 1.0f};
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
  plume::RenderPipeline *current_pso = nullptr;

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
      {}; // per-slot: submitted, fence not yet awaited at reuse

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
  // frame boundary alongside the swap chain's own needsResize poll.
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

  GuestTexture *scene_depth = nullptr;

  GuestTexture *last_resolved_dst = nullptr;

  GuestTexture *fullscreen_chain_head = nullptr;

  // Sampled in place of slot 0 for the one draw PrefilterBlurSourceLocked
  // prepared it for.
  GuestTexture *prefiltered_slot0 = nullptr;

  // Written only through BindTextureSlot.
  GuestTexture *textures[16] = {};
  GuestShader *vertex_shader = nullptr;
  GuestShader *pixel_shader = nullptr;
  GuestVertexDeclaration *vertex_declaration = nullptr;
  GuestBuffer *index_buffer = nullptr;

  plume::RenderVertexBufferView vertex_views[16]{};
  plume::RenderInputSlot input_slots[16]{};
  plume::RenderIndexBufferView index_view{plume::RenderBufferReference{}, 0,
                                          plume::RenderFormat::R16_UINT};

  // Every GuestTexture holding entries in its per-(rt,ds) framebuffer cache.
  // NotifyTextureDestroyed walks this on any texture free (a framebuffer keyed
  // by a depth pointer outlives the surface otherwise).
  std::unordered_set<GuestTexture *> framebuffer_owners;

  // Textures PromoteForGPUWrite accepted, rescaled by ApplyHostScaleChange.
  // Guarded by promoted_mutex, never by mutex.
  std::mutex promoted_mutex;
  std::unordered_set<GuestTexture *> promoted;

  // Video::Reset leaves this in place. The texture lives for the whole process.
  GuestTexture *debug_texture = nullptr;

  // A resource released while frame N records is queued here and torn down only
  // after that slot's fence is awaited at reuse. See DrainSlot.
  DeferredDestroyQueue deferred_destroy[kNumFrames];

  // Cleared in DrainSlot on the slot's fence, which on a single queue also
  // covers the other slot's earlier submission.
  std::vector<std::unique_ptr<plume::RenderFramebuffer>>
      framebuffer_graveyard[kNumFrames];
  std::vector<std::unique_ptr<plume::RenderTexture>>
      texture_graveyard[kNumFrames];
  std::vector<std::unique_ptr<plume::RenderTextureView>>
      texture_view_graveyard[kNumFrames];

  // Host-owned VB/IB plume objects released while this slot recorded, held one
  // extra cycle for the same reason as texture_graveyard. Physical and
  // block-shared buffers use their own graveyard.
  std::vector<std::unique_ptr<plume::RenderBuffer>>
      buffer_graveyard[kNumFrames];

  std::vector<std::unique_ptr<plume::RenderTexture>> texture_free_backlog;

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
bool BuildFramebuffers(VideoState &s);
bool BuildPresentSemaphores(VideoState &s);
u32 AllocateSlot(VideoState &s);
u32 BindTextureSRVLocked(VideoState &s, GuestTexture *tex);
void ReleaseTextureSRVLocked(VideoState &s, GuestTexture *tex);
std::vector<std::unique_ptr<plume::RenderFramebuffer>>
RemoveTextureFramebuffersLocked(VideoState &s, GuestTexture *texture);
void RetireTextureBindingsLocked(VideoState &s, GuestTexture *dead);
// Null-rewrite and free every slot parked in descriptor_graveyard[slot].
// Callable only once that slot's fence has been awaited (DrainSlot entry).
void DrainDescriptorSlotsLocked(VideoState &s, u32 slot);
plume::RenderPipeline *GetOrCreateCopyDepthPipeline(VideoState &s,
                                                    plume::RenderFormat fmt);
plume::RenderPipeline *GetOrCreateResolvePipeline(VideoState &s,
                                                  plume::RenderFormat format);
plume::RenderPipeline *
GetOrCreateResolveMSAAPipeline(VideoState &s, plume::RenderFormat dst_format,
                               plume::RenderSampleCounts src_samples,
                               bool depth);
plume::RenderPipeline *GetOrCreateAOOcclusionPipeline(VideoState &s, bool gtao);
plume::RenderPipeline *GetOrCreateAOBlurPipeline(VideoState &s);
// With view set, the composite writes the occlusion term in place of the
// scene instead of multiplying the scene by it.
plume::RenderPipeline *
GetOrCreateAOCompositePipeline(VideoState &s, plume::RenderFormat format,
                               plume::RenderSampleCounts samples, bool view);
bool DiagShouldLog(u64 site, const GuestTexture *t, u32 *n_out);
void DestroyResourceNow(u32 guest_va, ResourceType type);
// Each sets a hook file's state to its value before the first title launch.
// Addresses are zeroed, never freed.
void ResetBlitShaders();
void ResetSurfaceLevels();
void ResetBeginVertices();
void ParkTextureGPUObjects(GuestTexture *tex);
plume::RenderColor ArgbToRenderColor(u32 argb);

} // namespace bd::gpu
