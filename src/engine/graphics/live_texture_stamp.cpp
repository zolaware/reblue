/**
 * @file    engine/graphics/live_texture_stamp.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "engine/graphics/live_texture_stamp.h"

#include <algorithm>

#include "engine/graphics/guest_texture.h"
#include "gpu/gpu.h"

namespace bd::engine {

void LiveTextureStamp::Sync(
    const char *name, u32 generation,
    const std::function<std::vector<u8>()> &compose) {
  const std::vector<gpu::NativeTexture> textures =
      gpu::NativeTexture::Named(name);

  for (auto it = stamped_.begin(); it != stamped_.end();) {
    const bool live = std::any_of(
        textures.begin(), textures.end(), [&](const gpu::NativeTexture &t) {
          return t.Sequence() == it->first;
        });
    it = live ? std::next(it) : stamped_.erase(it);
  }

  std::vector<u8> blob;
  for (const gpu::NativeTexture &texture : textures) {
    const auto it = stamped_.find(texture.Sequence());
    if (it != stamped_.end() && it->second == generation)
      continue;
    if (blob.empty()) {
      blob = compose();
      if (blob.empty())
        return;
    }
    const GuestTextureFile file = SplitGuestTexture(blob);
    // Recorded even when the replace is refused: a geometry mismatch means the
    // instance was not loaded from this provider's art, and asking again next
    // tick cannot change that.
    texture.Replace(file.header, file.texels);
    stamped_[texture.Sequence()] = generation;
  }
}

} // namespace bd::engine
