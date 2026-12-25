/**
 * @file    gpu/output.h
 * @brief   The render rectangle BD targets, and the design canvas its 2D layer
 *          is authored against.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <rex/types.h>

namespace bd::gpu {

// The size every HUD coordinate, text glyph and 2D quad of the game is authored
// for.
constexpr float kDesignCanvasWidth = 1280.0f;
constexpr float kDesignCanvasHeight = 720.0f;
constexpr double kDesignCanvasAspect = kDesignCanvasWidth / kDesignCanvasHeight;

// Wide enough for the multiple of 8 rounding of the fit rect. The nearest real
// ratio, 16:10, is 0.18 away.
constexpr double kDesignCanvasAspectEpsilon = 0.01;

class Output {
public:
  static void Init(u32 window_w, u32 window_h);

  // Call before the SDK systems that hold the settings shut down.
  static void Shutdown();

  static bool Recompute();

  static bool ConfiguredResolution(i32 &w, i32 &h);
  static u32 Generation();

  static bool RenderSize(u32 &w, u32 &h);

  static void HostScale(float &kx, float &ky);

  static const char *ConfiguredWindowAspect();

  static bool StretchToFill();

  // The ratio of the render rect. The multiple of 8 rounding moves it off the
  // bd.aspect_ratio setting.
  static double RenderAspect();

  // The ratio the projection and the 2D layer are built for. Stretch mode uses
  // the design canvas while the image covers the window.
  static double ProjectionAspect();

  // The fit rounds down to a multiple of 8 for BD's buffer alignment. An aspect
  // of 0 fills the rectangle.
  static void ComputeFit(u32 swapW, u32 swapH, double aspect, u32 &fitW,
                         u32 &fitH, i32 &offX, i32 &offY);
};

} // namespace bd::gpu
