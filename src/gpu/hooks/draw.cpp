/**
 * @file    gpu/hooks/draw.cpp
 * @brief   Guest draw calls, and the EDRAM resolve / tiling calls that bracket
 *          them.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <mutex>
#include <string_view>
#include <vector>

#include <rex/kernel/title_runtime.h>
#include <rex/logging/log_category.h>
#include <rex/memory.h>
#include <rex/platform/perf.h>
#include <rex/ppc/hook.h>
#include <rex/types.h>
#include <rex/ui/style.h>
#include <rex/utility.h>
#include <rex/xenos/state.h>

#include "core/logging.h"
#include "core/mem.h"
#include "gpu/constant_buffers.h"
#include "gpu/d3d.h"
#include "gpu/device.h"
#include "gpu/format.h"
#include "gpu/frame.h"
#include "gpu/host_resource_heap.h"
#include "gpu/reflection_visibility.h"
#include "gpu/shaders/shader_cache.h"

namespace {

namespace xe = rex::xenos;

struct DrawArgs {
  bool indexed = false;
  u32 vertexOrIndexCount = 0;
  i32 baseVertexIndex = 0;
  u32 startIndex = 0;
  u32 startVertex = 0;
};

nri::Topology MapPrimitiveType(u32 prim) {
  switch (static_cast<xe::PrimitiveType>(prim)) {
  case xe::PrimitiveType::kPointList:
    return nri::Topology::POINT_LIST;
  case xe::PrimitiveType::kLineList:
    return nri::Topology::LINE_LIST;
  case xe::PrimitiveType::kLineStrip:
    return nri::Topology::LINE_STRIP;
  case xe::PrimitiveType::kTriangleStrip:
    return nri::Topology::TRIANGLE_STRIP;
  case xe::PrimitiveType::kTriangleList:
  case xe::PrimitiveType::kTriangleFan:
  case xe::PrimitiveType::kQuadList:
    return nri::Topology::TRIANGLE_LIST;
  default: {
    // Unmapped X360 primitive type (e.g. kRectangleList). Drawing as a
    // triangle list is almost certainly wrong, so warn rather than fail
    // silently.
    REXBD_WARN_FIRST(4, "MapPrimitiveType: unmapped X360 primitive type {} drawn as "
                        "TRIANGLE_LIST - rect/unknown topology not implemented",
                     prim);
    return nri::Topology::TRIANGLE_LIST;
  }
  }
}

void DispatchDraw(u32 device_guest, u32 primitive_type, const char *name,
                  const DrawArgs &args = {}) {
#if defined(REXGLUE_ENABLE_PROFILING)
  // Per-draw pass/shader attribution, only formatted while a profiler is
  // connected (TRACY_ON_DEMAND).
  char zone_name[64] = "Draw";
  if (REX_PROFILE_IS_CONNECTED()) {
    const u64 ps_hash =
        bd::gpu::ShaderHash(bd::gpu::state().pipelineState.pixelShader);
    std::snprintf(zone_name, sizeof(zone_name), "Draw pass=%u ps=%016llX",
                  bd::gpu::CurrentRenderPassId(),
                  static_cast<unsigned long long>(ps_hash));
  }
  // CPU zone only: per-draw GPU timestamps serialize the GPU and poison every
  // GPU number in the capture. Coarse GPU cost comes from the per-frame zones.
  REX_PROFILE_SCOPE_DYNAMIC(std::string_view(zone_name));
#endif
  // One lock across the whole recording sequence: loader threads record texture
  // uploads and Present records under the same mutex, and the per-frame command
  // list they all write is single-producer.
  auto &s = bd::gpu::state();
  std::unique_lock<std::mutex> lock(s.mutex);
  bd::gpu::BeginCommandList(s);

  // PSO key includes topology, so set it before any flush.
  bd::gpu::Video::SetDirtyValue<nri::Topology>(
      s.dirtyStates.pipelineState, s.pipelineState.primitiveTopology,
      MapPrimitiveType(primitive_type));

  rex::ScopeGuard prefiltered;
  if (bd::gpu::Video::PrefilterBlurSourceLocked(device_guest))
    prefiltered = rex::ScopeGuard([&s] { s.prefiltered_slot0 = nullptr; });

  if (!bd::gpu::Video::BindDrawFramebufferLocked()) {
    return;
  }
  if (!bd::gpu::Video::FlushRenderStateLocked(device_guest)) {
    return; // FlushRenderState logs its own reason
  }

  auto *cmd_list = s.command_list;
  rex::ScopeGuard counted;
  auto &reflection = bd::gpu::ReflectionVisibility::Get();
  if (reflection.BeginDraw(s))
    counted = rex::ScopeGuard(
        [&reflection, cmd_list] { reflection.EndDraw(*cmd_list); });

  const auto prim = static_cast<xe::PrimitiveType>(primitive_type);
  if (prim == xe::PrimitiveType::kQuadList ||
      prim == xe::PrimitiveType::kTriangleFan) {
    const auto pattern =
        prim == xe::PrimitiveType::kQuadList
            ? bd::gpu::Video::QuadListPattern(args.vertexOrIndexCount)
            : bd::gpu::Video::TriangleFanPattern(args.vertexOrIndexCount);
    if (pattern.indexCount && pattern.indices) {
      const i32 base = args.indexed ? args.baseVertexIndex
                                    : static_cast<i32>(args.startVertex);
      cmd_list->SetIndexBuffer({pattern.indices, 0}, nri::IndexType::UINT32);
      cmd_list->DrawIndexed({.indexNum = pattern.indexCount,
                             .instanceNum = 1,
                             .baseIndex = pattern.startIndex,
                             .baseVertex = base});
      // The pattern replaced the tracked guest IB on the command list, and
      // without re-dirtying the next indexed draw reads pattern indices.
      s.dirtyStates.indices = true;
    }
  } else if (args.indexed) {
    // No IB bound on an indexed draw: FlushRenderState skipped the bind
    // and D3D12 fires EXECUTION WARNING #211, every index reads as 0,
    // geometry collapses, scene goes black.
    if (!s.index_view.buffer) {
      REXBD_WARN_FIRST(16, "draw indexed draw with no IB bound: {} count={} "
                           "startI={} baseV={}",
                       name, args.vertexOrIndexCount, args.startIndex,
                       args.baseVertexIndex);
    }
    cmd_list->DrawIndexed({.indexNum = args.vertexOrIndexCount,
                           .instanceNum = 1,
                           .baseIndex = s.index_base + args.startIndex,
                           .baseVertex = args.baseVertexIndex});
  } else {
    cmd_list->Draw({.vertexNum = args.vertexOrIndexCount,
                    .instanceNum = 1,
                    .baseVertex = args.startVertex});
  }
}

bd::gpu::Video::UpVerticesFilter g_up_vertices_filter = nullptr;

bool UploadAndBindUpVertices(u32 primitiveType, u32 pVertexData,
                             u32 vertexCount, u32 vertexStride, u32 source) {
  if (!pVertexData || !vertexCount || !vertexStride)
    return false;
  const u32 totalSize = vertexCount * vertexStride;
  // The filter reads the vertices back, so it runs on a host copy rather than
  // on the write-combined upload.
  thread_local std::vector<u8> t_verts;
  t_verts.resize(totalSize);
  bd::gpu::ByteSwap32ToHost(t_verts.data(), pVertexData, totalSize);
  if (g_up_vertices_filter)
    g_up_vertices_filter(t_verts, vertexStride, primitiveType, source,
                         bd::gpu::state().textures[0]);
  auto alloc = bd::gpu::UploadHostBytes(t_verts.data(), totalSize,
                                        /*alignment=*/4);
  if (!alloc.memory)
    return false;
  bd::gpu::Video::SetVertexStream(0, alloc.ref, vertexStride);
  return true;
}

