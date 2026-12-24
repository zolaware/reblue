/**
 * @file    gpu/video.h
 * @brief   The Video entry points of the singleton renderer.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <functional>
#include <memory>
#include <string_view>
#include <rex/platform/native_window.h>
#include <rex/types.h>

#include "gpu/command_list.h"
#include "gpu/nri_interface.h"

namespace bd::gpu {

struct D3DDevice;
struct GuestBuffer;
struct GuestShader;
struct GuestTexture;
struct GuestVertexDeclaration;
enum class ResourceType : u32;

class Video {
public:
  template <typename T>
  static void SetDirtyValue(bool &dirty_state, T &dest, const T &src) {
    if (dest != src) {
      dest = src;
      dirty_state = true;
    }
  }

  // Host setup runs pre-Runtime, and the guest tail completes after.
  static bool CreateHostDevice(const rex::NativeWindow &window, u32 window_w,
                               u32 window_h);

  // Shutdown stage 1: atomic store only, so it cannot deadlock against a guest
  // thread parked inside the renderer. After it returns BeginCommandList
  // refuses to open a list and every recording path no-ops.
  static void BeginShutdown();

  // Device and queue are deliberately leaked. Destroying the device with live
  // children is invalid on Vulkan.
  static void Shutdown();

  // From the title unload, after every game thread has stopped and before
  // game memory is freed. Waits for the GPU and destroys every host object
  // the title created. Safe when nothing was created.
  static void DetachTitle();

  // After DetachTitle, once the title memory is gone. Puts the renderer back
  // to its state before the first title launch without touching game memory.
  // The next CreateHostDevice keeps the device and swap chain, and rebuilds
  // the host heap, the back buffer and the boot replay.
  static void Reset();

  // Draw-time backstop for a draw that beats the first Clear. The caller holds
  // state().mutex.
  static void OpenCommandListLocked();

  // Group the commands recorded between the two calls under one name in a
  // capture. Both return before locking while bd.devmode was off at the last
  // present. A group open at a command list boundary continues on the next list.
  static void BeginEvent(std::string_view name);
  static void EndEvent();
  static bool EventsEnabled();

  static void Clear(u32 flags, u32 color_argb, float depth, u32 stencil);

  static void ClearTexture(GuestTexture *texture, u32 color_argb);

  static void Present(GuestTexture *frontBuffer = nullptr);

  static void SkipPresent();

  // Pre-Runtime present (installer): clear back buffer + overlay hook only.
  static void PresentOverlayFrame();

  // Called from the UI thread on window pixel size events. The rebuild itself
  // stays on the render thread at the frame boundary.
  static void RequestResize();

  static void SyncBackBufferSizeLocked();

  static void ResizeTexture(GuestTexture *tex, u32 width, u32 height);
  static void ResizeTexture(u32 texture_va, u32 width, u32 height);

  // Recreates the host resource at the texture's current logical size and
  // scale. Contents are dropped.
  static void RecreateTexture(GuestTexture *tex);

  // Before the engine's first GPU write to a texture: gives it the host scale
  // once if it is a plain render-capable 2D texture nothing has written yet.
  static void PromoteForGPUWrite(GuestTexture *tex);

  // Puts a host scaled texture back to scale 1 before its first CPU write.
  static void DemoteForCPUWrite(GuestTexture *tex);

  // Drops a texture from the promoted set. Call before it is freed.
  static void ForgetPromoted(GuestTexture *tex);

  // Once per Output generation step: moves every host-scaled texture and
  // surface to the new per-axis scale. The engine never sees a size change.
  static void ApplyHostScaleChange();

  static void NotifyTextureDestroyed(GuestTexture *dead);

  static void ReissueSurface(GuestTexture *surface);

  // The recreate path: keeps the texture's bound targets, slots and CPU memory.
  static void RetireTextureBindings(GuestTexture *tex);

  static void QueueResourceDestroy(u32 guest_va, ResourceType type);

  // The frame slot currently being recorded (0..kNumFrames-1), refusing the
  // slot Present is reclaiming: the same DrainSlot would free the object with
  // no fence covering an in-flight list. Cross-file retire queues stamp
  // entries with this so each drains on the matching slot's fence.
  static u32 RetireSlot(const char *what);

  static void SetTexture(u32 index, GuestTexture *texture);
  static void SetVertexShader(GuestShader *shader);
  static void SetPixelShader(GuestShader *shader);
  static void SetVertexDeclaration(GuestVertexDeclaration *decl);
  static void SetIndices(GuestBuffer *indices);
  // An empty buffer clears the slot.
  static void SetVertexStream(u32 slot, const BufferRef &buffer, u32 stride);

  // BeginCommandList force-dirties every stream slot, so a view left naming a
  // retired buffer would re-bind through it. Takes s.mutex.
  static void ScrubBufferBindings(const nri::Buffer *buffer);

  static bd::gpu::CommandList *CommandList();

  // UINT32_MAX if full. Needs exclusive VideoState: hold state().mutex, or run
  // while the render thread is parked holding it.
  static u32 AllocateBindlessSlot();

  // Rewrites the slot's SRV to the 2D null sentinel so stale indices still
  // sample a live descriptor. Same access contract as the allocator. No-op for
  // UINT32_MAX / sentinels.
  static void FreeBindlessSlot(u32 slot);

  // FreeBindlessSlot for a caller that already has exclusive
  // VideoState, like the overlay pass under a parked Present. Takes no lock.
  static void FreeBindlessSlotLocked(u32 slot);

  // Invoked from Present after the gamma composite with the list, whose target
  // is the back buffer, and its size. No-op if unset.
  using OverlayDrawHook =
      std::function<void(bd::gpu::CommandList &, u32 width, u32 height)>;
  static void SetOverlayDrawHook(OverlayDrawHook hook);

  // The engine state the renderer reads, set once at startup before the title
  // runs. An unset test reads as false and an unset source as 1.

  // While true, the frame pace is 30 fps and the present keeps the design
  // canvas ratio unless the output stretches.
  static void SetMoviePlayingTest(bool (*test)());

  // Called once per Swap. True skips the frame rather than presenting it.
  static void SetSparseFrameTest(bool (*test)());

  // While true, the sun shadow keeps BD's own coverage.
  static void SetEventSceneTest(bool (*test)());

  // True during a tick whose camera does not continue the last one.
  static void SetCameraCutTest(bool (*test)());

  // The render rate of the scene view.
  static void SetSceneRenderScaleSource(f32 (*source)());

  // Fills the base technique and the render pass of the VisualObject at
  // visual_va, leaving either unchanged when it cannot be read.
  using ModelTechniqueReader = void (*)(u32 visual_va, u32 &technique,
                                        u32 &render_pass);
  static void SetModelTechniqueReader(ModelTechniqueReader reader);

  // Resets the bloom and reflection size caches and the reflection visibility.
  // The engine calls it after each stage load and unload, since a new stage
  // rebuilds those objects at their stock sizes.
  static void InvalidateStageCaches();

  // The near sun map the receivers of the view being drawn sample: the game
  // texture it resolved into, and the far map's UV and depth mapped onto it
  // (uv * uv[0..1] + uv[2..3], depth * depth[0] + depth[1]). The engine sets it
  // after the near pass and clears it when the next view builds its far map.
  // A texture of 0 means the view has none.
  struct SunShadowNear {
    u32 texture = 0;
    f32 uv[4]{1.0f, 1.0f, 0.0f, 0.0f};
    f32 depth[2]{1.0f, 0.0f};
    f32 band = 0.0f;
  };
  static void SetSunShadowNear(const SunShadowNear &nearMap);

  // Around the near sun map's pass. Its depth surface comes from a pool of its
  // own, so neither pass takes the surface the other's resolve still lives in
  // and copies it out first. Begin detaches the near texture's last resolve
  // without copying it, since the pass replaces it.
  static void BeginSunShadowNearPass(u32 texture_va);
  static void EndSunShadowNearPass();

  // Range of a persistent index buffer that draws a quad list or a triangle fan
  // as a triangle list, 32-bit. 'indices' is nullptr when there is no buffer.
  struct IndexPattern {
    nri::Buffer *indices = nullptr;
    u32 startIndex = 0;
    u32 indexCount = 0;
  };
  static IndexPattern QuadListPattern(u32 vertexCount);
  static IndexPattern TriangleFanPattern(u32 vertexCount);

  static bool BindDrawFramebufferLocked(bool color_clear_follows = false);

  static nri::Device *HostDevice();

  // Live swapchain dimensions, or 0 if no swapchain yet.
  static u32 OutputWidth();
  static u32 OutputHeight();

  // "D3D12" / "Vulkan", known before any device exists.
  static const char *BackendName();

  // bd_msaa (0/2/4/8) clamped to supported_sample_mask, or 1 when off or
  // unsupported. Boot-latched, so runtime writes apply on the next reboot.
  static nri::Sample_t CvarMSAASampleCount();

  // Shared by every pipeline so descriptor set bindings survive pipeline
  // switches.
  static const nri::PipelineLayout *MainPipelineLayout();

  // Allocate a bindless slot for host-owned 'tex' and bind its SHADER_READ
  // view. UINT32_MAX if full. Re-allocates only when descriptorIndex is still
  // UINT32_MAX.
  static u32 BindTextureSRV(GuestTexture *tex);

  // D3DDevice_Resolve: copy the bound RT[0] into a CPU-sampleable destination
  // (Xenos EDRAM-to-main-memory resolve, a CopyResource on D3D12). dst must be
  // a non-null host-owned GuestTexture with a live host texture.
  static void TrackResolveSource(u32 flags, GuestTexture *dst, u32 level = 0,
                                 u32 face = 0);
  static void ResolveRtToTexture(GuestTexture *dst);

  // Before a post blur draw: averages its slot 0 source down until the taps
  // are one texel apart, and points prefiltered_slot0 at the result. Call
  // before the draw's framebuffer bind, and clear prefiltered_slot0 after the
  // draw. False when the draw needs no prefilter.
  static bool PrefilterBlurSourceLocked(u32 device_guest);

  // Darkens the bound scene color target by screen space ambient occlusion.
  // depth_texture_va is the guest address of the destination texture of the
  // main view's depth resolve, and projection its 16 floats in host byte order,
  // row major. Takes state().mutex. Does nothing with bd.ambient_occlusion off.
  static void DrawAmbientOcclusion(u32 depth_texture_va, const f32 *projection);

  // Reads count float4 vertex shader constants of the device. False when they
  // do not resolve.
  static bool VertexShaderConstants(u32 device_guest, u32 reg,
                                    f32 (*values)[4], u32 count);

  // Writes one float4 pixel shader constant of the device.
  static void SetPixelShaderConstant(u32 device_guest, u32 reg,
                                     const f32 (&value)[4]);

  // Draws a triangle strip from host memory with the state bound on the device.
  // The vertices are in host byte order. Takes state().mutex.
  static void DrawTriangleStrip(u32 device_guest, const void *vertices,
                                u32 count, u32 stride);

  // The other in-flight list may still reference it. Freed by DrainSlot. Takes
  // state().mutex.
  static void ParkTextureUntilFence(NRIPtr<nri::Texture> tex);
  static void ParkTextureUntilFence(NRIPtr<nri::Descriptor> view);

  // The ParkTextureUntilFence pair for a caller that already has exclusive
  // VideoState. Take no lock.
  static void ParkTextureUntilFenceLocked(NRIPtr<nri::Texture> tex);
  static void ParkTextureUntilFenceLocked(NRIPtr<nri::Descriptor> view);

  // Same one-extra-cycle deferral for an owned vertex or index buffer: DrainSlot
  // only awaited the reused slot's fence, but the other in-flight list can
  // still have it bound.
  static void ParkBufferUntilFence(NRIPtr<nri::Buffer> buffer);

  // ALPHAREF feeds the SharedConstants cbuffer. Set by bdSetRenderState (arg
  // 100), and read when SharedConstants is rebuilt.
  static void SetAlphaThreshold(float value);
  static float AlphaThreshold();

  // The color write mask the device holds when it differs from BD's render
  // state cache. Set by the ColorWriteEnable hook, cleared once bdSetRenderState
  // really writes the state again. Negative means no override.
  static void SetColorWriteOverride(i32 value);
  static i32 ColorWriteOverride();

  // Alpha-to-coverage is gated on multi-sample RTs. Called when the bound RT or
  // its sample count changes.
  static void SetAlphaTestMode(bool enable);

  // Replaces the X360 guest SDK default viewport handling (D3D__SetSurfaceInfo
  // INT32_MAX sentinel chain): sets host viewport to the full surface extent
  // and mirrors it into device->viewport at D3DDevice byte offset 0x3058.
  static void SetDefaultViewport(D3DDevice *device, GuestTexture *surface);

  static void FlushViewport();

  // Held across the 2D overlay drain, where every draw's vertices are in
  // design canvas coordinates and get fit to the render rect one at a time.
  static void SetDesignCanvasDrain(bool on);
  static bool DesignCanvasDrain();

  // False means a precondition failed and the caller must skip the draw. The
  // caller holds state().mutex.
  static bool FlushRenderStateLocked(u32 device_guest);
};

} // namespace bd::gpu
