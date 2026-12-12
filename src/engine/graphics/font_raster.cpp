/**
 * @file    engine/graphics/font_raster.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "engine/graphics/font_raster.h"

#include <algorithm>
#include <cmath>
#include <limits>

// The SDK installs ImGui's copy of stb_truetype, which reads CFF outlines.
// Static linkage keeps this instance apart from the one inside ImGui.
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include <imstb_truetype.h>
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif

namespace bd::engine {

namespace {

// Samples per pixel along each axis, box filtered down.
constexpr i32 kOversample = 4;
constexpr u32 kSamplesPerPixel = kOversample * kOversample;

struct PlacedGlyph {
  i32 glyph;
  f32 penX;
};

} // namespace

struct FontRaster::Face {
  stbtt_fontinfo info{};
  bool valid = false;
};

FontRaster::FontRaster(std::span<const u8> font)
    : face_(std::make_unique<Face>()) {
  const i32 offset = stbtt_GetFontOffsetForIndex(font.data(), 0);
  face_->valid =
      offset >= 0 && stbtt_InitFont(&face_->info, font.data(), offset) != 0;
}

FontRaster::~FontRaster() = default;

std::vector<u8> FontRaster::Coverage(std::u16string_view text,
                                     const Style &style, u32 width, u32 height,
                                     f32 inkCenterX, f32 baselineY) const {
  std::vector<u8> out(size_t(width) * height, 0);
  if (!face_->valid)
    return out;
  const stbtt_fontinfo &info = face_->info;
  const f32 scale =
      stbtt_ScaleForMappingEmToPixels(&info, style.emPx * kOversample);

  // Laid out from pen zero first, to find the ink span to center.
  std::vector<PlacedGlyph> glyphs;
  f32 pen = 0.0f;
  f32 inkLeft = std::numeric_limits<f32>::max();
  f32 inkRight = std::numeric_limits<f32>::lowest();
  for (const char16_t ch : text) {
    const i32 glyph = stbtt_FindGlyphIndex(&info, ch);
    i32 advance = 0;
    stbtt_GetGlyphHMetrics(&info, glyph, &advance, nullptr);
    i32 x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    if (!stbtt_IsGlyphEmpty(&info, glyph) &&
        stbtt_GetGlyphBox(&info, glyph, &x0, &y0, &x1, &y1)) {
      inkLeft = std::min(inkLeft, pen + x0 * scale);
      inkRight = std::max(inkRight, pen + x1 * scale);
      glyphs.push_back({glyph, pen});
    }
    pen += advance * scale + style.trackingPx * kOversample;
  }
  if (glyphs.empty())
    return out;

  const i32 sampleW = i32(width) * kOversample;
  const i32 sampleH = i32(height) * kOversample;
  const f32 shift = inkCenterX * kOversample - (inkLeft + inkRight) * 0.5f;
  const i32 baseline = i32(std::lround(baselineY * kOversample));

  std::vector<u8> samples(size_t(sampleW) * sampleH, 0);
  std::vector<u8> bitmap;
  for (const PlacedGlyph &placed : glyphs) {
    const f32 originX = placed.penX + shift;
    const f32 whole = std::floor(originX);
    const f32 fraction = originX - whole;
    i32 x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    stbtt_GetGlyphBitmapBoxSubpixel(&info, placed.glyph, scale, scale,
                                    fraction, 0.0f, &x0, &y0, &x1, &y1);
    const i32 w = x1 - x0;
    const i32 h = y1 - y0;
    if (w <= 0 || h <= 0)
      continue;
    bitmap.assign(size_t(w) * h, 0);
    stbtt_MakeGlyphBitmapSubpixel(&info, bitmap.data(), w, h, w, scale, scale,
                                  fraction, 0.0f, placed.glyph);
    const i32 left = i32(whole) + x0;
    const i32 top = baseline + y0;
    for (i32 y = 0; y < h; ++y) {
      const i32 sy = top + y;
      if (sy < 0 || sy >= sampleH)
        continue;
      for (i32 x = 0; x < w; ++x) {
        const i32 sx = left + x;
        if (sx < 0 || sx >= sampleW)
          continue;
        u8 &sample = samples[size_t(sy) * sampleW + sx];
        sample = u8(std::min(255, sample + bitmap[size_t(y) * w + x]));
      }
    }
  }

  for (u32 y = 0; y < height; ++y) {
    for (u32 x = 0; x < width; ++x) {
      u32 sum = 0;
      for (i32 sy = 0; sy < kOversample; ++sy) {
        const u8 *row = samples.data() +
                        (size_t(y) * kOversample + sy) * sampleW +
                        size_t(x) * kOversample;
        for (i32 sx = 0; sx < kOversample; ++sx)
          sum += row[sx];
      }
      out[size_t(y) * width + x] =
          u8((sum + kSamplesPerPixel / 2) / kSamplesPerPixel);
    }
  }
  return out;
}

} // namespace bd::engine