u32 D3DDevice_DrawVerticesUP_hook(u32 device_guest, u32 primitiveType,
                                  u32 vertexCount, u32 pVertexData,
                                  u32 vertexStride) {
  if (!UploadAndBindUpVertices(primitiveType, pVertexData, vertexCount,
                               vertexStride, pVertexData))
    return 0;
  DrawArgs args{};
  args.vertexOrIndexCount = vertexCount;
  args.startVertex = 0;
  DispatchDraw(device_guest, primitiveType, "DrawVerticesUP", args);
  return 0;
}

// The streaming draw-up pair. Their recompiled bodies drive the PM4 ring buffer
// reblue stubs out, so an unhooked BeginVertices spins forever in
// D3DDevice_RingBufferFlush. EndVertices copies synchronously, so the grow-only
// scratch is free again for the next BeginVertices.
struct {
  u32 va = 0;       // guest VA of the scratch buffer, 0 until first use
  u32 capacity = 0; // bytes currently allocated
} g_begin_vertices_scratch;

struct {
  u32 device = 0;
  u32 primitive_type = 0;
  u32 vertex_count = 0;
  u32 stride = 0;
  u32 data_va = 0; // 0 when nothing is pending to draw
} g_begin_vertices_pending;

u32 D3DDevice_BeginVertices_hook(u32 device_guest, u32 primitiveType,
                                 u32 vertexCount, u32 vertexStride) {
  g_begin_vertices_pending = {};
  const u64 size =
      static_cast<u64>(vertexCount) * static_cast<u64>(vertexStride);
  // Nothing to draw: return null so the caller skips its memcpy + EndVertices
  // (Visual__DrawVerticesUP gates both on a non-null BeginVertices result).
  if (size == 0 || size > 0xFFFFFFFFull)
    return 0;

  if (g_begin_vertices_scratch.capacity < size) {
    // Safe to free the old block here: EndVertices copies the bytes out
    // synchronously, so nothing references the previous scratch by now.
    const u32 new_capacity = static_cast<u32>(size);
    const u32 va = bd::mem::SystemAlloc(new_capacity, 0x20);
    if (!va)
      return 0;
    if (g_begin_vertices_scratch.va)
      bd::mem::SystemFree(g_begin_vertices_scratch.va);
    g_begin_vertices_scratch.va = va;
    g_begin_vertices_scratch.capacity = new_capacity;
  }

  g_begin_vertices_pending.device = device_guest;
  g_begin_vertices_pending.primitive_type = primitiveType;
  g_begin_vertices_pending.vertex_count = vertexCount;
  g_begin_vertices_pending.stride = vertexStride;
  g_begin_vertices_pending.data_va = g_begin_vertices_scratch.va;
  return g_begin_vertices_scratch.va;
}

