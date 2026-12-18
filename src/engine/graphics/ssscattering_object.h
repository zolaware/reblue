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

namespace bd::engine {

// The CharaVO of a field character other than an enemy makes the binds
// mcl__ssscattering_object__BindConstantsAndTexture makes, with the values
// from the bd.ssscatter settings.
class SsScatteringObject {
public:
  // Render thread. The constants at PS c50..c52 and the texture at sampler
  // 12.
  static void Bind();

  // Before the title launches.
  static void AttachTitle();

  // After the title unloaded. Resets the constant buffer address without
  // touching game memory.
  static void DetachTitle();
};

} // namespace bd::engine
