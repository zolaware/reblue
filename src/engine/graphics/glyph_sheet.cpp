/**
 * @file    engine/graphics/glyph_sheet.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "engine/graphics/glyph_sheet.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <utility>

#include <rex/xenos/format.h>
#include <rex/xenos/texture.h>

namespace bd::engine {

namespace {

constexpr int kSheetCols = int(GlyphSheet::kCols);
constexpr int kSheetRows = int(GlyphSheet::kRows);

// The sheet ships as tiled DXT5: a 64px cell is 16x16 blocks of 16 bytes, so a
// cell moves between grid slots as raw block copies.
constexpr u32 kSheetBlockPitch = 128;
constexpr u32 kCellBlocks = 16;
constexpr u32 kSheetBlockBytes = 16;
constexpr u32 kSheetBlockLog2 = 4;

constexpr u32 kBlockEdge = 4;

constexpr f32 kCapGap = 0.08f;
constexpr size_t kRowsAlwaysDrawn = 2;
constexpr f32 kMinRowFill = 0.5f;

u32 Expand565(u16 c, int shift, int bits) {
  const u32 v = (c >> shift) & ((1u << bits) - 1u);
  return v * 255u / ((1u << bits) - 1u);
}

u16 Pack565(const u8 *px) {
  return u16(((px[0] * 31 + 127) / 255) << 11 |
             ((px[1] * 63 + 127) / 255) << 5 | ((px[2] * 31 + 127) / 255));
}

u32 Luma(const u8 *px) { return u32(px[0]) * 2 + u32(px[1]) * 4 + px[2]; }

} // namespace

UVRect GlyphSheet::CellRect(int cell) {
  const f32 u0 = f32(cell % kSheetCols) / f32(kSheetCols);
  const f32 v0 = f32(cell / kSheetCols) / f32(kSheetRows);
  return {u0, v0, u0 + 1.0f / f32(kSheetCols), v0 + 1.0f / f32(kSheetRows)};
}

void GlyphSheet::CopyCell(const u8 *src, int dstCell, int srcCell) {
  namespace tu = rex::xenos;
  const i32 sx = i32(srcCell % kSheetCols) * i32(kCellBlocks);
  const i32 sy = i32(srcCell / kSheetCols) * i32(kCellBlocks);
  const i32 dx = i32(dstCell % kSheetCols) * i32(kCellBlocks);
  const i32 dy = i32(dstCell / kSheetCols) * i32(kCellBlocks);
  for (i32 by = 0; by < i32(kCellBlocks); ++by) {
    for (i32 bx = 0; bx < i32(kCellBlocks); ++bx) {
      const i32 so = tu::GetTiledOffset2D(sx + bx, sy + by, kSheetBlockPitch,
                                          kSheetBlockLog2);
      const i32 dof = tu::GetTiledOffset2D(dx + bx, dy + by, kSheetBlockPitch,
                                           kSheetBlockLog2);
      if (so < 0 || dof < 0 || size_t(so) + kSheetBlockBytes > bytes_ ||
          size_t(dof) + kSheetBlockBytes > bytes_)
        continue;
      std::memcpy(payload_ + dof, src + so, kSheetBlockBytes);
    }
  }
}

void CapImage::Draw(u8 *dst, u32 dstPitchPx, const CapBox &box,
                    f32 dim) const {
  const CapBox &src = ink;
  if (!src.w || !src.h)
    return;

  const f32 scale =
      std::min(f32(box.w) / f32(src.w), f32(box.h) / f32(src.h));
  const u32 outW = std::max(1u, u32(f32(src.w) * scale + 0.5f));
  const u32 outH = std::max(1u, u32(f32(src.h) * scale + 0.5f));
  const u32 left = box.x + (box.w - std::min(outW, box.w)) / 2;
  const u32 top = box.y + (box.h - std::min(outH, box.h)) / 2;

  for (u32 y = 0; y < outH; ++y) {
    const u32 sy0 = src.h * y / outH;
    const u32 sy1 = std::max(sy0 + 1, src.h * (y + 1) / outH);
    for (u32 x = 0; x < outW; ++x) {
      const u32 sx0 = src.w * x / outW;
      const u32 sx1 = std::max(sx0 + 1, src.w * (x + 1) / outW);

      u32 acc[4] = {0, 0, 0, 0};
      u32 n = 0;
      for (u32 sy = sy0; sy < sy1; ++sy) {
        for (u32 sx = sx0; sx < sx1; ++sx) {
          const u8 *px = &rgba[(size_t(src.y + sy) * pitchPx +
                                src.x + sx) *
                               4];
          acc[0] += u32(px[0]) * px[3];
          acc[1] += u32(px[1]) * px[3];
          acc[2] += u32(px[2]) * px[3];
          acc[3] += px[3];
          ++n;
        }
      }
      if (!n || !acc[3])
        continue;

      u8 *out = &dst[(size_t(top + y) * dstPitchPx + left + x) * 4];
      for (int c = 0; c < 3; ++c) {
        const f32 v = f32(acc[c]) / f32(acc[3]) * dim;
        out[c] = u8(std::min(255.0f, v));
      }
      out[3] = u8(acc[3] / n);
    }
  }
}

bool CapImage::DrawRow(std::span<const CapImage> caps, u8 *dst,
                       u32 dstPitchPx, const CapBox &box, f32 dim) {
  f32 width = 0.0f;
  u32 tallest = 0;
  for (const CapImage &cap : caps) {
    width += f32(cap.ink.w);
    tallest = std::max(tallest, cap.ink.h);
  }
  if (width <= 0.0f || !tallest || !box.w || !box.h)
    return false;
  const f32 gaps = kCapGap * f32(tallest) * f32(caps.size() - 1);
  const f32 scale = std::min(f32(box.w) / (width + gaps),
                             f32(box.h) / f32(tallest));
  if (caps.size() > kRowsAlwaysDrawn &&
      f32(tallest) * scale < f32(box.h) * kMinRowFill)
    return false;

  f32 x = f32(box.x) + (f32(box.w) - (width + gaps) * scale) * 0.5f;
  for (const CapImage &cap : caps) {
    const u32 w = std::max(1u, u32(f32(cap.ink.w) * scale + 0.5f));
    cap.Draw(dst, dstPitchPx, {u32(x), box.y, w, box.h}, dim);
    x += f32(cap.ink.w) * scale + kCapGap * f32(tallest) * scale;
  }
  return true;
}

CapBox GlyphSheet::CellInk(const std::vector<u8> &rgba, u32 pitchPx,
                           int cell) {
  constexpr u32 kPx = kCellPx;
  const u32 ox = u32(cell % kSheetCols) * kPx;
  const u32 oy = u32(cell / kSheetCols) * kPx;
  u32 x0 = kPx, y0 = kPx, x1 = 0, y1 = 0;
  for (u32 y = 0; y < kPx; ++y) {
    for (u32 x = 0; x < kPx; ++x) {
      if (!rgba[(size_t(oy + y) * pitchPx + ox + x) * 4 + 3])
        continue;
      x0 = std::min(x0, x);
      y0 = std::min(y0, y);
      x1 = std::max(x1, x + 1);
      y1 = std::max(y1, y + 1);
    }
  }
  if (x1 <= x0 || y1 <= y0)
    return {ox, oy, 0, 0};
  return {ox + x0, oy + y0, x1 - x0, y1 - y0};
}

void GlyphSheet::EncodeBC3Block(const u8 *src, u32 srcPitchPx, u8 *block) {
  const u8 *px[16];
  for (u32 t = 0; t < 16; ++t)
    px[t] = src + (size_t(t / kBlockEdge) * srcPitchPx + t % kBlockEdge) * 4;

  u8 aMin = 255, aMax = 0;
  const u8 *bright = px[0];
  const u8 *dark = px[0];
  for (const u8 *p : px) {
    aMin = std::min(aMin, p[3]);
    aMax = std::max(aMax, p[3]);
    if (Luma(p) > Luma(bright))
      bright = p;
    if (Luma(p) < Luma(dark))
      dark = p;
  }

  u8 alpha[8] = {aMax, aMin};
  for (int i = 0; i < 6; ++i)
    alpha[2 + i] = u8(((6 - i) * aMax + (i + 1) * aMin) / 7);
  u64 alphaBits = 0;
  for (u32 t = 0; t < 16; ++t) {
    u32 best = 0, bestErr = 256;
    for (u32 i = 0; i < 8; ++i) {
      const u32 err = u32(std::abs(int(px[t][3]) - int(alpha[i])));
      if (err < bestErr) {
        bestErr = err;
        best = i;
      }
    }
    alphaBits |= u64(aMax == aMin ? 0 : best) << (3 * t);
  }

  u16 c0 = Pack565(bright);
  u16 c1 = Pack565(dark);
  if (c0 < c1)
    std::swap(c0, c1);
  u32 color[4][3];
  for (int ch = 0; ch < 3; ++ch) {
    constexpr int kShift[3] = {11, 5, 0};
    constexpr int kBits[3] = {5, 6, 5};
    const u32 a = Expand565(c0, kShift[ch], kBits[ch]);
    const u32 b = Expand565(c1, kShift[ch], kBits[ch]);
    color[0][ch] = a;
    color[1][ch] = b;
    color[2][ch] = (2 * a + b) / 3;
    color[3][ch] = (a + 2 * b) / 3;
  }
  u32 colorBits = 0;
  for (u32 t = 0; t < 16; ++t) {
    u32 best = 0, bestErr = ~0u;
    for (u32 i = 0; i < 4 && c0 != c1; ++i) {
      u32 err = 0;
      for (int ch = 0; ch < 3; ++ch) {
        const int d = int(px[t][ch]) - int(color[i][ch]);
        err += u32(d * d);
      }
      if (err < bestErr) {
        bestErr = err;
        best = i;
      }
    }
    colorBits |= best << (2 * t);
  }

  block[0] = alpha[0];
  block[1] = alpha[1];
  for (int i = 0; i < 6; ++i)
    block[2 + i] = u8(alphaBits >> (8 * i));
  block[8] = u8(c0);
  block[9] = u8(c0 >> 8);
  block[10] = u8(c1);
  block[11] = u8(c1 >> 8);
  for (int i = 0; i < 4; ++i)
    block[12 + i] = u8(colorBits >> (8 * i));
}

void GlyphSheet::WriteCell(int cell, const u8 *rgba) {
  namespace tu = rex::xenos;
  const i32 cx = i32(cell % kSheetCols) * i32(kCellBlocks);
  const i32 cy = i32(cell / kSheetCols) * i32(kCellBlocks);
  for (u32 by = 0; by < kCellBlocks; ++by) {
    for (u32 bx = 0; bx < kCellBlocks; ++bx) {
      const i32 off = tu::GetTiledOffset2D(cx + i32(bx), cy + i32(by),
                                           kSheetBlockPitch, kSheetBlockLog2);
      if (off < 0 || size_t(off) + kSheetBlockBytes > bytes_)
        continue;
      u8 block[kSheetBlockBytes];
      EncodeBC3Block(rgba + (size_t(by) * kBlockEdge * kCellPx +
                             bx * kBlockEdge) *
                                4,
                     kCellPx, block);
      tu::CopySwapBlock(rex::xenos::Endian::k8in16, payload_ + off, block,
                        kSheetBlockBytes);
    }
  }
}

} // namespace bd::engine
