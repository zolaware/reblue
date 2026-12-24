/**
 * @file    gpu/texture_upload.cpp
 * @brief   BC and RGBA host mirror texture builders, and mapped-memory
 *          texture upload.
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "gpu/texture_upload.h"

#include <algorithm>
#include <mutex>
#include <span>
#include <vector>

#include <rex/platform/perf.h>

#include "core/logging.h"
#include "gpu/constant_buffers.h"
#include "gpu/format.h"
#include "gpu/frame.h"
#include "gpu/nri_interface.h"

namespace bd::gpu {

namespace {

// Dims + per-subresource upload list describing one host BC/RGBA mirror. The
// four BuildBCMirror* wrappers fill this and delegate to BuildBCMirrorCore.
struct BCMirrorDesc {
  ResourceType resource_type;
  TextureDimension dimension;
  nri::Format format;
  u32 width;
  u32 height;
  u32 depth; // 0 for 2D/cube (GuestTexture::depth default), N volume
  u32 mip_levels;
  u32 array_size; // 1 for 2D/volume, 6 for cube
  const char *caller_name;
};

struct BCSubresourceUpload {
  const void *data;
  size_t size;
  u32 row_width_texels; // texels between the starts of two rows
  u32 mip;
  u32 layer; // face index (0 for non-cube)
};

// The uploads cover every subresource. They precede the SRV bind so a failure
// path deletes the texture without leaking a slot (GuestTexture has no
// destructor-side slot release).
GuestTexture *BuildBCMirrorCore(const BCMirrorDesc &d,
                                const BCSubresourceUpload *uploads,
                                u32 upload_count) {
  auto &s = state();
  std::lock_guard lock(s.mutex);
  if (!s.ready)
    return nullptr;
  BeginCommandList(s);
  if (!s.command_list_open)
    return nullptr;

  auto *t = new GuestTexture(d.resource_type);
  t->SetSize(d.width, d.height);
  t->depth = d.depth;
  t->mipLevels = d.mip_levels;
  t->format = d.format;
  t->SetViewDimension(d.dimension);

  nri::TextureDesc desc{};
  desc.type = d.dimension == TextureDimension::k3D
                  ? nri::TextureType::TEXTURE_3D
                  : nri::TextureType::TEXTURE_2D;
  desc.usage = nri::TextureUsageBits::SHADER_RESOURCE;
  desc.format = d.format;
  desc.width = static_cast<nri::Dim_t>(t->hostWidth);
  desc.height = static_cast<nri::Dim_t>(t->hostHeight);
  desc.depth = static_cast<nri::Dim_t>(std::max(d.depth, 1u));
  desc.mipNum = static_cast<nri::Dim_t>(d.mip_levels);
  desc.layerNum = static_cast<nri::Dim_t>(d.array_size);
  desc.sampleNum = 1;
  t->textureHolder = CreateHostTexture(desc, "bc-mirror");
  t->SetTexture(t->textureHolder.get());
  if (!t->texture) {
    delete t;
    return nullptr;
  }

  std::vector<ConstantAllocation> allocs(upload_count);
  for (u32 i = 0; i < upload_count; ++i) {
    allocs[i] = UploadHostBytes(uploads[i].data,
                                static_cast<u32>(uploads[i].size), 0x200);
    if (!allocs[i].memory) {
      REXBD_ERROR("{}: upload of subresource {} ({} bytes) failed", d.caller_name,
               i, uploads[i].size);
      delete t;
      return nullptr;
    }
  }

  if (BindTextureSRVLocked(s, t) == kInvalidDescriptorIndex) {
    REXBD_ERROR("{}: no descriptor", d.caller_name);
    delete t;
    return nullptr;
  }

  const nri::FormatProps &props = *nri::nriGetFormatProps(d.format);
  std::vector<BufferToTextureCopy> copies(upload_count);
  for (u32 i = 0; i < upload_count; ++i) {
    const BCSubresourceUpload &upload = uploads[i];
    const u32 mip_height = std::max(t->hostHeight >> upload.mip, 1u);
    const u32 rows = (mip_height + props.blockHeight - 1) / props.blockHeight;
    const u32 row_pitch =
        upload.row_width_texels / props.blockWidth * props.stride;
    copies[i].dst.mipOffset = static_cast<nri::Dim_t>(upload.mip);
    copies[i].dst.layerOffset = static_cast<nri::Dim_t>(upload.layer);
    copies[i].src = allocs[i].ref.buffer;
    copies[i].data = UploadLayout(allocs[i].ref.offset, row_pitch, rows);
  }
  CopyBufferToTextureLocked(*s.command_list, *t, copies);
  return t;
}

bool MakeBCMirrorDesc(const char *caller, u32 format, u32 width, u32 height,
                      BCMirrorDesc &out) {
  nri::Format fmt;
  if (!BCFormatFromGuestByte(format, fmt)) {
    REXBD_WARN("{}: unsupported BC format 0x{:X}", caller, format);
    return false;
  }
  out = BCMirrorDesc{};
  out.resource_type = ResourceType::Texture;
  out.dimension = TextureDimension::k2D;
  out.format = fmt;
  out.width = width;
  out.height = height;
  out.depth = 0;
  out.mip_levels = 1;
  out.array_size = 1;
  out.caller_name = caller;
  return true;
}

// Adds copies of zeros for everything in the texture except slice 0 of the first
// mip level and layer. False when the zeros do not fit an upload.
bool AppendZeroCopies(const nri::TextureDesc &desc, u32 row_pitch,
                      std::vector<BufferToTextureCopy> &copies) {
  if (desc.mipNum == 1 && desc.layerNum == 1 && desc.depth == 1)
    return true;
  const std::vector<u8> zeros(size_t(row_pitch) * desc.height * desc.depth, 0u);
  const ConstantAllocation up =
      UploadHostBytes(zeros.data(), static_cast<u32>(zeros.size()), 0x200);
  if (!up.memory)
    return false;
  for (nri::Dim_t layer = 0; layer < desc.layerNum; ++layer) {
    for (nri::Dim_t mip = 0; mip < desc.mipNum; ++mip) {
      const bool first = layer == 0 && mip == 0;
      if (first && desc.depth == 1)
        continue;
      BufferToTextureCopy &copy = copies.emplace_back();
      copy.dst.mipOffset = mip;
      copy.dst.layerOffset = layer;
      if (first) {
        copy.dst.z = 1;
        copy.dst.depth = static_cast<nri::Dim_t>(desc.depth - 1);
      }
      copy.src = up.ref.buffer;
      copy.data = UploadLayout(up.ref.offset, row_pitch,
                               std::max<u32>(desc.height >> mip, 1u));
    }
  }
  return true;
}

} // namespace

nri::TextureDataLayoutDesc UploadLayout(u64 offset, u32 row_pitch, u32 rows) {
  return {
      .offset = offset, .rowPitch = row_pitch, .slicePitch = row_pitch * rows};
}

void CopyBufferToTextureLocked(CommandList &cmd, GuestTexture &texture,
                               std::span<const BufferToTextureCopy> copies) {
  cmd.Transition(texture, kStateCopyDestination);
  for (const BufferToTextureCopy &c : copies)
    cmd.UploadTexture(texture.texture, c.dst, c.src, c.data);
  cmd.Transition(texture, kStateShaderRead);
}

GuestTexture *BuildBCMirrorTexture(u32 width, u32 height, u32 format,
                                          const void *block_data,
                                          size_t block_data_size,
                                          u32 row_width_texels) {
  BCMirrorDesc d;
  if (!MakeBCMirrorDesc("BuildBCMirrorTexture", format, width, height, d))
    return nullptr;
  BCSubresourceUpload up{};
  up.data = block_data;
  up.size = block_data_size;
  up.row_width_texels = row_width_texels;
  return BuildBCMirrorCore(d, &up, 1);
}

GuestTexture *BuildBCMirrorTexture2DMips(u32 width, u32 height,
                                                u32 format,
                                                const BCMipLevel *levels,
                                                u32 level_count) {
  if (!levels || level_count == 0)
    return nullptr;
  BCMirrorDesc d;
  if (!MakeBCMirrorDesc("BuildBCMirrorTexture2DMips", format, width, height, d))
    return nullptr;
  d.mip_levels = level_count;
  std::vector<BCSubresourceUpload> ups(level_count);
  for (u32 i = 0; i < level_count; ++i) {
    ups[i].data = levels[i].data;
    ups[i].size = levels[i].size;
    ups[i].row_width_texels = levels[i].row_width_texels;
    ups[i].mip = i;
  }
  return BuildBCMirrorCore(d, ups.data(), level_count);
}

GuestTexture *BuildBCMirrorTextureCube(u32 width, u32 height, u32 format,
                                              const u8 *faces[6],
                                              size_t face_byte_size,
                                              u32 row_width_texels) {
  BCMirrorDesc d;
  if (!MakeBCMirrorDesc("BuildBCMirrorTextureCube", format, width, height, d))
    return nullptr;
  d.dimension = TextureDimension::kCube;
  d.array_size = 6;
  BCSubresourceUpload ups[6]{};
  for (int face = 0; face < 6; ++face) {
    ups[face].data = faces[face];
    ups[face].size = face_byte_size;
    ups[face].row_width_texels = row_width_texels;
    ups[face].layer = static_cast<u32>(face);
  }
  return BuildBCMirrorCore(d, ups, 6);
}

GuestTexture *BuildBCMirrorTextureVolume(
    u32 width, u32 height, u32 depth, u32 format, const void *slice_data,
    size_t slice_data_size, u32 row_width_texels) {
  BCMirrorDesc d;
  if (!MakeBCMirrorDesc("BuildBCMirrorTextureVolume", format, width, height, d))
    return nullptr;
  d.resource_type = ResourceType::VolumeTexture;
  d.dimension = TextureDimension::k3D;
  d.depth = depth;
  BCSubresourceUpload up{};
  up.data = slice_data;
  up.size = slice_data_size;
  up.row_width_texels = row_width_texels;
  return BuildBCMirrorCore(d, &up, 1);
}

void UploadTextureFromMapped(GuestTexture *tex) {
  REX_PROFILE_SCOPE("UploadTextureFromMapped");
  if (!tex || !tex->texture || !tex->mappedMemory)
    return;
  tex->cpuWritten = true;
  Video::DemoteForCPUWrite(tex);
  if (!tex->texture)
    return;
  auto &s = state();
  std::lock_guard lock(s.mutex);
  if (!s.ready)
    return;
  BeginCommandList(s);
  if (!s.command_list_open)
    return;

  // Full-subresource CPU upload replaces any deferred resolve into this
  // texture, so drop the link and a later materialization cannot clobber it.
  DetachSourceSurfaceLocked(s, tex);

  const u32 pitch = ComputeTexturePitch(tex);
  if (!pitch)
    return;
  const u32 slice_pitch = pitch * tex->height;

  // No byte swap: X360 texture texels are not dword-swapped, so this is a
  // plain copy. Per-format channel order is not yet handled.
  ConstantAllocation up =
      UploadGuestBytes(tex->mappedMemory, slice_pitch, 0x200);
  if (!up.memory)
    return;

  // The mapped memory holds slice 0 of the first mip level and layer.
  std::vector<BufferToTextureCopy> copies(1);
  copies[0].dst.depth = 1;
  copies[0].src = up.ref.buffer;
  copies[0].data = UploadLayout(up.ref.offset, pitch, tex->height);

  const nri::TextureDesc &desc =
      NRIInterface::Get().GetTextureDesc(*tex->texture);
  if (desc.mipNum > 1 || desc.layerNum > 1)
    InitializeTargetLocked(s, tex);
  if (tex->fresh && !AppendZeroCopies(desc, pitch, copies))
    return;
  CopyBufferToTextureLocked(*s.command_list, *tex, copies);
}

} // namespace bd::gpu
