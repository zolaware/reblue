/**
 * @file    engine/hud/design_canvas.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "engine/hud/design_canvas.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <optional>

#include <rex/ppc/hook.h>
#include <rex/ppc/midasm.h>
#include <rex/types.h>
#include <rex/utility.h>
#include <rex/xenos/state.h>

#include "core/logging.h"
#include "gpu/gpu.h"

namespace bd::engine {

namespace addr {
// bdBuildQuadVertices assembles every glyph into this one buffer, and unlike
// bdPrim it divides each position by the 2D basis on the way in, so text
// arrives in the unit square while sprites arrive in canvas pixels.
constexpr u32 kTextQuadBatch = 0x82DBECF0;
} // namespace addr

namespace {

using rex::xenos::PrimitiveType;

bool g_drain = false;

// Set while bdRenderDebugText or bdMindowsDraw runs. Their glyph and rect
// builders also divide by the 2D basis.
bool g_debugOverlayDraw = false;

class DebugOverlayDraw : public rex::NonCopyable {
public:
  DebugOverlayDraw() : drain_(g_drain), overlay_(g_debugOverlayDraw) {
    g_drain = true;
    g_debugOverlayDraw = true;
  }
  ~DebugOverlayDraw() {
    g_debugOverlayDraw = overlay_;
    g_drain = drain_;
  }

private:
  bool drain_;
  bool overlay_;
};

enum class UVEdges {
  All,
  CellSeam,
};

constexpr u32 kQuadVertices = 4;

// An overshoot an artist could hide had to fit inside title-safe overscan. Past
// that, the art fills its canvas and the UV is as authored.
constexpr f32 kOverscanFraction = 0.05f;

// The game's UV rects sit on exact texel boundaries, so a fraction of a texel
// of slack is float noise rather than an authored position.
constexpr f32 kTexelBoundaryTolerance = 0.01f;

// Authored extents this far apart still count as the same canvas edge.
constexpr f32 kCanvasEdgeTolerance = 8.0f;

// bdPrimPushVertex2D's layout, in host byte order.
struct ScreenSpriteVertex {
  f32 x;
  f32 y;
  f32 u;
  f32 v;
  u32 color;
};
REX_STATIC_ASSERT_SIZE(ScreenSpriteVertex, 0x14);

// The layout bdPrimBegin sizes for its two texture flag, as
// MiniMapTask__DrawLayerPrim writes it, in host byte order.
struct ScreenDualTexVertex {
  f32 x;
  f32 y;
  f32 u0;
  f32 v0;
  f32 u1;
  f32 v1;
  u32 color;
};
REX_STATIC_ASSERT_SIZE(ScreenDualTexVertex, 0x1C);

// The prim system has three vertex layouts. The two 2D ones lead with a canvas
// position, the 3D one with a world position.
bool Is2DPrimStride(u32 stride) {
  return stride == sizeof(ScreenSpriteVertex) ||
         stride == sizeof(ScreenDualTexVertex);
}

// bdPrimPushVertex2D writes x,y,u,v,color and always submits a strip, while
// bdDrawRectPrimitive shares the stride but puts the color where u sits and
// submits QUADLIST or LINESTRIP.
bool IsScreenSpriteQuad(u32 primitiveType, u32 vertexCount, u32 stride) {
  return static_cast<PrimitiveType>(primitiveType) ==
             PrimitiveType::kTriangleStrip &&
         vertexCount == kQuadVertices && stride == sizeof(ScreenSpriteVertex);
}

// uv runs linearly from uv_lo at pos_lo to uv_hi at pos_hi. Yields the uv_hi
// that puts art_uv on the frame edge, or nothing when the quad already keeps
// the padding off screen.
std::optional<f32> InsetSampledSpan(f32 pos_lo, f32 pos_hi, f32 uv_lo,
                                    f32 uv_hi, f32 frame_extent, f32 art_uv) {
  const f32 span = pos_hi - pos_lo;
  const f32 reach = frame_extent - pos_lo;
  if (span <= 0.0f || uv_hi <= uv_lo || uv_lo >= art_uv)
    return std::nullopt;
  if (pos_lo > 0.0f || pos_hi < frame_extent)
    return std::nullopt;
  const f32 at_edge = uv_lo + reach * (uv_hi - uv_lo) / span;
  if (at_edge <= art_uv || at_edge > art_uv * (1.0f + kOverscanFraction))
    return std::nullopt;
  return uv_lo + (art_uv - uv_lo) * span / reach;
}

// Zooming an event sprite about an off-canvas pivot retreats the authored art
// inside the frame and lets the power-of-two padding take the edge, which X360
// TV overscan hid. Pull the sampled UV back until the art edge meets the frame
// edge.
void InsetOverscanSprite(u8 *verts, const gpu::GuestTexture *texture) {
  if (!texture)
    return;
  const auto tex_w = static_cast<f32>(texture->width);
  const auto tex_h = static_cast<f32>(texture->height);
  if (tex_w <= gpu::kDesignCanvasWidth || tex_h <= gpu::kDesignCanvasHeight)
    return;

  // Strip order is top-left, bottom-left, top-right, bottom-right.
  auto *v = reinterpret_cast<ScreenSpriteVertex *>(verts);
  if (auto inset_u = InsetSampledSpan(v[0].x, v[2].x, v[0].u, v[2].u,
                                      gpu::kDesignCanvasWidth,
                                      gpu::kDesignCanvasWidth / tex_w)) {
    v[2].u = *inset_u;
    v[3].u = *inset_u;
  }
  if (auto inset_v = InsetSampledSpan(v[0].y, v[1].y, v[0].v, v[1].v,
                                      gpu::kDesignCanvasHeight,
                                      gpu::kDesignCanvasHeight / tex_h)) {
    v[1].v = *inset_v;
    v[3].v = *inset_v;
  }
}

// An atlas packs its cells flush against each other, so a UV edge on a texel
// boundary with texture on both sides is a cell seam. An edge at 0 or 1 has no
// neighbor to reach across, and CLAMP already returns the border texel there.
bool OnCellSeam(f32 uv, f32 extent) {
  if (uv <= 0.0f || uv >= 1.0f)
    return false;
  const f32 texel = uv * extent;
  return std::abs(texel - std::round(texel)) < kTexelBoundaryTolerance;
}

// At any scale but 1:1 a bilinear tap at a quad edge reaches past it, so an
// edge on a cell seam returns the neighbor cell (the next glyph's ink, the far
// half of a nine slice). The edge moves half a source texel inward, which keeps
// every tap inside its cell at any scale and puts the 1:1 case on texel
// centers. UVEdges::All moves both edges, for the glyph batch whose cells abut.
// CellSeam moves only edges that measure onto a boundary, which leaves a quad
// spanning a whole texture, the frame composite above all, on its own texel
// grid.
void InsetQuadUVs(u8 *verts, u32 vertexCount, u32 stride,
                  const gpu::GuestTexture *texture, UVEdges edges) {
  if (stride != sizeof(ScreenSpriteVertex))
    return;
  if (!texture || !texture->width || !texture->height)
    return;
  const f32 extent[2] = {static_cast<f32>(texture->width),
                         static_cast<f32>(texture->height)};

  for (u32 base = 0; base + kQuadVertices <= vertexCount;
       base += kQuadVertices) {
    auto uv = [verts, stride, base](u32 i) {
      return reinterpret_cast<f32 *>(verts + (base + i) * size_t{stride}) + 2;
    };
    for (u32 axis = 0; axis < 2; ++axis) {
      const f32 inset = 0.5f / extent[axis];
      f32 lo = uv(0)[axis], hi = lo;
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
        f32 &c = uv(i)[axis];
        if (move_lo && c == lo)
          c = lo + inset;
        else if (move_hi && c == hi)
          c = hi - inset;
      }
    }
  }
}

bool IsOnePrimitive(u32 primitiveType, u32 vertexCount) {
  switch (static_cast<PrimitiveType>(primitiveType)) {
  case PrimitiveType::kTriangleStrip:
  case PrimitiveType::kTriangleFan:
  case PrimitiveType::kLineStrip:
    return true;
  default:
    return vertexCount <= 4;
  }
}

// Scales one 2D draw about the canvas center. It has to be the geometry rather
// than a shrunk viewport: the rasterizer clips to the NDC box before the
// viewport transform, so a backdrop reaching for the surface edge would be cut
// off at exactly the rect it was trying to escape. 'normalized' marks a draw
// that arrived divided by the 2D basis.
void FitVertices(u8 *verts, u32 primitiveType, u32 vertexCount, u32 stride,
                 bool normalized) {
  if (!g_drain)
    return;
  const f32 kx = DesignCanvas::ScaleX();
  const f32 ky = DesignCanvas::ScaleY();
  if (kx == 1.0f && ky == 1.0f)
    return;

  const f32 canvas_x = normalized ? 1.0f : gpu::kDesignCanvasWidth;
  const f32 canvas_y = normalized ? 1.0f : gpu::kDesignCanvasHeight;
  const f32 tol_x = kCanvasEdgeTolerance * canvas_x / gpu::kDesignCanvasWidth;
  const f32 tol_y = kCanvasEdgeTolerance * canvas_y / gpu::kDesignCanvasHeight;

  auto pos = [verts, stride](u32 i) {
    return reinterpret_cast<f32 *>(verts + i * size_t{stride});
  };

  f32 min_x = 999999.0f, min_y = 999999.0f;
  f32 max_x = -999999.0f, max_y = -999999.0f;
  for (u32 i = 0; i < vertexCount; ++i) {
    const f32 *p = pos(i);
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
  const f32 scale_x = spans_x ? 1.0f : kx;
  const f32 scale_y = spans_y ? 1.0f : ky;
  if (scale_x == 1.0f && scale_y == 1.0f)
    return;

  const f32 mid_x = canvas_x * 0.5f;
  const f32 mid_y = canvas_y * 0.5f;
  for (u32 i = 0; i < vertexCount; ++i) {
    f32 *p = pos(i);
    p[0] = mid_x + (p[0] - mid_x) * scale_x;
    p[1] = mid_y + (p[1] - mid_y) * scale_y;
  }
}

} // namespace

bool DesignCanvas::FitActive() {
  return std::fabs(gpu::Output::ProjectionAspect() -
                   gpu::kDesignCanvasAspect) > gpu::kDesignCanvasAspectEpsilon;
}

f32 DesignCanvas::ScaleX() {
  const f64 ar = gpu::Output::ProjectionAspect();
  if (!FitActive() || ar <= gpu::kDesignCanvasAspect)
    return 1.0f;
  return static_cast<f32>(gpu::kDesignCanvasAspect / ar);
}

f32 DesignCanvas::ScaleY() {
  const f64 ar = gpu::Output::ProjectionAspect();
  if (!FitActive() || ar >= gpu::kDesignCanvasAspect)
    return 1.0f;
  return static_cast<f32>(ar / gpu::kDesignCanvasAspect);
}

f32 DesignCanvas::OverscanX() {
  const f64 ar = gpu::Output::ProjectionAspect();
  if (!FitActive() || ar <= gpu::kDesignCanvasAspect)
    return 0.0f;
  return static_cast<f32>(gpu::kDesignCanvasWidth * 0.5 *
                          (ar / gpu::kDesignCanvasAspect - 1.0));
}

f32 DesignCanvas::OverscanY() {
  const f64 ar = gpu::Output::ProjectionAspect();
  if (!FitActive() || ar >= gpu::kDesignCanvasAspect)
    return 0.0f;
  return static_cast<f32>(gpu::kDesignCanvasHeight * 0.5 *
                          (gpu::kDesignCanvasAspect / ar - 1.0));
}

void DesignCanvas::FilterUpVertices(std::span<u8> vertices, u32 stride,
                                    u32 primitiveType, u32 source,
                                    const gpu::GuestTexture *texture0) {
  if (!Is2DPrimStride(stride))
    return;
  const u32 count = static_cast<u32>(vertices.size() / stride);
  const bool sprite = IsScreenSpriteQuad(primitiveType, count, stride);
  const bool text = source == addr::kTextQuadBatch;
  if (sprite && source)
    InsetOverscanSprite(vertices.data(), texture0);
  FitVertices(vertices.data(), primitiveType, count, stride,
              text || g_debugOverlayDraw);
  if (text)
    InsetQuadUVs(vertices.data(), count, stride, texture0, UVEdges::All);
  else if (sprite)
    InsetQuadUVs(vertices.data(), count, stride, texture0, UVEdges::CellSeam);
}

void DesignCanvas::DetachTitle() {
  g_drain = false;
  g_debugOverlayDraw = false;
}

} // namespace bd::engine

// The 2D list is baked at the 1280x720 design canvas.
REX_DETOUR(bdRenderSubmitList, void, (u32 list)) {
  bd::engine::g_drain = true;
  original(list);
  bd::engine::g_drain = false;
}

// The debug text and the Mindows chrome draw from bdRenderFrame rather than
// through bdRenderSubmitList.
REX_DETOUR(bdRenderDebugText, void, (u32 state)) {
  bd::engine::DebugOverlayDraw mark;
  original(state);
}

// Recurses into child windows, so the mark restores rather than clears.
REX_DETOUR(bdMindowsDraw, void, (u32 window)) {
  bd::engine::DebugOverlayDraw mark;
  original(window);
}

// The engine drops a 2D prim with no trace when the Visual::Tag frame pool has
// under 0x25A00 bytes free, which is indistinguishable from a task never
// submitting one. f31 is the prim's z.
REX_MIDASM_HOOK(bdPrimBeginDropWarnHook, (f64 z)) {
  static u32 dropCount = 0;
  ++dropCount;
  if (dropCount <= 16 || (dropCount & 0x3FF) == 0)
    REXBD_WARN("bdPrimBegin: 2D prim dropped (z={}, {} total this session)",
               z, dropCount);
}
REX_MIDASM_AT(bdPrimBeginDropWarnHook, kbdPrimBeginDropWarnHook, before, f31);
