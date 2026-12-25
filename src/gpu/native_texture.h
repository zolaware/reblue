/**
 * @file    gpu/native_texture.h
 * @brief   A live native content texture, found by asset name and rewritten in
 *          place, and the uv sub-rect of its content.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <span>
#include <string_view>
#include <vector>

#include <rex/types.h>

namespace bd::gpu {

// One allocation of a native texture: its D3DTexture VA and the sequence number
// of the allocation. A freed texture's VA can be reused by the next one, so the
// handle is only true while the VA still holds the same allocation. Guest
// thread, like everything else here.
class NativeTexture {
public:
  // Builds the host mirror of the D3DTexture at address. A mirror already
  // there is stale and is replaced. The name may be empty.
  static void Create(u32 address, std::string_view name);

  // Queues the host mirror for deferred teardown.
  static void Evict(u32 address);

  // The live native textures whose asset name matches, compared as a lowercased
  // basename with no directory or extension, so both the full path a texlist
  // request logs and the bare stem a preload names find the same entry.
  static std::vector<NativeTexture> Named(std::string_view name);

  explicit operator bool() const;

  u32 Address() const { return address_; }
  u64 Sequence() const { return sequence_; }

  // Rewrites the texture's tiled payload and rebuilds the host mirror, so every
  // prompt already on screen shows the new texels on its next draw. The header
  // is a D3DTexture. It must carry the same dimensions and format the live
  // texture was created with, a mismatch is refused, since the physical
  // allocation cannot change size underneath the engine.
  bool Replace(std::span<const u8> header, std::span<const u8> texels) const;

private:
  NativeTexture(u32 address, u64 sequence)
      : address_(address), sequence_(sequence) {}

  u32 address_ = 0;
  u64 sequence_ = 0;
};

// Mip 0's uv sub-rect outside the flat field its corner block carries, for the
// views that fit a whole guest texture into a frame.
struct TextureContent {
  float u0 = 0.0f;
  float v0 = 0.0f;
  float u1 = 1.0f;
  float v1 = 1.0f;

  float Width() const { return u1 - u0; }
  float Height() const { return v1 - v0; }

  // Whole blocks compared against the corner block, since a flat field encodes
  // to the same bytes everywhere. The whole texture back when nothing differs.
  static TextureContent Scan(u32 guest_va);
};

} // namespace bd::gpu
