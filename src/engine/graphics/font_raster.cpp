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
#include <string>
#include <utility>

#include <rex/platform.h>

#include "platform/platform.h"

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

constexpr i32 kFullCoverage = 255;
#if REX_PLATFORM_WIN32
constexpr i32 kHostScale = 4;
constexpr i32 kHostSamples = kHostScale * kHostScale;
// Any size tells whether the host has a face.
constexpr i32 kHostCheckEmPx = 16;
#endif

struct PlacedGlyph {
  i32 glyph;
  f32 penX;
};

} // namespace

struct FontRaster::Face {
  stbtt_fontinfo info{};
  std::string hostFace;
  bool valid = false;
};

FontRaster::FontRaster(std::span<const u8> font)
    : face_(std::make_unique<Face>()) {
  if (font.empty())
    return;
  const i32 offset = stbtt_GetFontOffsetForIndex(font.data(), 0);
  face_->valid =
      offset >= 0 && stbtt_InitFont(&face_->info, font.data(), offset) != 0;
}

FontRaster::FontRaster(std::unique_ptr<Face> face) : face_(std::move(face)) {}

FontRaster FontRaster::Host(std::string_view face) {
  auto host = std::make_unique<Face>();
#if REX_PLATFORM_WIN32
  host->hostFace = face;
  host->valid = static_cast<bool>(
      bd::platform::HostFont(face, kHostCheckEmPx, kHostCheckEmPx));
#endif
  return FontRaster(std::move(host));
}

FontRaster::FontRaster(FontRaster &&) noexcept = default;
FontRaster &FontRaster::operator=(FontRaster &&) noexcept = default;
FontRaster::~FontRaster() = default;

FontRaster::operator bool() const { return face_ && face_->valid; }

std::vector<u8> FontRaster::Coverage(std::u16string_view text,
                                     const Style &style, u32 width, u32 height,
                                     f32 inkCenterX, f32 baselineY) const {
  if (!*this)
    return std::vector<u8>(size_t(width) * height, 0);
  if (!face_->hostFace.empty())
    return HostCoverage(text, style, width, height, inkCenterX, baselineY);
  return OutlineCoverage(text, style, width, height, inkCenterX, baselineY);
}

std::vector<u8> FontRaster::OutlineCoverage(std::u16string_view text,
                                            const Style &style, u32 width,
                                            u32 height, f32 inkCenterX,
                                            f32 baselineY) const {
  std::vector<u8> out(size_t(width) * height, 0);
  const stbtt_fontinfo &info = face_->info;
  const f32 advanceScale =
      stbtt_ScaleForMappingEmToPixels(&info, style.advanceEmPx);
  const f32 scaleX = stbtt_ScaleForMappingEmToPixels(&info, style.glyphEmPxX);
  const f32 scaleY = stbtt_ScaleForMappingEmToPixels(&info, style.glyphEmPxY);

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
      inkLeft = std::min(inkLeft, pen + x0 * scaleX);
      inkRight = std::max(inkRight, pen + x1 * scaleX);
      glyphs.push_back({glyph, pen});
    }
    pen += advance * advanceScale + style.trackingPx;
  }
  if (glyphs.empty())
    return out;

  const f32 start = std::floor(inkCenterX - (inkLeft + inkRight) * 0.5f);
  const f32 baseRow = std::floor(baselineY);
  const f32 baseFraction = baselineY - baseRow;

  std::vector<u8> bitmap;
  for (const PlacedGlyph &placed : glyphs) {
    const f32 originX = start + placed.penX;
    const f32 whole = std::floor(originX);
    const f32 fraction = originX - whole;
    i32 x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    stbtt_GetGlyphBitmapBoxSubpixel(&info, placed.glyph, scaleX, scaleY,
                                    fraction, baseFraction, &x0, &y0, &x1,
                                    &y1);
    const i32 w = x1 - x0;
    const i32 h = y1 - y0;
    if (w <= 0 || h <= 0)
      continue;
    bitmap.assign(size_t(w) * h, 0);
    stbtt_MakeGlyphBitmapSubpixel(&info, bitmap.data(), w, h, w, scaleX,
                                  scaleY, fraction, baseFraction,
                                  placed.glyph);
    const i32 left = i32(whole) + x0;
    const i32 top = i32(baseRow) + y0;
    for (i32 y = 0; y < h; ++y) {
      const i32 py = top + y;
      if (py < 0 || py >= i32(height))
        continue;
      for (i32 x = 0; x < w; ++x) {
        const i32 px = left + x;
        if (px < 0 || px >= i32(width))
          continue;
        u8 &texel = out[size_t(py) * width + px];
        texel = u8(std::min(kFullCoverage, texel + bitmap[size_t(y) * w + x]));
      }
    }
  }
  return out;
}

