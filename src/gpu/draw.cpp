/**
 * @file    gpu/draw.cpp
 * @brief   The guest device state mirrored into VideoState, and what every
 *          draw flushes: the guest render state read, the PSO lookup, and the
 *          constant buffer uploads.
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
#include <cstring>
#include <mutex>
#include <utility>

#include <rex/platform/perf.h>
#include <rex/xenos/register.h>

#include "core/logging.h"
#include "core/mem.h"
#include "gpu/backend.h"
#include "gpu/constant_buffers.h"
#include "gpu/format.h"
#include "gpu/host_heap.h"
#include "gpu/pipeline/pipeline_cache.h"
#include "gpu/pipeline/pipeline_precache.h"
#include "gpu/surface_registry.h"

namespace bd::gpu {
namespace {

std::atomic<u32> g_alpha_threshold_bits{0};
std::atomic<i32> g_color_write_override{-1};
f32 (*g_sceneRenderScale)() = nullptr;

constexpr u32 kPatternMaxQuads = 16384;
constexpr u32 kPatternMaxFanTriangles = 1024;
constexpr u32 kFanPatternStart = kPatternMaxQuads * 6;
constexpr u32 kPatternIndexCount =
    kFanPatternStart + kPatternMaxFanTriangles * 3;

// Built once at a fixed size, since a rebuild mid-frame would free a buffer the
// open command list uses.
nri::Buffer *PatternIndexBuffer() {
  static auto &s_buffer = *new NRIPtr<nri::Buffer>;
  static std::once_flag s_once;
  std::call_once(s_once, []() {
    if (!Video::HostDevice())
      return;
    s_buffer = CreateHostBuffer({.size = kPatternIndexCount * sizeof(u32),
                                 .usage = nri::BufferUsageBits::INDEX},
                                GeometryMemory(GeometryClass::Static),
                                "pattern-ib");
    if (!s_buffer)
      return;
    const auto &nri = NRIInterface::Get();
    auto *mapped =
        static_cast<u32 *>(nri.MapBuffer(*s_buffer, 0, nri::WHOLE_SIZE));
    if (!mapped) {
      REXBD_ERROR("PatternIndexBuffer: map failed, quad list and triangle fan "
                  "draws will be skipped");
      s_buffer.reset();
      return;
    }
    for (u32 q = 0; q < kPatternMaxQuads; ++q) {
      const u32 v = q * 4;
      u32 *o = mapped + q * 6;
      o[0] = v + 0;
      o[1] = v + 1;
      o[2] = v + 2;
      o[3] = v + 0;
      o[4] = v + 2;
      o[5] = v + 3;
    }
    for (u32 t = 0; t < kPatternMaxFanTriangles; ++t) {
      u32 *o = mapped + kFanPatternStart + t * 3;
      o[0] = 0;
      o[1] = t + 1;
      o[2] = t + 2;
    }
    nri.UnmapBuffer(*s_buffer);
  });
  return s_buffer.get();
}

void ReadDeviceRenderState(VideoState &s, u32 device_guest) {
  const auto *dev = bd::mem::at<const D3DDevice>(device_guest);
  if (!dev)
    return;
  rex::xenos::reg::RB_BLENDCONTROL blend{};
  blend.value = dev->rbBlendControl0;
  const u32 color_control = dev->rbColorControl;

  bool &dirty = s.dirtyStates.pipelineState;
  PipelineState &ps = s.pipelineState;

  Video::SetDirtyValue(dirty, ps.alphaBlendEnable,
                       (color_control & 0x80000000u) != 0);
  Video::SetDirtyValue(dirty, ps.srcBlend,
                       ConvertBlendMode(blend.color_srcblend));
  Video::SetDirtyValue(dirty, ps.blendOp,
                       ConvertBlendOp(blend.color_comb_fcn));
  Video::SetDirtyValue(dirty, ps.destBlend,
                       ConvertBlendMode(blend.color_destblend));
  Video::SetDirtyValue(dirty, ps.srcBlendAlpha,
                       ConvertBlendMode(blend.alpha_srcblend));
  Video::SetDirtyValue(dirty, ps.blendOpAlpha,
                       ConvertBlendOp(blend.alpha_comb_fcn));
  Video::SetDirtyValue(dirty, ps.destBlendAlpha,
                       ConvertBlendMode(blend.alpha_destblend));

  // Read from the title cache because the register enable bits are suppressed.
  const auto *rs = bd::mem::at<const BdRenderStateCache>(addr::kRenderStateCache);
  if (rs) {
    Video::SetDirtyValue(dirty, ps.zEnable, rs->zEnable != 0u);
    // An unwritten ZFUNC reads 0, which is NEVER. The runtime default is
    // LESSEQUAL with depth writes on.
    const u32 z_func = rs->zFunc;
    Video::SetDirtyValue(dirty, ps.zFunc,
                         z_func ? ConvertCompareFunc(z_func)
                                : nri::CompareOp::LESS_EQUAL);
    Video::SetDirtyValue(dirty, ps.zWriteEnable,
                         z_func == 0u || rs->zWriteEnable != 0u);
    Video::SetDirtyValue(dirty, ps.cullMode, ConvertCullMode(rs->cullMode));
    Video::SetDirtyValue(dirty, ps.fillMode, ConvertFillMode(rs->fillMode));
    const i32 color_write_override = Video::ColorWriteOverride();
    Video::SetDirtyValue(dirty, ps.colorWriteEnable,
                         color_write_override >= 0
                             ? static_cast<u32>(color_write_override) & 0xFu
                             : rs->colorWriteEnable & 0xFu);

    auto mask_or_default = [](be_u32 v) -> u8 {
      return v ? static_cast<u8>(v & 0xFFu) : 0xFFu;
    };
    Video::SetDirtyValue(dirty, ps.stencilEnable, rs->stencilEnable != 0u);
    Video::SetDirtyValue(dirty, ps.stencilTwoSided,
                         rs->twoSidedStencilMode != 0u);
    Video::SetDirtyValue(dirty, ps.stencilFail,
                         ConvertStencilOp(rs->stencilFail));
    Video::SetDirtyValue(dirty, ps.stencilZFail,
                         ConvertStencilOp(rs->stencilZFail));
    Video::SetDirtyValue(dirty, ps.stencilPass,
                         ConvertStencilOp(rs->stencilPass));
    Video::SetDirtyValue(dirty, ps.stencilFunc,
                         ConvertCompareFunc(rs->stencilFunc));
    Video::SetDirtyValue(dirty, ps.stencilRef,
                         static_cast<u8>(rs->stencilRef & 0xFFu));
    Video::SetDirtyValue(dirty, ps.stencilMask,
                         mask_or_default(rs->stencilMask));
    Video::SetDirtyValue(dirty, ps.stencilWriteMask,
                         mask_or_default(rs->stencilWriteMask));
  }
}

// Every writer of the float constants flags its register group in these masks.
// The hooked draws replace the prologue that cleared them.
void FlushDirtyConstantMasks(VideoState &s, u32 device_guest) {
  auto *dev = bd::mem::at<D3DDevice>(device_guest);
  if (!dev)
    return;
  if (const u64 vs = u64(dev->m_Mask[0])) {
    s.dirtyStates.vertexShaderConstants = true;
    s.vsConstantGroups |= vs;
    dev->m_Mask[0] = 0;
  }
  if (const u64 ps = u64(dev->m_Mask[1])) {
    s.dirtyStates.pixelShaderConstants = true;
    s.psConstantGroups |= ps;
    dev->m_Mask[1] = 0;
  }
}

void BindConstants(CommandList &list, u32 root,
                   const ConstantAllocation &constants) {
  if constexpr (g_vulkan)
    list.SetRootConstants(kRootConstantsIndex, &constants.gpuAddress,
                          sizeof(constants.gpuAddress), root * sizeof(u64));
  else
    list.SetRootDescriptor(root, constants.view,
                           static_cast<u32>(constants.ref.offset));
}
} // namespace

void Video::SetTexture(u32 index, GuestTexture *texture) {
  if (index >= 16)
    return;
  // On Xenos a null SetTexture leaves the fetch constant, so the slot keeps its
  // texture.
  if (texture == nullptr)
    return;
  auto &s = state();
  std::lock_guard lock(s.mutex);
  if (texture->texture) {
    BindTextureSRVLocked(s, texture);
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

Video::IndexPattern Video::QuadListPattern(u32 vertexCount) {
  const u32 quads = std::min(vertexCount / 4, kPatternMaxQuads);
  return {PatternIndexBuffer(), 0, quads * 6};
}

Video::IndexPattern Video::TriangleFanPattern(u32 vertexCount) {
  u32 triangles = vertexCount > 2 ? vertexCount - 2 : 0;
  if (triangles > kPatternMaxFanTriangles) {
    REXBD_WARN_FIRST(4, "TriangleFanPattern: fan of {} vertices cut to {}",
                     vertexCount, kPatternMaxFanTriangles + 2);
    triangles = kPatternMaxFanTriangles;
  }
  return {PatternIndexBuffer(), kFanPatternStart, triangles * 3};
}

bool Video::FlushRenderStateLocked(u32 device_guest) {
  auto &s = state();
  if (DeviceIsLost())
    return false;
  if (!s.command_list_open)
    return false;
  if (!s.draw_framebuffer_bound)
    return false;
  // A GPU zone here would add two timestamps per draw.
  REX_PROFILE_SCOPE("FlushRenderState");

  // The formats must match the targets BindDrawFramebufferLocked binds.
  {
    GuestTexture *rt = nullptr;
    GuestTexture *ds = nullptr;
    ResolveEffectiveTargets(s, rt, ds);
    const auto rt_format = rt ? rt->format : nri::Format::UNKNOWN;
    const auto ds_format = ds ? ds->format : nri::Format::UNKNOWN;
    SetDirtyValue(s.dirtyStates.pipelineState,
                  s.pipelineState.renderTargetFormat, rt_format);
    SetDirtyValue(s.dirtyStates.pipelineState,
                  s.pipelineState.depthStencilFormat, ds_format);
  }

  ReadDeviceRenderState(s, device_guest);

  if (!s.pipelineState.vertexShader || !s.pipelineState.vertexDeclaration) {
    u32 n;
    if (DiagShouldLog(DroppedDraw::NoShader, s.render_target, &n)) {
      REXBD_WARN("draw-diag #{} draw dropped: vs={} decl={} ps={} rt={}x{}", n,
                 static_cast<void *>(s.pipelineState.vertexShader),
                 static_cast<void *>(s.pipelineState.vertexDeclaration),
                 static_cast<void *>(s.pipelineState.pixelShader),
                 s.render_target ? s.render_target->width : 0,
                 s.render_target ? s.render_target->height : 0);
    }
    return false;
  }

  if (s.dirtyStates.pipelineState) {
    PipelineState lookup = s.pipelineState;
    lookup.Sanitize();
    // The engine often writes a state and restores it between two draws.
    if (!s.current_pso || std::memcmp(&lookup, &s.bound_pipeline_state,
                                      sizeof(PipelineState)) != 0) {
      bool built = false;
      const auto *pso = PipelineCache::Get().GetOrCreate(lookup, &built);
      if (!pso) {
        u32 n;
        if (DiagShouldLog(DroppedDraw::NoPipeline, s.render_target, &n)) {
          REXBD_WARN("draw-diag #{} draw dropped: PSO build failed (vs={} "
                     "ps={} rt={}x{} fmt={})",
                     n, static_cast<void *>(s.pipelineState.vertexShader),
                     static_cast<void *>(s.pipelineState.pixelShader),
                     s.render_target ? s.render_target->width : 0,
                     s.render_target ? s.render_target->height : 0,
                     u32(s.pipelineState.renderTargetFormat));
        }
        return false;
      }
      if (built)
        PipelinePrecache::Get().RecordMiss(lookup, CurrentRenderPassId());
      s.command_list->SetPipeline(*pso);
      s.command_list->SetStencilReference(lookup.stencilRef);
      s.current_pso = pso;
      s.bound_pipeline_state = lookup;
    }
  } else if (!s.current_pso) {
    return false;
  }

  if (device_guest) {
    FlushDirtyConstantMasks(s, device_guest);
    if (s.dirtyStates.vertexShaderConstants) {
      const auto vs_alloc = UploadVSConstants(device_guest, s.vsConstantGroups);
      s.vsConstantGroups = 0;
      if (vs_alloc.size)
        BindConstants(*s.command_list, kVertexConstantsRoot, vs_alloc);
    }

    if (s.dirtyStates.pixelShaderConstants) {
      const auto ps_alloc = UploadPSConstants(device_guest, s.psConstantGroups);
      s.psConstantGroups = 0;
      if (ps_alloc.size)
        BindConstants(*s.command_list, kPixelConstantsRoot, ps_alloc);
    }

    const auto sc_alloc = UploadSharedConstants(device_guest);
    if (sc_alloc.size)
      BindConstants(*s.command_list, kSharedConstantsRoot, sc_alloc);
  }

  if (s.occlusion_counting) {
    if (auto *counter = s.RecordingSlot().occlusion_counter_view.get())
      s.command_list->SetRootDescriptor(kOcclusionCounterRoot, counter, 0);
  }

  if (s.dirtyStates.vertexStreamFirst <= s.dirtyStates.vertexStreamLast) {
    const u32 first = s.dirtyStates.vertexStreamFirst;
    const u32 count = u32{s.dirtyStates.vertexStreamLast} - first + 1u;
    s.command_list->SetVertexBuffers(first, {s.vertex_views + first, count});
  }

  if (s.dirtyStates.indices && s.index_view.buffer) {
    s.command_list->SetIndexBuffer(s.index_view, s.index_type);
  }

  s.dirtyStates = DirtyStates(false);
  return true;
}

} // namespace bd::gpu
