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

// The layout of rows row_pitch bytes apart, a multiple of 256, at offset, a
// multiple of 512. rows counts block rows for a BCn format.
nri::TextureDataLayoutDesc UploadLayout(u64 offset, u32 row_pitch, u32 rows);

// Copy a texture's mappedMemory scratch into subresource 0 through the upload
// ring.
void UploadTextureFromMapped(GuestTexture *tex);

// One already-untiled, 256-row-aligned mip level.
struct BCMipLevel {
  const void *data;
  size_t size;
  u32 width;
  u32 height;
  u32 row_width_texels; // texels between the starts of two rows
};

// Every builder below takes data that is already untiled with 256-byte-aligned
// rows, and returns a heap-new GuestTexture the caller owns, or nullptr.
GuestTexture *BuildBCMirrorTexture(u32 width, u32 height, u32 format,
                                   const void *block_data,
                                   size_t block_data_size,
                                   u32 row_width_texels);

// levels[0] is the base.
GuestTexture *BuildBCMirrorTexture2DMips(u32 width, u32 height, u32 format,
                                         const BCMipLevel *levels,
                                         u32 level_count);

// arraySize=6 CUBE.
GuestTexture *BuildBCMirrorTextureCube(u32 width, u32 height, u32 format,
                                       const u8 *faces[6],
                                       size_t face_byte_size,
                                       u32 row_width_texels);

// Slices contiguous in slice_data, slice 0 first, uploaded in one copy.
GuestTexture *BuildBCMirrorTextureVolume(u32 width, u32 height, u32 depth,
                                         u32 format, const void *slice_data,
                                         size_t slice_data_size,
                                         u32 row_width_texels);

} // namespace bd::gpu
