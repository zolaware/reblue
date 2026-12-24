/**
 * @file    gpu/texture_upload.cpp
 * @brief   The host mirror texture factory, and mapped-memory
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

// Adds copies of zeros for everything in the texture except slice 0 of the first
// mip level and layer. False when the zeros do not fit an upload.
bool AppendZeroCopies(const nri::TextureDesc &desc, u32 row_pitch,
                      std::vector<BufferToTextureCopy> &copies) {
  if (desc.mipNum == 1 && desc.layerNum == 1 && desc.depth == 1)
    return true;
  const std::vector<u8> zeros(size_t(row_pitch) * desc.height * desc.depth, 0u);
  const ConstantAllocation up =
      UploadHostBytes(zeros.data(), static_cast<u32>(zeros.size()),
                      kUploadPlacementAlignment);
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

std::unique_ptr<GuestTexture>
CreateMirrorTexture(const MirrorTextureDesc &d,
                    std::span<const TextureLevel> levels) {
  nri::Format format;
  if (!BCFormatFromGuestByte(d.format, format)) {
    REXBD_WARN("CreateMirrorTexture: unsupported format 0x{:X}", d.format);
    return nullptr;
  }
  auto &s = state();
  std::lock_guard lock(s.mutex);
  if (!s.ready || !BeginCommandList(s))
    return nullptr;

  const bool volume = d.dimension == TextureDimension::k3D;
  auto t = std::make_unique<GuestTexture>(volume ? ResourceType::VolumeTexture
                                                 : ResourceType::Texture);
  t->SetSize(d.width, d.height);
  t->depth = d.depth;
  t->mipLevels = d.mip_levels;
  t->format = format;
  t->SetViewDimension(d.dimension);

  nri::TextureDesc desc{};
  desc.type =
      volume ? nri::TextureType::TEXTURE_3D : nri::TextureType::TEXTURE_2D;
  desc.usage = nri::TextureUsageBits::SHADER_RESOURCE;
  desc.format = format;
  desc.width = static_cast<nri::Dim_t>(t->hostWidth);
  desc.height = static_cast<nri::Dim_t>(t->hostHeight);
  desc.depth = static_cast<nri::Dim_t>(std::max(d.depth, 1u));
  desc.mipNum = static_cast<nri::Dim_t>(d.mip_levels);
  desc.layerNum = static_cast<nri::Dim_t>(
      d.dimension == TextureDimension::kCube ? 6 : 1);
  desc.sampleNum = 1;
  t->textureHolder = CreateHostTexture(desc, "mirror");
  t->SetTexture(t->textureHolder.get());
  if (!t->texture)
    return nullptr;

  const nri::FormatProps &props = *nri::nriGetFormatProps(format);
  std::vector<BufferToTextureCopy> copies(levels.size());
  for (size_t i = 0; i < levels.size(); ++i) {
    const TextureLevel &level = levels[i];
    const ConstantAllocation up =
        UploadHostBytes(level.data, static_cast<u32>(level.size),
                        kUploadPlacementAlignment);
    if (!up.memory) {
      REXBD_ERROR("CreateMirrorTexture: upload of level {} ({} bytes) failed",
                  i, level.size);
      return nullptr;
    }
    const u32 mip_height = std::max(t->hostHeight >> level.mip, 1u);
    const u32 rows = (mip_height + props.blockHeight - 1) / props.blockHeight;
    copies[i].dst.mipOffset = static_cast<nri::Dim_t>(level.mip);
    copies[i].dst.layerOffset = static_cast<nri::Dim_t>(level.layer);
    copies[i].src = up.ref.buffer;
    copies[i].data = UploadLayout(up.ref.offset, level.row_pitch, rows);
  }

  if (BindTextureSRVLocked(s, t.get()) == kInvalidDescriptorIndex) {
    REXBD_ERROR("CreateMirrorTexture: no descriptor");
    return nullptr;
  }
  CopyBufferToTextureLocked(*s.command_list, *t, copies);
  return t;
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
  if (!s.ready || !BeginCommandList(s))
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
  ConstantAllocation up = UploadGuestBytes(tex->mappedMemory, slice_pitch,
                                           kUploadPlacementAlignment);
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
