/**
 * @file    gpu/texture.cpp
 * @brief   GuestTexture's host resource: its description and views, its host
 *          scale, uploads into it, and its retirement.
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "gpu/frame.h"

#include <algorithm>
#include <memory>
#include <mutex>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

#include <rex/math.h>
#include <rex/platform/perf.h>

#include "core/logging.h"
#include "gpu/constant_buffers.h"
#include "gpu/format.h"
#include "gpu/nri_interface.h"
#include "gpu/output.h"
#include "gpu/surface_registry.h"

namespace bd::gpu {

namespace {

// The D3D12 texture data placement alignment.
constexpr u32 kUploadPlacementAlignment = 512;

struct BufferToTextureCopy {
  nri::TextureRegionDesc dst;
  // data.offset starts at the beginning of src.
  nri::Buffer *src = nullptr;
  nri::TextureDataLayoutDesc data;
};

// rows counts block rows for a BCn format.
nri::TextureDataLayoutDesc UploadLayout(u64 offset, u32 row_pitch, u32 rows) {
  return {
      .offset = offset, .rowPitch = row_pitch, .slicePitch = row_pitch * rows};
}

// Leaves the texture readable by shaders. Subresources the copies do not cover
// must have been initialized.
void CopyBufferToTextureLocked(CommandList &cmd, GuestTexture &texture,
                               std::span<const BufferToTextureCopy> copies) {
  cmd.Transition(texture, kStateCopyDestination);
  for (const BufferToTextureCopy &c : copies)
    cmd.UploadTexture(texture.texture, c.dst, c.src, c.data);
  cmd.Transition(texture, kStateShaderRead);
}

// Adds copies of zeros for everything in the texture except slice 0 of the
// first mip level and layer. False when the zeros do not fit an upload.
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

// On failure the old texture stays in use, and the next present tries again.
void RescaleBackBuffer(GuestTexture *bb, float kx, float ky) {
  if (!bb || (bb->scaleX == kx && bb->scaleY == ky))
    return;
  auto texture = CreateHostTexture(
      HostTextureDesc(bb->format, GuestTexture::HostExtent(bb->width, kx),
                      GuestTexture::HostExtent(bb->height, ky)),
      "backbuffer-rt");
  if (!texture)
    return;
  Video::RetireTextureBindings(bb);
  bb->ParkGPUObjects();
  bb->SetScale(kx, ky);
  bb->SetSize(bb->width, bb->height);
  bb->SetTexture(std::move(texture));
  Video::BindTextureSRV(bb);
}

} // namespace

nri::TextureDesc GuestTexture::HostDesc() const {
  nri::TextureDesc desc = HostTextureDesc(format, hostWidth, hostHeight);
  desc.mipNum = static_cast<nri::Dim_t>(std::max(mipLevels, 1u));
  desc.sampleNum = sampleCount;
  if (type == ResourceType::RenderTarget)
    desc.usage |= nri::TextureUsageBits::COLOR_ATTACHMENT;
  if (viewDimension == TextureDimension::k3D) {
    desc.type = nri::TextureType::TEXTURE_3D;
    desc.usage = nri::TextureUsageBits::SHADER_RESOURCE;
    desc.depth = static_cast<nri::Dim_t>(std::max(depth, 1u));
  } else if (viewDimension == TextureDimension::kCube) {
    desc.layerNum = 6;
  }
  return desc;
}

Attachment GuestTexture::Target() {
  if (!texture)
    return {};
  const bool is_depth = IsDepthFormat(format);
  if (!attachmentView) {
    // The view of a volume covers all of it on Vulkan and cannot be drawn to.
    if (viewDimension == TextureDimension::k3D)
      return {};
    const nri::TextureUsageBits usage =
        is_depth ? nri::TextureUsageBits::DEPTH_STENCIL_ATTACHMENT
                 : nri::TextureUsageBits::COLOR_ATTACHMENT;
    if (!(NRIInterface::Get().GetTextureDesc(*texture).usage & usage))
      return {};
    attachmentView = CreateHostTextureView(
        {.texture = texture,
         .type = is_depth ? nri::TextureView::DEPTH_STENCIL_ATTACHMENT
                          : nri::TextureView::COLOR_ATTACHMENT,
         .format = format,
         .mipNum = 1,
         .layerNum = 1},
        "target");
    if (!attachmentView)
      return {};
  }
  return {texture, attachmentView.get(), &state, HasStencil(format)};
}

std::unique_ptr<GuestTexture>
GuestTexture::CreateMirror(const UploadedTextureDesc &desc,
                           std::span<const TextureLevel> levels) {
  auto &s = bd::gpu::state();
  std::lock_guard lock(s.mutex);
  if (!s.ready || !BeginCommandList(s))
    return nullptr;
  return CreateUploadedLocked(s, desc, levels, "mirror");
}

std::unique_ptr<GuestTexture>
GuestTexture::CreateUploadedLocked(VideoState &s, const UploadedTextureDesc &d,
                                   std::span<const TextureLevel> levels,
                                   const char *tag) {
  auto t = std::make_unique<GuestTexture>(
      d.dimension == TextureDimension::k3D ? ResourceType::VolumeTexture
                                           : ResourceType::Texture);
  t->SetSize(d.width, d.height);
  t->depth = d.depth;
  t->mipLevels = d.mip_levels;
  t->format = ConvertTextureFormat(d.format);
  t->SetViewDimension(d.dimension);
  if (t->format == nri::Format::UNKNOWN) {
    REXBD_WARN("{} texture: unsupported format 0x{:X}", tag, u32(d.format));
    return nullptr;
  }

  nri::TextureDesc desc = t->HostDesc();
  desc.usage = nri::TextureUsageBits::SHADER_RESOURCE;
  if (!t->SetTexture(CreateHostTexture(desc, tag)))
    return nullptr;

  const u32 block_height = nri::nriGetFormatProps(t->format)->blockHeight;
  std::vector<BufferToTextureCopy> copies(levels.size());
  for (size_t i = 0; i < levels.size(); ++i) {
    const TextureLevel &level = levels[i];
    const ConstantAllocation up =
        UploadHostBytes(level.data, static_cast<u32>(level.size),
                        kUploadPlacementAlignment);
    if (!up.memory) {
      REXBD_ERROR("{} texture: upload of level {} ({} bytes) failed", tag, i,
                  level.size);
      return nullptr;
    }
    const u32 mip_height = std::max(t->hostHeight >> level.mip, 1u);
    const u32 rows = (mip_height + block_height - 1) / block_height;
    copies[i].dst.mipOffset = static_cast<nri::Dim_t>(level.mip);
    copies[i].dst.layerOffset = static_cast<nri::Dim_t>(level.layer);
    copies[i].src = up.ref.buffer;
    copies[i].data = UploadLayout(up.ref.offset, level.row_pitch, rows);
  }

  if (BindTextureSRVLocked(s, t.get()) == kInvalidDescriptorIndex) {
    REXBD_ERROR("{} texture: no descriptor", tag);
    return nullptr;
  }
  CopyBufferToTextureLocked(*s.command_list, *t, copies);
  return t;
}

u32 GuestTexture::LockPitch() const {
  // X360 texture pitch alignment is 0x100. The stride of UNKNOWN is 0, which
  // the callers treat as "skip this texture".
  constexpr u32 kPitchAlignment = 0x100u;
  return rex::RoundUpPow2(width * FormatStride(format), kPitchAlignment);
}

void GuestTexture::UploadMapped() {
  REX_PROFILE_SCOPE("UploadTextureFromMapped");
  if (!texture || !mappedMemory)
    return;
  cpuWritten = true;
  DemoteForCPUWrite();
  if (!texture)
    return;
  auto &s = bd::gpu::state();
  std::lock_guard lock(s.mutex);
  if (!s.ready || !BeginCommandList(s))
    return;

  // Full-subresource CPU upload replaces any deferred resolve into this
  // texture, so drop the link and a later materialization cannot clobber it.
  DetachSourceSurfaceLocked(s, this);

  const u32 pitch = LockPitch();
  if (!pitch)
    return;

  // No byte swap: X360 texture texels are not dword-swapped, so this is a
  // plain copy. Per-format channel order is not yet handled.
  const ConstantAllocation up =
      UploadGuestBytes(mappedMemory, pitch * height, kUploadPlacementAlignment);
  if (!up.memory)
    return;

  // The mapped memory holds slice 0 of the first mip level and layer.
  std::vector<BufferToTextureCopy> copies(1);
  copies[0].dst.depth = 1;
  copies[0].src = up.ref.buffer;
  copies[0].data = UploadLayout(up.ref.offset, pitch, height);

  const nri::TextureDesc &desc = NRIInterface::Get().GetTextureDesc(*texture);
  if (desc.mipNum > 1 || desc.layerNum > 1)
    InitializeTargetLocked(s, this);
  if (fresh && !AppendZeroCopies(desc, pitch, copies))
    return;
  CopyBufferToTextureLocked(*s.command_list, *this, copies);
}

std::unique_ptr<GuestTexture>
GuestTexture::CreateScratchLocked(u32 width, u32 height, nri::Format format,
                                  std::string_view tag) {
  auto t = std::make_unique<GuestTexture>(ResourceType::RenderTarget);
  t->SetSize(width, height);
  t->format = format;
  t->SetViewDimension(TextureDimension::k2D);
  if (!t->SetTexture(CreateHostTexture(t->HostDesc(), tag)))
    return nullptr;
  if (BindTextureSRVLocked(bd::gpu::state(), t.get()) ==
      kInvalidDescriptorIndex)
    return nullptr;
  return t;
}

void GuestTexture::RetireLocked(std::unique_ptr<GuestTexture> &t) {
  if (!t)
    return;
  RetireTextureBindingsLocked(bd::gpu::state(), t.get());
  t->ParkGPUObjectsLocked();
  t.reset();
}

void GuestTexture::ParkGPUObjectsLocked() {
  Video::ParkTextureUntilFenceLocked(std::move(textureHolder));
  SetTexture(nullptr);
  Video::ParkTextureUntilFenceLocked(std::move(textureView));
  Video::ParkTextureUntilFenceLocked(std::move(attachmentView));
  if (companion2D)
    companion2D->ParkGPUObjectsLocked();
  if (companionCube)
    companionCube->ParkGPUObjectsLocked();
}

void GuestTexture::ParkGPUObjects() {
  std::lock_guard lock(bd::gpu::state().mutex);
  ParkGPUObjectsLocked();
}

void GuestTexture::Recreate() {
  if (!Video::HostDevice())
    return;

  Video::RetireTextureBindings(this);
  ParkGPUObjects();

  SetSize(width, height);
  if (!SetTexture(CreateHostTexture(HostDesc(), "resized-texture"))) {
    REXBD_ERROR("Texture resize to {}x{} failed", width, height);
    return;
  }
  if (!IsDepthFormat(format))
    Video::BindTextureSRV(this);
}

void GuestTexture::Resize(u32 w, u32 h) {
  if (!texture || (width == w && height == h) ||
      viewDimension != TextureDimension::k2D)
    return;
  width = w;
  height = h;
  Recreate();
}

void GuestTexture::PromoteForGPUWrite() {
  if (scaleDecided)
    return;
  scaleDecided = true;
  float kx = 1.0f;
  float ky = 1.0f;
  Output::HostScale(kx, ky);
  const bool eligible =
      type == ResourceType::Texture && texture &&
      viewDimension == TextureDimension::k2D && mipLevels <= 1 && depth <= 1 &&
      sampleCount == 1 && !scaleExempt && !cpuWritten && scaleX == 1.0f &&
      scaleY == 1.0f &&
      (IsDepthFormat(format) || IsRenderTargetCapable(format));
  if (!eligible)
    return;
  {
    auto &s = bd::gpu::state();
    std::lock_guard lock(s.promoted_mutex);
    s.promoted.insert(this);
  }
  if (kx == 1.0f && ky == 1.0f)
    return;
  SetScale(kx, ky);
  Recreate();
}

void GuestTexture::DemoteForCPUWrite() {
  if (!texture || (scaleX == 1.0f && scaleY == 1.0f))
    return;
  SetScale(1.0f, 1.0f);
  ForgetPromoted();
  Recreate();
}

void GuestTexture::ForgetPromoted() {
  auto &s = bd::gpu::state();
  std::lock_guard lock(s.promoted_mutex);
  s.promoted.erase(this);
}

void Video::ApplyHostScaleChange() {
  static u32 applied = ~0u;
  const u32 generation = Output::Generation();
  float kx = 1.0f;
  float ky = 1.0f;
  Output::HostScale(kx, ky);

  auto &s = state();
  RescaleBackBuffer(s.back_buffer_surface, kx, ky);
  if (generation == applied)
    return;
  applied = generation;

  std::vector<GuestTexture *> promoted;
  {
    std::lock_guard lock(s.promoted_mutex);
    promoted.assign(s.promoted.begin(), s.promoted.end());
  }
  u32 textures = 0;
  u32 cpu_written = 0;
  for (GuestTexture *tex : promoted) {
    if (!tex->texture || tex->scaleExempt || tex->registered ||
        (tex->scaleX == kx && tex->scaleY == ky))
      continue;
    if (tex->cpuWritten) {
      ++cpu_written;
      continue;
    }
    tex->SetScale(kx, ky);
    tex->Recreate();
    // A reflection texture is seeded opaque when created, since it can be
    // sampled before it is ever rendered.
    if (tex->reflection && !IsDepthFormat(tex->format))
      ClearTexture(tex, kOpaqueBlackArgb);
    ++textures;
  }
  const u32 surfaces = SurfaceRegistry::Rescale(kx, ky);

  {
    std::lock_guard lock(s.mutex);
    s.draw_framebuffer_bound = false;
    s.dirtyStates.viewport = true;
  }
  REXBD_INFO("host scale -> {:.3f}x{:.3f}: {} texture(s), {} surface(s), {} "
             "cpu-written left at the old scale",
             kx, ky, textures, surfaces, cpu_written);
}

} // namespace bd::gpu
