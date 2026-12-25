/**
 * @file    engine/graphics/shader_system.h
 * @brief   The engine's shader system: the host shaders of its runtime 2D blit
 *          and of its two bloom bright masks.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

namespace bd::engine {

class ShaderSystem {
public:
  static void Init();

  // After the title unloaded. Clears the blit shaders without touching game
  // memory.
  static void DetachTitle();
};

} // namespace bd::engine
