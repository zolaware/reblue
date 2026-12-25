/**
 * @file    engine/graphics/ssscattering_object.h
 * @brief   The engine's subsurface scattering material,
 *          mcl::ssscattering_object, and its binds on a field character.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <rex/types.h>

namespace bd::engine {

// The CharaVO of a field character other than an enemy makes the binds
// mcl__ssscattering_object__BindConstantsAndTexture makes, with the values
// from the bd.ssscatter settings.
class SsScatteringObject {
public:
  // Render thread. The constants at PS c50..c52 and the texture at sampler
  // 12.
  static void Bind();

  // Whether blur is the object that blurs the scattering texture.
  static bool IsBlur(u32 blur);

  // The scattering texture follows the render rate and the output size, so its
  // blur steps over the stock 256x256 texel to keep the kernel's width on
  // screen, the width folded to the height's scale.
  static void PinBlurTapStep(f64 &w, f64 &h);

  // Before the title launches.
  static void AttachTitle();

  // After the title unloaded. Resets the constant buffer address without
  // touching game memory.
  static void DetachTitle();
};

} // namespace bd::engine
