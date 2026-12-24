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
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <mutex>
#include <optional>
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

#include "core/cvar_table.h"
#include "core/logging.h"
#include "core/mem.h"
#include "gpu/constant_buffers.h"
#include "gpu/d3d.h"
#include "gpu/device.h"
#include "gpu/format.h"
#include "gpu/host_resource_heap.h"
#include "gpu/output.h"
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
    const u64 ps_hash = bd::gpu::ShaderHash(bd::gpu::state().pixel_shader);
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
  bd::gpu::Video::OpenCommandListLocked();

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
  if (!cmd_list)
    return;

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

// bdBuildQuadVertices assembles every glyph into this one buffer, and unlike
// bdPrim it divides each position by the 2D basis on the way in, so text
// arrives in the unit square while sprites arrive in canvas pixels.
namespace addr {
constexpr u32 kTextQuadBatch = 0x82DBECF0;
} // namespace addr

// Set while bdRenderDebugText or bdMindowsDraw runs. Their glyph and rect
// builders also divide by the 2D basis, so those draws arrive in the unit
// square too.
bool g_debugOverlayDraw = false;

class DebugOverlayDraw : public rex::NonCopyable {
public:
  DebugOverlayDraw()
      : drain_(bd::gpu::Video::DesignCanvasDrain()),
        overlay_(g_debugOverlayDraw) {
    bd::gpu::Video::SetDesignCanvasDrain(true);
    g_debugOverlayDraw = true;
  }
  ~DebugOverlayDraw() {
    g_debugOverlayDraw = overlay_;
    bd::gpu::Video::SetDesignCanvasDrain(drain_);
  }

private:
  bool drain_;
  bool overlay_;
};

// Which edges of a quad's UV rect the inset is allowed to move.
enum class UVEdges {
  All,      // every edge, for a batch whose cells are known to abut
  CellSeam, // only edges sitting on an interior texel boundary
};

void FitDesignCanvasVertices(u8 *verts, u32 primitiveType, u32 vertexCount,
                             u32 vertexStride, bool normalized);
void InsetQuadUVs(u8 *verts, u32 vertexCount, u32 vertexStride, UVEdges edges);
bool IsScreenSpriteQuad(u32 primitiveType, u32 vertexCount, u32 vertexStride);

bool UploadAndBindUpVertices(u32 primitiveType, u32 pVertexData,
                             u32 vertexCount, u32 vertexStride) {
  if (!pVertexData || !vertexCount || !vertexStride)
    return false;
  const u32 totalSize = vertexCount * vertexStride;
  // The fit and the inset read the vertices back, so they run on a host copy
  // rather than on the write-combined upload.
  thread_local std::vector<u8> t_verts;
  t_verts.resize(totalSize);
  bd::gpu::ByteSwap32ToHost(t_verts.data(), pVertexData, totalSize);
  const bool text_batch = pVertexData == addr::kTextQuadBatch;
  FitDesignCanvasVertices(t_verts.data(), primitiveType, vertexCount,
                          vertexStride, text_batch || g_debugOverlayDraw);
  if (text_batch)
    InsetQuadUVs(t_verts.data(), vertexCount, vertexStride, UVEdges::All);
  else if (IsScreenSpriteQuad(primitiveType, vertexCount, vertexStride))
    InsetQuadUVs(t_verts.data(), vertexCount, vertexStride, UVEdges::CellSeam);
  auto alloc = bd::gpu::UploadHostBytes(t_verts.data(), totalSize,
                                        /*alignment=*/4);
  if (!alloc.memory)
    return false;
  bd::gpu::Video::SetVertexStream(0, alloc.ref, vertexStride);
  return true;
}

// Zooming an event sprite about an off-canvas pivot retreats the authored art
// inside the frame and lets the power-of-two padding take the edge, which X360
// TV overscan hid. Pull the sampled UV back until the art edge meets the
// frame edge. Sibling of bdMotionBlurQuadInsetHook in gpu/hooks/tweaks.cpp.
constexpr u32 kQuadVertices = 4;

// An overshoot an artist could hide had to fit inside title-safe overscan. Past
// that, the art fills its canvas and the UV means what it says.
constexpr float kOverscanFraction = 0.05f;