u32 D3DDevice_EndVertices_hook(u32 /*device_guest*/) {
  const auto p = g_begin_vertices_pending;
  g_begin_vertices_pending = {}; // consume: a stray EndVertices must not redraw
  if (!p.data_va || !p.vertex_count)
    return 0;

  if (!UploadAndBindUpVertices(p.primitive_type, p.data_va, p.vertex_count,
                               p.stride, 0))
    return 0;
  DrawArgs args{};
  args.vertexOrIndexCount = p.vertex_count;
  args.startVertex = 0;
  DispatchDraw(p.device, p.primitive_type, "BeginVertices", args);
  return 0;
}

// All five params must be marshaled: a 4-arg signature drops the real
// IndexCount in r7 and submits zero count draws.
u32 D3DDevice_DrawIndexedVertices_hook(u32 device_guest, u32 primitiveType,
                                       u32 baseVertexIndex, u32 startIndex,
                                       u32 indexCount) {
  DrawArgs args{};
  args.indexed = true;
  args.vertexOrIndexCount = indexCount;
  args.baseVertexIndex = static_cast<i32>(baseVertexIndex);
  args.startIndex = startIndex;
  DispatchDraw(device_guest, primitiveType, "DrawIndexedVertices", args);
  return 0;
}

void ResolveIntoTexture(const char *hook, u32 flags, u32 dest_va, u32 level,
                        u32 face) {
  auto *dst =
      bd::gpu::HostResourceHeap::FromGuest<bd::gpu::GuestTexture>(dest_va);
  if (!dst) {
    REXBD_WARN_FIRST(8, "{}: destination guest VA 0x{:08X} not a host texture",
                     hook, dest_va);
    return;
  }
  if (level == 0)
    bd::gpu::Video::PromoteForGPUWrite(dst);
  bd::gpu::Video::TrackResolveSource(flags, dst, level, face);
  bd::gpu::Video::ResolveRtToTexture(dst);
}

u32 D3DDevice_Resolve_hook(u32 /*device_guest*/, u32 Flags, u32 /*pSourceRect*/,
                           u32 pDestTexture, u32 /*pDestPoint*/, u32 DestLevel,
                           u32 DestSliceOrFace, u32 /*pClearColor*/,
                           u32 /*ClearZHi*/, u32 /*ClearZLo*/,
                           u32 /*ClearStencil*/, u32 /*pParameters*/) {
  ResolveIntoTexture("D3DDevice_Resolve", Flags, pDestTexture, DestLevel,
                     DestSliceOrFace);
  return 0;
}

