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

// Used on the title's threads only. A freed texture's VA can be reused by the
// next one, so the handle holds the sequence number of its allocation.
class NativeTexture {
public:
  static void Create(u32 address, std::string_view name);

  static void Evict(u32 address);

  // Compared as a lowercase basename, so the path a texlist requests and the
  // stem a preload names match the same entry.
  static std::vector<NativeTexture> Named(std::string_view name);

  explicit operator bool() const;

  u32 Address() const { return address_; }
  u64 Sequence() const { return sequence_; }

  // The header is a D3DTexture. One with another size or format is refused,
  // since the physical allocation cannot change size.
  bool Replace(std::span<const u8> header, std::span<const u8> texels) const;

private:
  NativeTexture(u32 address, u64 sequence)
      : address_(address), sequence_(sequence) {}

  u32 address_ = 0;
  u64 sequence_ = 0;
};

struct TextureContent {
  float u0 = 0.0f;
  float v0 = 0.0f;
  float u1 = 1.0f;
  float v1 = 1.0f;

  float Width() const { return u1 - u0; }
  float Height() const { return v1 - v0; }

  // A flat field encodes to the same bytes everywhere, so whole blocks are
  // compared.
  static TextureContent Scan(u32 guest_va);
};

} // namespace bd::gpu
