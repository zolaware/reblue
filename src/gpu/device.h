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
#include <unordered_set>
#include <utility>
#include <vector>

#include "gpu/nri_interface.h"

#include "gpu/command_list.h"
#include "gpu/descriptors.h"
#include "gpu/occlusion.h"
#include "gpu/output.h"
#include "gpu/pipeline/pipeline_state.h"
#include "gpu/resources.h"
#include "gpu/video.h"

namespace bd::gpu {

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

NRIPtr<nri::Buffer> CreateHostBuffer(const nri::BufferDesc &desc,
                                     nri::MemoryLocation location,
                                     const char *tag);
NRIPtr<nri::Texture> CreateHostTexture(const nri::TextureDesc &desc,
                                       std::string_view tag);
NRIPtr<nri::Descriptor> CreateHostTextureView(const nri::TextureViewDesc &desc,
                                              const char *tag);
NRIPtr<nri::Descriptor> CreateHostBufferView(const nri::BufferViewDesc &desc,
                                             const char *tag);
NRIPtr<nri::Fence> CreateHostFence(u64 initial, const char *tag);
// Any thread.
NRIPtr<nri::Pipeline>
CreateHostGraphicsPipeline(const nri::GraphicsPipelineDesc &desc,
                           std::string_view tag);

// Safe before the device exists.
bool CheckDeviceRemoved(const char *context);
bool ReportDeviceLostResult(nri::Result result, const char *context);

bool DeviceIsLost();

// Split because on discrete AMD GPU_UPLOAD makes CPU writes slow and UPLOAD
// makes every fetch cross PCIe.
enum class GeometryClass { Static, Dynamic };
nri::MemoryLocation GeometryMemory(GeometryClass cls);

u32 CurrentRenderPassId();

f32 SceneRenderScale();

// With one, the CPU would wait for the GPU between every two frames.
constexpr u32 kNumFrames = 2;

// Holds title resources until the fence of their frame slot, since replayed
// draw records can use the header after the release.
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

  // Call before the resource is freed, since its address can then be queued
  // again.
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

struct SwapChainImage {
  nri::Texture *texture = nullptr;
  NRIPtr<nri::Descriptor> view;
  // Per image, since it stays in use until the image is acquired again.
  NRIPtr<nri::Fence> release;
  nri::AccessLayoutStage state = kStateUndefined;

  Attachment Target() { return {texture, view.get(), &state}; }
};

struct SwapChain {
  // Declared first, so the views are destroyed before it.
  NRIPtr<nri::SwapChain> chain;
  std::vector<SwapChainImage> images;
  // UNORM, since the gamma pass writes encoded values. The surface can offer
  // only the sRGB format of the same layout.
  nri::Format format = nri::Format::UNKNOWN;
  u32 width = 0;
  u32 height = 0;
  // A Vulkan surface can pick another size.
  u32 requested_width = 0;
  u32 requested_height = 0;
  bool vsync = false;
};

enum class FullscreenOutput : u8 {
  Copy,
  ReplaceRGB,
  MultiplyRGB,
};

class FullscreenPipelines {
public:
  const nri::Pipeline *GetOrCreate(const void *bytecode, u64 size,
                                   nri::Format format, const char *tag,
                                   FullscreenOutput output =
                                       FullscreenOutput::Copy,
                                   nri::Sample_t samples = 1);

private:
  struct Entry {
    const void *bytecode;
    nri::Format format;
    FullscreenOutput output;
    nri::Sample_t samples;
    NRIPtr<nri::Pipeline> pipeline;
  };
  std::vector<Entry> entries_;
};

struct DrawState {
  GuestTexture *render_target = nullptr;
  GuestTexture *depth_stencil = nullptr;

  // Bound for a draw without a target, as on the console.
  GuestTexture *back_buffer_surface = nullptr;

  GuestTexture *last_drawn_rt = nullptr;

  GuestTexture *last_resolved_dst = nullptr;

  GuestTexture *fullscreen_chain_head = nullptr;

  GuestTexture *prefiltered_slot0 = nullptr;

  // Written only through BindTextureSlot.
  GuestTexture *textures[16] = {};

  nri::VertexBufferDesc vertex_views[16]{};
  BufferRef index_view;
  u32 index_base = 0;
  nri::IndexType index_type = nri::IndexType::UINT16;

  bool draw_framebuffer_bound = false;
  bool sources_transitioned = false;
  u64 sources_generation = 0;
  GuestTexture *sources_rt = nullptr;
  GuestTexture *sources_ds = nullptr;
  GuestTexture *bound_fb_rt = nullptr;
  GuestTexture *bound_fb_ds = nullptr;

  bool frame_present_committed = false;

  nri::Viewport viewport{0.0f, 0.0f, kDesignCanvasWidth, kDesignCanvasHeight,
                         0.0f, 1.0f};
  PipelineState pipelineState{};
  DirtyStates dirtyStates{true};
  u64 vsConstantGroups = 0;
  u64 psConstantGroups = 0;
  const nri::Pipeline *current_pso = nullptr;
  // Valid while current_pso is set.
  PipelineState bound_pipeline_state{};

  // Touched only under mutex.
  std::vector<std::string> open_events;

  struct SunShadowNear {
    GuestTexture *texture = nullptr;
    f32 uv[4]{};
    f32 depth[2]{};
    f32 band = 0.0f;
  } sun_shadow_near;