u32 D3DDevice_BeginTiling_hook(u32 /*device_guest*/, u32 /*Flags*/,
                               u32 /*Count*/, u32 /*pTileRects*/,
                               MappedF32 pClearColor, f64 ClearZ,
                               u32 ClearStencil) {
  u32 color_argb = 0;
  if (const be_f32 *color_vec = pClearColor) {
    color_argb = rex::ui::Color::FromRGBA(color_vec[0], color_vec[1],
                                          color_vec[2], color_vec[3])
                     .ToARGB8();
  }
  bd::gpu::Video::Clear(bd::gpu::kClearAll, color_argb, float(ClearZ),
                        ClearStencil);
  return 0;
}

u32 D3DDevice_EndTiling_hook(u32 /*device_guest*/, u32 ResolveFlags,
                             u32 /*pResolveRects*/, u32 pDestTexture,
                             u32 /*pClearColor*/, u32 /*ClearZ*/,
                             u32 /*ClearStencil*/, u32 /*pParameters*/) {
  if (!pDestTexture) {
    return 0;
  }
  ResolveIntoTexture("D3DDevice_EndTiling", ResolveFlags, pDestTexture, 0, 0);
  return 0;
}

u32 D3DDevice_DrawVertices_hook(u32 device_guest, u32 primitiveType,
                                u32 startVertex, u32 vertexCount) {
  DrawArgs args{};
  args.vertexOrIndexCount = vertexCount;
  args.startVertex = startVertex;
  DispatchDraw(device_guest, primitiveType, "DrawVertices", args);
  return 0;
}

} // namespace

bool bd::gpu::Video::VertexShaderConstants(u32 device_guest, u32 reg,
                                           f32 (*values)[4], u32 count) {
  const auto *device = bd::mem::at<const D3DDevice>(device_guest);
  if (!device || reg + count > std::size(device->vsFloatConstants))
    return false;
  for (u32 i = 0; i < count; ++i)
    std::copy(std::begin(device->vsFloatConstants[reg + i]),
              std::end(device->vsFloatConstants[reg + i]), values[i]);
  return true;
}

void bd::gpu::Video::SetPixelShaderConstant(u32 device_guest, u32 reg,
                                            const f32 (&value)[4]) {
  auto *device = bd::mem::at<D3DDevice>(device_guest);
  if (!device || reg >= std::size(device->psFloatConstants))
    return;
  std::copy(std::begin(value), std::end(value), device->psFloatConstants[reg]);
  device->m_Mask[1] = u64(device->m_Mask[1]) | (1ull << (63 - reg / 4));
}

void bd::gpu::Video::DrawTriangleStrip(u32 device_guest, const void *vertices,
                                       u32 count, u32 stride) {
  if (!count)
    return;
  const auto upload = UploadHostBytes(vertices, count * stride, sizeof(u32));
  if (!upload.memory)
    return;
  SetVertexStream(0, upload.ref, stride);
  DrawArgs args{};
  args.vertexOrIndexCount = count;
  DispatchDraw(device_guest,
               static_cast<u32>(rex::xenos::PrimitiveType::kTriangleStrip),
               "DrawTriangleStrip", args);
}

void bd::gpu::Video::SetUpVerticesFilter(UpVerticesFilter filter) {
  g_up_vertices_filter = filter;
}

void bd::gpu::ResetBeginVertices() {
  g_begin_vertices_scratch = {};
  g_begin_vertices_pending = {};
}

REX_HOOK(D3DDevice_DrawVertices, D3DDevice_DrawVertices_hook);
REX_HOOK(D3DDevice_DrawVerticesUP, D3DDevice_DrawVerticesUP_hook);
REX_HOOK(D3DDevice_DrawIndexedVertices, D3DDevice_DrawIndexedVertices_hook);
REX_HOOK(D3DDevice_BeginVertices, D3DDevice_BeginVertices_hook);
REX_HOOK(D3DDevice_EndVertices, D3DDevice_EndVertices_hook);
REX_HOOK(D3DDevice_Resolve, D3DDevice_Resolve_hook);
REX_HOOK(D3DDevice_BeginTiling, D3DDevice_BeginTiling_hook);
REX_HOOK(D3DDevice_EndTiling, D3DDevice_EndTiling_hook);