// bdPrimPushVertex2D's layout. bdDrawRectPrimitive shares the stride but puts
// the color where u sits here, and submits nothing but QUADLIST or LINESTRIP,
// so the primitive type is what tells the two apart.
struct ScreenSpriteVertex {
  be_f32 x;
  be_f32 y;
  be_f32 u;
  be_f32 v;
  be_u32 color;
};
REX_STATIC_ASSERT_SIZE(ScreenSpriteVertex, 0x14);

// The layout bdPrimBegin sizes for its two texture flag, as
// MiniMapTask__DrawLayerPrim writes it.
struct ScreenDualTexVertex {
  be_f32 x;
  be_f32 y;
  be_f32 u0;
  be_f32 v0;
  be_f32 u1;
  be_f32 v1;
  be_u32 color;
};
REX_STATIC_ASSERT_SIZE(ScreenDualTexVertex, 0x1C);

// Stride tells the prim system's three vertex layouts apart. The two 2D ones
// lead with a canvas position, the 3D one with a world position.
bool Is2DPrimStride(u32 stride) {
  return stride == sizeof(ScreenSpriteVertex) ||
         stride == sizeof(ScreenDualTexVertex);
}

// bdPrimPushVertex2D writes x,y,u,v,color and always submits a strip, while
// bdDrawRectPrimitive shares the stride but puts the color where u sits and
// submits QUADLIST or LINESTRIP. Matching all three tells the two apart.
bool IsScreenSpriteQuad(u32 primitiveType, u32 vertexCount, u32 vertexStride) {
  return static_cast<xe::PrimitiveType>(primitiveType) ==
             xe::PrimitiveType::kTriangleStrip &&
         vertexCount == kQuadVertices &&
         vertexStride == sizeof(ScreenSpriteVertex);
}

// uv runs linearly from uv_lo at pos_lo to uv_hi at pos_hi. Yields the uv_hi
// that puts art_uv on the frame edge, or nothing when the quad already keeps
// the padding off screen.
std::optional<float> InsetSampledSpan(float pos_lo, float pos_hi, float uv_lo,
                                      float uv_hi, float frame_extent,
                                      float art_uv) {
  const float span = pos_hi - pos_lo;
  const float reach = frame_extent - pos_lo;
  if (span <= 0.0f || uv_hi <= uv_lo || uv_lo >= art_uv)
    return std::nullopt;
  // Only a quad covering the whole frame can put padding on screen.
  if (pos_lo > 0.0f || pos_hi < frame_extent)
    return std::nullopt;
  const float at_edge = uv_lo + reach * (uv_hi - uv_lo) / span;
  if (at_edge <= art_uv || at_edge > art_uv * (1.0f + kOverscanFraction))
    return std::nullopt;
  return uv_lo + (art_uv - uv_lo) * span / reach;
}

void InsetOverscanSprite(u32 pVertexData, u32 primitiveType,
                         u32 vertexCount, u32 vertexStride) {
  if (!IsScreenSpriteQuad(primitiveType, vertexCount, vertexStride))
    return;

  const auto *tex = bd::gpu::state().textures[0];
  if (!tex)
    return;
  const auto tex_w = static_cast<float>(tex->width);
  const auto tex_h = static_cast<float>(tex->height);
  if (tex_w <= bd::gpu::kDesignCanvasWidth ||
      tex_h <= bd::gpu::kDesignCanvasHeight)
    return;

  auto *v = bd::mem::at<ScreenSpriteVertex>(pVertexData);
  if (!v)
    return;

  // Strip order is top-left, bottom-left, top-right, bottom-right, so u is
  // shared down each column and v across each row.
  if (auto inset_u = InsetSampledSpan(v[0].x, v[2].x, v[0].u, v[2].u,
                                      bd::gpu::kDesignCanvasWidth,
                                      bd::gpu::kDesignCanvasWidth / tex_w)) {
    v[2].u = *inset_u;
    v[3].u = *inset_u;
  }
  if (auto inset_v = InsetSampledSpan(v[0].y, v[1].y, v[0].v, v[1].v,
                                      bd::gpu::kDesignCanvasHeight,
                                      bd::gpu::kDesignCanvasHeight / tex_h)) {
    v[1].v = *inset_v;
    v[3].v = *inset_v;
  }
}

