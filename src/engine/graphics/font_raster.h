/**
 * @file    engine/graphics/font_raster.h
 * @brief   Text in a font rendered to a coverage image, for textures composed
 *          at run time.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <memory>
#include <span>
#include <string_view>
#include <vector>

#include <rex/types.h>

namespace bd::engine {

// Unkerned. Each glyph sits at the advance of the one before it plus the
// tracking. Safe from any thread once constructed.
class FontRaster {
public:
  // The advances scale with advanceEmPx and the outlines with glyphEmPxX and
  // glyphEmPxY.
  struct Style {
    f32 advanceEmPx;
    f32 glyphEmPxX;
    f32 glyphEmPxY;
    f32 trackingPx;
  };

  // Unhinted outlines with exact area coverage. The font bytes are borrowed
  // and have to outlive the raster.
  explicit FontRaster(std::span<const u8> font);
  // A face the host installs, drawn hinted and bilevel at four times the size
  // and box filtered, in 17 levels. Empty where the host has no such face.
  static FontRaster Host(std::string_view face);
  FontRaster(FontRaster &&) noexcept;
  FontRaster &operator=(FontRaster &&) noexcept;
  ~FontRaster();

  explicit operator bool() const;

  // One coverage byte per pixel of a width by height image, row major. The
  // baseline lies at baselineY. The pen starts on the whole pixel at or left
  // of the start that puts the middle of the ink on inkCenterX.
  std::vector<u8> Coverage(std::u16string_view text, const Style &style,
                           u32 width, u32 height, f32 inkCenterX,
                           f32 baselineY) const;

private:
  struct Face;
  explicit FontRaster(std::unique_ptr<Face> face);
  std::vector<u8> OutlineCoverage(std::u16string_view text,
                                  const Style &style, u32 width, u32 height,
                                  f32 inkCenterX, f32 baselineY) const;
  std::vector<u8> HostCoverage(std::u16string_view text, const Style &style,
                               u32 width, u32 height, f32 inkCenterX,
                               f32 baselineY) const;
  std::unique_ptr<Face> face_;
};

} // namespace bd::engine
