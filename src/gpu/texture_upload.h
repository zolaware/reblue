/**
 * @file    gpu/texture_upload.h
 * @brief   Host mirror textures built from already-untiled guest data, and the
 *          mapped-memory upload path.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <cstddef>
#include <memory>
#include <span>

#include <rex/types.h>

#include "gpu/resources.h"

namespace bd::gpu {

struct BufferToTextureCopy {
  nri::TextureRegionDesc dst;
  // data.offset starts at the beginning of src.
  nri::Buffer *src = nullptr;
  nri::TextureDataLayoutDesc data;
};

// Leaves the texture readable by shaders. Subresources the copies do not cover
// must have been initialized. Caller holds state().mutex.
void CopyBufferToTextureLocked(CommandList &cmd, GuestTexture &texture,
                               std::span<const BufferToTextureCopy> copies);

// The D3D12 texture data pitch and placement alignments.
constexpr u32 kUploadRowAlignment = 256;
constexpr u32 kUploadPlacementAlignment = 512;

// row_pitch is a multiple of kUploadRowAlignment, offset of
// kUploadPlacementAlignment. rows counts block rows for a BCn format.
nri::TextureDataLayoutDesc UploadLayout(u64 offset, u32 row_pitch, u32 rows);

// Copy a texture's mappedMemory scratch into subresource 0 through the upload
// ring.
void UploadTextureFromMapped(GuestTexture *tex);

struct TextureLevel {
  const void *data = nullptr;
  size_t size = 0;
  u32 row_pitch = 0;
  u32 mip = 0;
  u32 layer = 0;
};

struct MirrorTextureDesc {
  TextureDimension dimension = TextureDimension::k2D;
  u32 format = 0;
  u32 width = 0;
  u32 height = 0;
  u32 depth = 0;
  u32 mip_levels = 1;
};

std::unique_ptr<GuestTexture>
CreateMirrorTexture(const MirrorTextureDesc &desc,
                    std::span<const TextureLevel> levels);

} // namespace bd::gpu
