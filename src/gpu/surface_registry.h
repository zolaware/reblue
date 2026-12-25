/**
 * @file    gpu/surface_registry.h
 * @brief   One persistent host surface per RT/DS the engine creates.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <rex/types.h>

namespace bd::gpu {

struct GuestTexture;

class SurfaceRegistry {
public:
  static GuestTexture *Get(u32 width, u32 height, u32 guest_format,
                           u32 sample_count);

  // Per thread. Any create clears the pending exemption, matched or not, so a
  // site whose create is skipped cannot leak it to a later one.
  static void ExemptNext(u32 width, u32 height);
  static bool TakeExemption(u32 width, u32 height);

  // Per thread. A pass with a pool of its own never takes the surface another
  // pass's resolve lives in, which it would have to copy out first.
  static void SetPool(u8 pool);

  static void Tick();

  static void Clear();

  // Held surfaces are recreated in place, so their pointers stay valid.
  static u32 Rescale(float kx, float ky);
};

} // namespace bd::gpu