// Guest UV rects sit on exact texel boundaries, so a fraction of a texel of
// slack is float noise rather than an authored position.
constexpr float kTexelBoundaryTolerance = 0.01f;

// An atlas packs its cells flush against each other, so a UV edge on a texel
// boundary with texture on both sides is a cell seam. An edge at 0 or 1 has no
// neighbor to reach across, and CLAMP already returns the border texel there.
bool OnCellSeam(float uv, float extent) {
  if (uv <= 0.0f || uv >= 1.0f)
    return false;
  const float texel = uv * extent;
  return std::abs(texel - std::round(texel)) < kTexelBoundaryTolerance;
}

// At any scale but 1:1 a bilinear tap at a quad edge reaches past it, so an
// edge on a cell seam returns the neighbor cell (the next glyph's ink, the far
// half of a nine slice). The edge moves half a source texel inward, which keeps
// every tap inside its cell at any scale and puts the 1:1 case on texel
// centers. UVEdges::All moves both edges, for the glyph batch whose cells abut.
// CellSeam moves only edges that measure onto a boundary, which leaves a quad
// spanning a whole texture, the frame composite above all, on its own texel
// grid. Applied to the uploaded copy after the byte swap.
void InsetQuadUVs(u8 *verts, u32 vertexCount, u32 vertexStride, UVEdges edges) {
  if (vertexStride != sizeof(ScreenSpriteVertex))
    return;
  const auto *tex = bd::gpu::state().textures[0];
  if (!tex || !tex->width || !tex->height)
    return;
  const float extent[2] = {static_cast<float>(tex->width),
                           static_cast<float>(tex->height)};

  for (u32 base = 0; base + kQuadVertices <= vertexCount;
       base += kQuadVertices) {
    auto uv = [verts, vertexStride, base](u32 i) {
      return reinterpret_cast<float *>(verts +
                                       (base + i) * size_t{vertexStride}) +
             2;
    };
    for (u32 axis = 0; axis < 2; ++axis) {
      const float inset = 0.5f / extent[axis];
      float lo = uv(0)[axis], hi = lo;
      for (u32 i = 1; i < kQuadVertices; ++i) {
        lo = std::min(lo, uv(i)[axis]);
        hi = std::max(hi, uv(i)[axis]);
      }
      if (hi - lo <= 2.0f * inset)
        continue;
      const bool move_lo =
          edges == UVEdges::All || OnCellSeam(lo, extent[axis]);
      const bool move_hi =
          edges == UVEdges::All || OnCellSeam(hi, extent[axis]);
      // bdBuildQuadVertices copies the rect's two u and two v values verbatim
      // into the corners, so comparing against the extremes recovers which
      // corner each vertex is regardless of winding or mirroring.
      for (u32 i = 0; i < kQuadVertices; ++i) {
        float &c = uv(i)[axis];
        if (move_lo && c == lo)
          c = lo + inset;
        else if (move_hi && c == hi)
          c = hi - inset;
      }
    }
  }
}

// Authored extents this far apart still count as the same canvas edge.
constexpr float kCanvasEdgeTolerance = 8.0f;

bool IsOnePrimitive(u32 primitiveType, u32 vertexCount) {
  switch (static_cast<xe::PrimitiveType>(primitiveType)) {
  case xe::PrimitiveType::kTriangleStrip:
  case xe::PrimitiveType::kTriangleFan:
  case xe::PrimitiveType::kLineStrip:
    return true;
  default:
    return vertexCount <= 4;
  }
}