  // BD uploads ramp(x) = x^((2 - sub) * mul / 2), and the default settings give
  // 0.5.
  float guest_gamma = 0.5f;

  bool occlusion_counting = false;
  u32 occlusion_last_count = kOcclusionFullCount;

  void BindTextureSlot(u32 index, GuestTexture *texture) {
    if (textures[index] == texture)
      return;
    textures[index] = texture;
    GuestTexture::MarkStateChanged();
  }
};

struct FrameSlot {
  CommandList command_list;
  NRIPtr<nri::Fence> acquire_semaphore;
  u64 fence_value = 0;
  bool submitted = false;

  // Per slot, so a pipelined frame cannot overwrite a copy in flight.
  NRIPtr<nri::Buffer> occlusion_counter;
  NRIPtr<nri::Descriptor> occlusion_counter_view;
  NRIPtr<nri::Buffer> occlusion_readback;
  nri::AccessStage occlusion_counter_access{};
  bool occlusion_result_pending = false;

  // Cleared on the slot's fence, which on a single queue also covers the other
  // slot's earlier submission.
  std::vector<NRIPtr<nri::Texture>> retired_textures;
  std::vector<NRIPtr<nri::Descriptor>> retired_views;
  std::vector<NRIPtr<nri::Buffer>> retired_buffers;

  // Descriptors are read at GPU execution, so the null rewrite waits for the
  // fence.
  struct RetiredDescriptor {
    u32 slot;
    u32 null_index;
  };
  std::vector<RetiredDescriptor> retired_descriptors;

  // Only after the slot's fence.
  void ReleaseRetiredLocked(VideoState &s);
};

struct VideoState : DrawState {
  // Released, never destroyed, by Shutdown.
  NRIPtr<nri::Device> device;
  nri::Queue *queue = nullptr;
  FrameSlot slots[kNumFrames];
  // command_list is an alias of the list in slots[frame]. frame is atomic
  // because it is read without the mutex.
  CommandList *command_list = nullptr;
  NRIPtr<nri::Buffer> zero_buffer;
  NRIPtr<nri::Fence> frame_fence;
  u64 last_submitted_value = 0;
  std::atomic<u32> frame{0};
  u32 next_frame = 1 % kNumFrames;
  std::atomic<i32> reclaiming_slot{-1};
  u32 recording_slot() const { return frame.load(std::memory_order_relaxed); }
  FrameSlot &RecordingSlot() { return slots[recording_slot()]; }

  nri::Window window{};
  SwapChain swap_chain;

  NRIPtr<nri::PipelineLayout> pipeline_layout;
  bool shadow_comparison_supported = false;
  const nri::Pipeline *gamma_correction_pipeline = nullptr;
  FullscreenPipelines fullscreen_pipelines;

  // Bit N set means N samples per pixel work for color and depth targets.
  u32 supported_sample_mask = 1;

  NRIPtr<nri::DescriptorPool> descriptor_pool;
  DescriptorSlots texture_slots;
  NRIPtr<nri::Texture> null_textures[kNullTextureDescriptorCount];
  NRIPtr<nri::Descriptor> null_texture_views[kNullTextureDescriptorCount];
  nri::AccessLayoutStage null_texture_states[kNullTextureDescriptorCount] = {
      kStateUndefined, kStateUndefined, kStateUndefined};

  DescriptorSlots sampler_slots;
  SamplerCache sampler_cache;
  NRIPtr<nri::Descriptor> default_sampler;
  NRIPtr<nri::Descriptor> point_sampler;

  Video::OverlayDrawHook overlay_draw_hook;

  std::mutex mutex;
  bool ready = false;

  // Separate from ready, which would let PresentOverlayFrame run when cleared.
  std::atomic<bool> shutting_down{false};

  bool command_list_open = false;

  std::atomic<bool> events_enabled{false};

  // Set on the UI thread, consumed by Present.
  std::atomic<bool> resize_requested{false};

  // Guarded by promoted_mutex, never by mutex.
  std::mutex promoted_mutex;
  std::unordered_set<GuestTexture *> promoted;

  GuestTexture *debug_texture = nullptr;

  DeferredDestroyQueue deferred_destroy;

  std::vector<NRIPtr<nri::Texture>> texture_free_backlog;
};

VideoState &state();

bool BuildPipelineLayout(VideoState &s);
bool BuildCopyPipeline(VideoState &s);
// Waits for the GPU. The open command list must not use a swap chain image.
// Leaves no images while the window has no area.
bool BuildSwapChain(VideoState &s, u32 width, u32 height);
u32 BindTextureSRVLocked(VideoState &s, GuestTexture *tex);
void ReleaseTextureSRVLocked(VideoState &s, GuestTexture *tex);
void RetireTextureBindingsLocked(VideoState &s, GuestTexture *dead);
enum class DroppedDraw : u8 { NoShader, NoPipeline, NoTarget, NoSeed };
bool DiagShouldLog(DroppedDraw kind, const GuestTexture *t, u32 *n_out);
// Only once the GPU finished with them. Takes state().mutex.
void DestroyResources(std::span<const ResourceEntry> entries);
// Addresses are zeroed, never freed.
void ResetBeginVertices();
nri::Color32f ArgbToColor(u32 argb);

} // namespace bd::gpu
