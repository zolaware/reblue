/**
 * @file    gpu/draw_bindings.cpp
 * @brief   The Set* binders: the guest device's texture, shader, stream and
 *          viewport state mirrored into VideoState for the draw path to read.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "gpu/frame.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <mutex>
#include <utility>

#include "gpu/host_resource_heap.h"
#include "gpu/surface_registry.h"

namespace bd::gpu {

// ALPHAREF mirror for SharedConstants. Set by the bdSetRenderState hook (arg
// 100), and read when SharedConstants is rebuilt.
namespace {
std::atomic<u32> g_alpha_threshold_bits{0};
std::atomic<i32> g_color_write_override{-1};
f32 (*g_sceneRenderScale)() = nullptr;
} // namespace

void Video::SetTexture(u32 index, GuestTexture *texture) {
  if (index >= 16)
    return;
  // A null SetTexture is not an unbind on Xenos: it clears a bookkeeping
  // pointer and leaves the fetch constant alone, so the slot keeps its last
  // non-null texture until a real bind replaces it.
  if (texture == nullptr)
    return;
  auto &s = state();
  std::lock_guard lock(s.mutex);
  if (texture->texture) {
    BindTextureSRVLocked(s, texture);
    // SharedConstants substitution samples the source as a Texture2D, which an
    // MSAA descriptor cannot back.
    GuestTexture *content = texture->Content();
    if (content != texture && content->sampleCount == 1)
      BindTextureSRVLocked(s, content);
  }
  s.BindTextureSlot(index, texture);
}

void Video::SetVertexShader(GuestShader *shader) {
  auto &s = state();
  std::lock_guard lock(s.mutex);
  SetDirtyValue(s.dirtyStates.pipelineState, s.pipelineState.vertexShader,
                shader);
}

void Video::SetPixelShader(GuestShader *shader) {
  auto &s = state();
  std::lock_guard lock(s.mutex);
  SetDirtyValue(s.dirtyStates.pipelineState, s.pipelineState.pixelShader,
                shader);
}

void Video::SetVertexDeclaration(GuestVertexDeclaration *decl) {
  auto &s = state();
  std::lock_guard lock(s.mutex);
  SetDirtyValue(s.dirtyStates.pipelineState,
                s.pipelineState.vertexDeclaration, decl);
}

void Video::SetIndices(GuestBuffer *indices) {
  auto &s = state();
  std::lock_guard lock(s.mutex);
  BufferRef new_view;
  auto new_type = nri::IndexType::UINT16;
  u32 new_base = 0;
  if (indices && indices->hasBuffer()) {
    new_view = indices->bufferRef(0);
    new_type = indices->indexType;
    // Index buffers share large blocks, so a view of the whole block stays
    // bound across them.
    const u64 index_size = new_type == nri::IndexType::UINT32 ? 4 : 2;
    if (new_view.offset % index_size == 0) {
      new_base = static_cast<u32>(new_view.offset / index_size);
      new_view.offset = 0;
    }
  }
  s.index_base = new_base;
  SetDirtyValue(s.dirtyStates.indices, s.index_view, new_view);
  SetDirtyValue(s.dirtyStates.indices, s.index_type, new_type);
}

void Video::ScrubBufferBindings(const nri::Buffer *buffer) {
  if (!buffer)
    return;
  auto &s = state();
  std::lock_guard lock(s.mutex);
  for (u32 i = 0; i < 16; ++i) {
    if (s.vertex_views[i].buffer != buffer)
      continue;
    s.vertex_views[i].buffer = nullptr;
    s.vertex_views[i].offset = 0;
    s.dirtyStates.MarkVertexStream(i);
  }
  if (s.index_view.buffer == buffer) {
    s.index_view = {};
    s.index_base = 0;
    s.dirtyStates.indices = true;
  }
}

void Video::SetVertexStream(u32 slot, const BufferRef &buffer, u32 stride) {
  if (slot >= 16)
    return;
  auto &s = state();
  std::lock_guard lock(s.mutex);
  // Expanding the dirty range only on a real change lets FlushRenderState skip
  // the per-draw 16-slot vertex buffer bind, and bind just [first, last] when
  // something did move.
  auto &view = s.vertex_views[slot];
  bool dirty = false;
  SetDirtyValue<const nri::Buffer *>(dirty, view.buffer, buffer.buffer);
  SetDirtyValue(dirty, view.offset, buffer.offset);
  SetDirtyValue(dirty, view.stride, stride);
  if (dirty)
    s.dirtyStates.MarkVertexStream(slot);
  SetDirtyValue(s.dirtyStates.pipelineState,
                s.pipelineState.vertexStrides[slot], static_cast<u8>(stride));
}

void Video::SetColorWriteOverride(i32 value) {
  g_color_write_override.store(value, std::memory_order_relaxed);
}

i32 Video::ColorWriteOverride() {
  return g_color_write_override.load(std::memory_order_relaxed);
}

void Video::SetAlphaThreshold(float value) {
  g_alpha_threshold_bits.store(std::bit_cast<u32>(value),
                               std::memory_order_relaxed);
}

float Video::AlphaThreshold() {
  return std::bit_cast<float>(
      g_alpha_threshold_bits.load(std::memory_order_relaxed));
}

void Video::SetAlphaTestMode(bool enable) {
  auto &s = state();
  SetDirtyValue<bool>(s.dirtyStates.pipelineState, s.pipelineState.alphaTest,
                      enable);
}

void Video::SetViewport(const nri::Viewport &viewport) {
  auto &s = state();
  bool &dirty = s.dirtyStates.viewport;
  SetDirtyValue(dirty, s.viewport.x, viewport.x);
  SetDirtyValue(dirty, s.viewport.y, viewport.y);
  SetDirtyValue(dirty, s.viewport.width, viewport.width);
  SetDirtyValue(dirty, s.viewport.height, viewport.height);
  SetDirtyValue(dirty, s.viewport.depthMin, viewport.depthMin);
  SetDirtyValue(dirty, s.viewport.depthMax, viewport.depthMax);
  s.dirtyStates.scissorRect = s.dirtyStates.scissorRect || dirty;
}

void Video::SetDefaultViewport(D3DDevice *device, GuestTexture *surface) {
  if (surface == nullptr)
    return;

  SetViewport({.x = 0.0f,
               .y = 0.0f,
               .width = static_cast<float>(surface->width),
               .height = static_cast<float>(surface->height),
               .depthMin = 0.0f,
               .depthMax = 1.0f});

  if (device != nullptr) {
    device->viewport.X = 0;
    device->viewport.Y = 0;
    device->viewport.Width = surface->width;
    device->viewport.Height = surface->height;
    device->viewport.MinZ = 0.0f;
    device->viewport.MaxZ = 1.0f;
  }
}

void Video::SetSunShadowNear(const SunShadowNear &nearMap) {
  auto &s = state();
  std::lock_guard lock(s.mutex);
  auto &held = s.sun_shadow_near;
  held.texture =
      nearMap.texture
          ? HostResourceHeap::FromGuest<GuestTexture>(nearMap.texture)
          : nullptr;
  std::copy_n(nearMap.uv, 4, held.uv);
  std::copy_n(nearMap.depth, 2, held.depth);
  held.band = nearMap.band;
}

void Video::BeginSunShadowNearPass(u32 texture_va) {
  constexpr u8 kSunShadowNearPool = 1;
  SurfaceRegistry::SetPool(kSunShadowNearPool);
  auto &s = state();
  std::lock_guard lock(s.mutex);
  if (auto *texture = HostResourceHeap::FromGuest<GuestTexture>(texture_va))
    DetachSourceSurfaceLocked(s, texture);
}

void Video::EndSunShadowNearPass() { SurfaceRegistry::SetPool(0); }

f32 SceneRenderScale() {
  return g_sceneRenderScale ? g_sceneRenderScale() : 1.0f;
}

void Video::SetSceneRenderScaleSource(f32 (*source)()) {
  g_sceneRenderScale = source;
}

void Video::FlushViewport() {
  auto &s = state();
  if (!s.command_list)
    return;

  float kx = 1.0f;
  float ky = 1.0f;
  BoundTargetScale(s, kx, ky);

  if (s.dirtyStates.viewport) {
    nri::Viewport vp = s.viewport;
    vp.x *= kx;
    vp.y *= ky;
    vp.width *= kx;
    vp.height *= ky;
    if (vp.depthMin > vp.depthMax)
      std::swap(vp.depthMin, vp.depthMax);
    s.command_list->SetViewport(vp);
    s.dirtyStates.viewport = false;
  }

  if (s.dirtyStates.scissorRect) {
    // Scissor always tracks the viewport extent.
    const auto left = std::lround(s.viewport.x * kx);
    const auto top = std::lround(s.viewport.y * ky);
    const auto right = std::lround((s.viewport.x + s.viewport.width) * kx);
    const auto bottom = std::lround((s.viewport.y + s.viewport.height) * ky);
    s.command_list->SetScissor(
        {.x = static_cast<i16>(left),
         .y = static_cast<i16>(top),
         .width = static_cast<nri::Dim_t>(std::max(right - left, 0l)),
         .height = static_cast<nri::Dim_t>(std::max(bottom - top, 0l))});
    s.dirtyStates.scissorRect = false;
  }
}

} // namespace bd::gpu
