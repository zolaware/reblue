/**
 * @file    engine/graphics/font_raster.h
 * @brief   Text in an embedded font rendered to a coverage image, for textures
 *          composed at run time.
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

// Unhinted and unkerned. Each glyph sits at the advance of the one before it
// plus the tracking. Safe from any thread once constructed.
class FontRaster {
public:
  struct Style {
    f32 emPx;
    f32 trackingPx;
  };

  // The font bytes are borrowed and have to outlive the raster.
  explicit FontRaster(std::span<const u8> font);
  ~FontRaster();

  // One coverage byte per pixel of a width by height image, row major. The
  // baseline lies on the pixel edge baselineY, and the ink spans an equal
  // distance either side of the pixel edge inkCenterX.
  std::vector<u8> Coverage(std::u16string_view text, const Style &style,
                           u32 width, u32 height, f32 inkCenterX,
                           f32 baselineY) const;

private:
  struct Face;
  std::unique_ptr<Face> face_;
};

} // namespace bd::engine
