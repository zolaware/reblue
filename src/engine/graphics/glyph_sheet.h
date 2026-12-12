/**
 * @file    engine/graphics/glyph_sheet.h
 * @brief   The button glyph sheet as texels: a grid of 64px cells in tiled
 *          DXT5, and the key caps drawn from its decoded pixels.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <cstddef>
#include <span>
#include <vector>

#include <rex/types.h>

#include "engine/d2anime/anime_layout.h"

namespace bd::engine {

struct CapBox {
  u32 x, y, w, h;
};

struct CapImage {
  const u8 *rgba;
  u32 pitchPx;
  CapBox ink;

  // Draws the caps side by side, scaled to fit box. False when there is
  // nothing to draw, or when more than two caps would fill less than half
  // the box height.
  static bool DrawRow(std::span<const CapImage> caps, u8 *dst, u32 dstPitchPx,
                      const CapBox &box, f32 dim);

  void Draw(u8 *dst, u32 dstPitchPx, const CapBox &box, f32 dim) const;
};

// The texel payload of the sheet, written in place.
class GlyphSheet {
public:
  static constexpr u32 kCols = 8;
  static constexpr u32 kRows = 32;
  static constexpr u32 kCellPx = 64;

  // Where the texel payload starts in the sheet file.
  static constexpr size_t kPayloadOffset = 2048;

  GlyphSheet(u8 *payload, size_t bytes) : payload_(payload), bytes_(bytes) {}

  static UVRect CellRect(int cell);

  // The inked bounds of one cell of a decoded sheet, zero sized for a cell
  // with no ink.
  static CapBox CellInk(const std::vector<u8> &rgba, u32 pitchPx, int cell);

  // Copies a cell of src, a payload of the same size, over one of this one.
  void CopyCell(const u8 *src, int dstCell, int srcCell);

  // Encodes one cell of 64px RGBA into the cell.
  void WriteCell(int cell, const u8 *rgba);

private:
  static void EncodeBC3Block(const u8 *src, u32 srcPitchPx, u8 *block);

  u8 *payload_ = nullptr;
  size_t bytes_ = 0;
};

} // namespace bd::engine
