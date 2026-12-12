/**
 * @file    platform/host_font.h
 * @brief   A font face the host installs, rasterized by the host's font
 *          engine. Windows only.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <memory>
#include <string_view>
#include <vector>

#include <rex/types.h>

namespace bd::platform {

// Hinted and bilevel, the way GDI draws text with antialiasing off. Safe from
// any thread.
class HostFont {
public:
  struct Glyph {
    // One byte a pixel, 0 or 1, row major.
    std::vector<u8> pixels;
    i32 width = 0;
    i32 height = 0;
    // The top left pixel relative to the pen on the baseline, y up.
    i32 left = 0;
    i32 top = 0;
    // Unhinted, in font units.
    u32 advance = 0;
  };

  // The face at the given pixels per em on each axis.
  HostFont(std::string_view face, i32 emPxX, i32 emPxY);
  ~HostFont();
  HostFont(const HostFont &) = delete;
  HostFont &operator=(const HostFont &) = delete;

  // Whether the host has the face, rather than a substitute.
  explicit operator bool() const;

  u32 UnitsPerEm() const;
  Glyph Render(char16_t ch) const;

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

} // namespace bd::platform
