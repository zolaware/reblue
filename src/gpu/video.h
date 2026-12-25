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
#include <span>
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
struct PipelineState;
enum class ResourceType : u32;

inline constexpr u32 kOpaqueBlackArgb = 0xFF000000u;

class Video {
public:
  template <typename T>
  static void SetDirtyValue(bool &dirty_state, T &dest, const T &src) {
    if (dest != src) {
      dest = src;
      dirty_state = true;
    }
  }

  // Called before the runtime exists for the device, and at each title launch
  // for the title objects.
  static bool CreateHostDevice(const rex::NativeWindow &window, u32 window_w,
                               u32 window_h);

  static void BeginShutdown();

  // The device is leaked, since destroying it with live children is invalid on
  // Vulkan.
  static void Shutdown();

  // Only after every game thread has stopped and before game memory is freed.
  static void DetachTitle();

  // Only after DetachTitle, once the title memory is gone.
  static void Reset();

  // Both return before locking while bd.devmode was off at the last present. An
  // open group continues on the next command list and ends at a present.
  static void BeginEvent(std::string_view name);
  static void EndEvent();
  static bool EventsEnabled();

  static void Clear(u32 flags, u32 color_argb, float depth, u32 stencil);

  static void ClearTexture(GuestTexture *texture, u32 color_argb);

  static void Present(GuestTexture *frontBuffer = nullptr);

  static void SkipPresent();

  static void PresentOverlayFrame();

  // Called on the UI thread. The render thread rebuilds at the frame boundary.
  static void RequestResize();

  static void ApplyHostScaleChange();

  static void NotifyTextureDestroyed(GuestTexture *dead);

  static void ReissueSurface(GuestTexture *surface);

  static void RetireTextureBindings(GuestTexture *tex);

  static void QueueResourceDestroy(u32 guest_va, ResourceType type);

  // The slot whose fence covers every submitted use of an object retired
  // without state().mutex: the slot being recorded, or the last submitted one
  // while the recording slot is reclaimed.
  static u32 RetireSlot();

  static void SetTexture(u32 index, GuestTexture *texture);
  static void SetVertexShader(GuestShader *shader);
  static void SetPixelShader(GuestShader *shader);
  static void SetVertexDeclaration(GuestVertexDeclaration *decl);
  static void SetIndices(GuestBuffer *indices);
  static void SetVertexStream(u32 slot, const BufferRef &buffer, u32 stride);

  // BeginCommandList binds every stream slot again, so no slot may keep a
  // retired buffer. Takes state().mutex.
  static void ScrubBufferBindings(const nri::Buffer *buffer);

  using OverlayDrawHook =
      std::function<void(bd::gpu::CommandList &, u32 width, u32 height)>;
  static void SetOverlayDrawHook(OverlayDrawHook hook);

  // Set once at startup before the title runs.
  static void SetMoviePlayingTest(bool (*test)());

  // Called once per Swap. True skips the frame.
  static void SetSparseFrameTest(bool (*test)());

  static void SetSceneRenderScaleSource(f32 (*source)());

  static void SetGammaExponent(f32 exponent);

  static void PrecachePipeline(const PipelineState &state, bool priority);

  // Call before the title launches. The code must outlive the renderer and has
  // no alpha test version.
  static void ReplacePixelShader(u64 hash, std::span<const u8> code);

  // The far map's UV and depth map onto the near map as uv * uv[0..1] +
  // uv[2..3] and depth * depth[0] + depth[1]. A texture of 0 means the view has
  // none.
  struct SunShadowNear {
    u32 texture = 0;
    f32 uv[4]{1.0f, 1.0f, 0.0f, 0.0f};
    f32 depth[2]{1.0f, 0.0f};
    f32 band = 0.0f;
  };
  static void SetSunShadowNear(const SunShadowNear &nearMap);

  // Any thread.
  static void SetShadowPcfScale(f32 scale);

  // The pass takes its depth surface from a pool of its own, so it never takes
  // the one the far map's resolve lives in. Begin detaches the last resolve of
  // the near texture without a copy.
  static void BeginSunShadowNearPass(u32 texture_va);
  static void EndSunShadowNearPass();

  struct IndexPattern {
    nri::Buffer *indices = nullptr;
    u32 startIndex = 0;
    u32 indexCount = 0;
  };
  static IndexPattern QuadListPattern(u32 vertexCount);
  static IndexPattern TriangleFanPattern(u32 vertexCount);

  static bool BindDrawFramebufferLocked(bool color_clear_follows = false);

  static nri::Device *HostDevice();

  static u32 OutputWidth();
  static u32 OutputHeight();

  static const char *BackendName();

  static nri::Sample_t CvarMSAASampleCount();

  static const nri::PipelineLayout *MainPipelineLayout();

  static u32 BindTextureSRV(GuestTexture *tex);

  static void TrackResolveSource(u32 flags, GuestTexture *dst, u32 level = 0,
                                 u32 face = 0);
  static void ResolveRtToTexture(GuestTexture *dst);

  // Call before the draw binds its targets, and clear prefiltered_slot0 after
  // the draw.
  static bool PrefilterBlurSourceLocked(u32 device_guest);

  // projection holds 16 floats in host byte order, row major. Takes
  // state().mutex.
  static void DrawAmbientOcclusion(u32 depth_texture_va, const f32 *projection);

  static bool VertexShaderConstants(u32 device_guest, u32 reg,
                                    f32 (*values)[4], u32 count);

  static void SetPixelShaderConstant(u32 device_guest, u32 reg,
                                     const f32 (&value)[4]);

  // The vertices are in host byte order. Takes state().mutex.
  static void DrawTriangleStrip(u32 device_guest, const void *vertices,
                                u32 count, u32 stride);

  // Freed after the fence of the current slot, since the other list in flight
  // can use it.
  static void ParkTextureUntilFenceLocked(NRIPtr<nri::Texture> tex);
  static void ParkTextureUntilFenceLocked(NRIPtr<nri::Descriptor> view);

  // Takes state().mutex.
  static void ParkBufferUntilFence(NRIPtr<nri::Buffer> buffer);

  static void SetAlphaThreshold(float value);
  static float AlphaThreshold();

  // The ColorWriteEnable hook writes the device without BD's render state
  // cache. Negative means no override.
  static void SetColorWriteOverride(i32 value);
  static i32 ColorWriteOverride();

  static void SetAlphaTestMode(bool enable);

  static void SetViewport(const nri::Viewport &viewport);

  static void SetDefaultViewport(D3DDevice *device, GuestTexture *surface);

  static void FlushViewport();

  // Runs on the drawing thread without state().mutex, over a host byte order
  // copy of the vertices, and must not call a function that takes the mutex.
  // source is the title address of the vertices, 0 for a streamed draw.
  using UpVerticesFilter = void (*)(std::span<u8> vertices, u32 stride,
                                    u32 primitiveType, u32 source,
                                    const GuestTexture *texture0);
  static void SetUpVerticesFilter(UpVerticesFilter filter);

  // False means the caller must skip the draw. The caller holds state().mutex.
  static bool FlushRenderStateLocked(u32 device_guest);
};

} // namespace bd::gpu