std::vector<u8> FontRaster::HostCoverage(std::u16string_view text,
                                         const Style &style, u32 width,
                                         u32 height, f32 inkCenterX,
                                         f32 baselineY) const {
  std::vector<u8> out(size_t(width) * height, 0);
#if REX_PLATFORM_WIN32
  const bd::platform::HostFont font(
      face_->hostFace, i32(std::lround(style.glyphEmPxX * kHostScale)),
      i32(std::lround(style.glyphEmPxY * kHostScale)));
  if (!font)
    return out;
  const f32 advanceScale =
      style.advanceEmPx * kHostScale / f32(font.UnitsPerEm());

  struct HostGlyph {
    bd::platform::HostFont::Glyph glyph;
    i32 penX;
  };
  std::vector<HostGlyph> glyphs;
  f32 pen = 0.0f;
  i32 inkLeft = std::numeric_limits<i32>::max();
  i32 inkRight = std::numeric_limits<i32>::min();
  for (const char16_t ch : text) {
    bd::platform::HostFont::Glyph glyph = font.Render(ch);
    const i32 penX = i32(std::lround(pen));
    pen += glyph.advance * advanceScale + style.trackingPx * kHostScale;
    if (glyph.pixels.empty())
      continue;
    inkLeft = std::min(inkLeft, penX + glyph.left);
    inkRight = std::max(inkRight, penX + glyph.left + glyph.width);
    glyphs.push_back({std::move(glyph), penX});
  }
  if (glyphs.empty())
    return out;

  const i32 start =
      i32(std::floor(inkCenterX - (inkLeft + inkRight) * 0.5f / kHostScale)) *
      kHostScale;
  const i32 baseline = i32(std::lround(baselineY * kHostScale));
  const i32 sampleW = i32(width) * kHostScale;
  const i32 sampleH = i32(height) * kHostScale;
  std::vector<u8> samples(size_t(sampleW) * sampleH, 0);
  for (const HostGlyph &placed : glyphs) {
    const bd::platform::HostFont::Glyph &glyph = placed.glyph;
    for (i32 y = 0; y < glyph.height; ++y) {
      const i32 sy = baseline - glyph.top + y;
      if (sy < 0 || sy >= sampleH)
        continue;
      for (i32 x = 0; x < glyph.width; ++x) {
        const i32 sx = start + placed.penX + glyph.left + x;
        if (sx >= 0 && sx < sampleW &&
            glyph.pixels[size_t(y) * glyph.width + x])
          samples[size_t(sy) * sampleW + sx] = 1;
      }
    }
  }

  for (u32 y = 0; y < height; ++y) {
    for (u32 x = 0; x < width; ++x) {
      i32 count = 0;
      for (i32 sy = 0; sy < kHostScale; ++sy) {
        const u8 *row = samples.data() +
                        (size_t(y) * kHostScale + sy) * sampleW +
                        size_t(x) * kHostScale;
        for (i32 sx = 0; sx < kHostScale; ++sx)
          count += row[sx];
      }
      out[size_t(y) * width + x] =
          u8((count * kFullCoverage + kHostSamples / 2) / kHostSamples);
    }
  }
#endif
  return out;
}

} // namespace bd::engine