// Scales one 2D draw about the canvas center. It has to be the geometry rather
// than a shrunk viewport: the rasterizer clips to the NDC box before the
// viewport transform, so a backdrop reaching for the surface edge would be cut
// off at exactly the rect it was trying to escape.
//
// Applied to the uploaded copy, so guest memory is untouched. 'normalized' says
// the draw arrived already divided by the 2D basis, as the text batch is.
void FitDesignCanvasVertices(u8 *verts, u32 primitiveType, u32 vertexCount,
                             u32 vertexStride, bool normalized) {
  if (!verts || !bd::gpu::Video::DesignCanvasDrain() ||
      !Is2DPrimStride(vertexStride) || !vertexCount)
    return;
  const float kx = bd::gpu::Output::DesignScaleX();
  const float ky = bd::gpu::Output::DesignScaleY();
  if (kx == 1.0f && ky == 1.0f)
    return;

  const float canvas_x = normalized ? 1.0f : bd::gpu::kDesignCanvasWidth;
  const float canvas_y = normalized ? 1.0f : bd::gpu::kDesignCanvasHeight;
  const float tol_x = kCanvasEdgeTolerance * canvas_x / bd::gpu::kDesignCanvasWidth;
  const float tol_y =
      kCanvasEdgeTolerance * canvas_y / bd::gpu::kDesignCanvasHeight;

  // Uploaded already byte-swapped, so position is two host floats at the front
  // of each vertex.
  auto pos = [verts, vertexStride](u32 i) {
    return reinterpret_cast<float *>(verts + i * vertexStride);
  };

  float min_x = 999999.0f, min_y = 999999.0f;
  float max_x = -999999.0f, max_y = -999999.0f;
  for (u32 i = 0; i < vertexCount; ++i) {
    const float *p = pos(i);
    min_x = std::min(min_x, p[0]);
    min_y = std::min(min_y, p[1]);
    max_x = std::max(max_x, p[0]);
    max_y = std::max(max_y, p[1]);
  }

  // Covering the canvas, not matching it: a menu's ground is often authored
  // well past the edges, and scaling one of those inward opens a gap at the
  // very edge it was oversized to reach.
  const bool one = IsOnePrimitive(primitiveType, vertexCount);
  const bool covers_x = one && min_x <= tol_x && max_x >= canvas_x - tol_x;
  const bool covers_y = one && min_y <= tol_y && max_y >= canvas_y - tol_y;
  const bool flush_x = one && (min_x <= tol_x || max_x >= canvas_x - tol_x);
  const bool flush_y = one && (min_y <= tol_y || max_y >= canvas_y - tol_y);
  const bool spans_x = covers_x || (covers_y && flush_x);
  const bool spans_y = covers_y || (covers_x && flush_y);
  const float scale_x = spans_x ? 1.0f : kx;
  const float scale_y = spans_y ? 1.0f : ky;
  if (scale_x == 1.0f && scale_y == 1.0f)
    return;

  const float mid_x = canvas_x * 0.5f;
  const float mid_y = canvas_y * 0.5f;
  for (u32 i = 0; i < vertexCount; ++i) {
    float *p = pos(i);
    p[0] = mid_x + (p[0] - mid_x) * scale_x;
    p[1] = mid_y + (p[1] - mid_y) * scale_y;
  }
}

u32 D3DDevice_DrawVerticesUP_hook(u32 device_guest, u32 primitiveType,
                                  u32 vertexCount, u32 pVertexData,
                                  u32 vertexStride) {
  InsetOverscanSprite(pVertexData, primitiveType, vertexCount,
                      vertexStride);
  if (!UploadAndBindUpVertices(primitiveType, pVertexData, vertexCount,
                               vertexStride))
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
                               p.stride))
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

void bd::gpu::ResetBeginVertices() {
  g_begin_vertices_scratch = {};
  g_begin_vertices_pending = {};
}

// The debug text and the Mindows chrome draw from bdRenderFrame rather than
// through bdRenderSubmitList, so they get the same aspect fit marked here.
REX_DETOUR(bdRenderDebugText, void, (u32 state)) {
  DebugOverlayDraw mark;
  original(state);
}

// Recurses into child windows, so the mark restores rather than clears.
REX_DETOUR(bdMindowsDraw, void, (u32 window)) {
  DebugOverlayDraw mark;
  original(window);
}

REX_HOOK(D3DDevice_DrawVertices, D3DDevice_DrawVertices_hook);
REX_HOOK(D3DDevice_DrawVerticesUP, D3DDevice_DrawVerticesUP_hook);
REX_HOOK(D3DDevice_DrawIndexedVertices, D3DDevice_DrawIndexedVertices_hook);
REX_HOOK(D3DDevice_BeginVertices, D3DDevice_BeginVertices_hook);
REX_HOOK(D3DDevice_EndVertices, D3DDevice_EndVertices_hook);
REX_HOOK(D3DDevice_Resolve, D3DDevice_Resolve_hook);
REX_HOOK(D3DDevice_BeginTiling, D3DDevice_BeginTiling_hook);
REX_HOOK(D3DDevice_EndTiling, D3DDevice_EndTiling_hook);
