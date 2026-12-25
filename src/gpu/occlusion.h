/**
 * @file    gpu/occlusion.h
 * @brief   Sun visibility occlusion query, behind the lens flare.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include "gpu/nri_interface.h"
#include <rex/types.h>

namespace bd::gpu {

inline constexpr u32 kOcclusionFullCount = 16384;

class Occlusion {
public:
  static void Begin();
  static void End();

  static u32 Count();

  static nri::ShaderDesc CountPS();
};

} // namespace bd::gpu
