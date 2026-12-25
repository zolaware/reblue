/**
 * @file    engine/hud/design_canvas.h
 * @brief   The 1280 by 720 canvas the 2D layer is authored against, fit to a
 *          render rect of another ratio.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <span>

#include <rex/types.h>

namespace bd::gpu {
struct GuestTexture;
} // namespace bd::gpu

namespace bd::engine {

class DesignCanvas {
public:
  // Whether the composed ratio is far enough off the design canvas to be worth
  // re-fitting the 2D layer into its centered sub-rect.
  static bool FitActive();

  // What a design canvas coordinate is scaled by, about the canvas center, to
  // keep BD's authored 2D layout on a render rect of another ratio. 1 on the
  // axis the ratio left alone.
  static f32 ScaleX();
  static f32 ScaleY();

  // How far past the design canvas, in canvas units, an element has to be moved
  // for that scale to put it on the surface edge rather than the canvas edge.
  // Zero on the axis the ratio left alone.
  static f32 OverscanX();
  static f32 OverscanY();

  static void FilterUpVertices(std::span<u8> vertices, u32 stride,
                               u32 primitiveType, u32 source,
                               const gpu::GuestTexture *texture0);

  // After the title unloaded.
  static void DetachTitle();
};

} // namespace bd::engine
