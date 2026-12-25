/**
 * @file    gpu/texture_scale.cpp
 * @brief   Host scale of engine textures. Promotion for GPU writes, demotion
 *          for CPU writes, rescale on an output change, and the texture
 *          rebuild they share.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "gpu/device.h"

#include <algorithm>
#include <mutex>
#include <string_view>
#include <utility>
#include <vector>

#include "core/logging.h"
#include "gpu/format.h"
#include "gpu/host_resource_heap.h"
#include "gpu/nri_interface.h"
#include "gpu/surface_registry.h"

namespace bd::gpu {

namespace {

void AttachHostTexture(GuestTexture *tex, NRIPtr<nri::Texture> texture) {
  tex->textureHolder = std::move(texture);
  tex->state = kStateUndefined;
  tex->fresh = true;
  tex->SetTexture(tex->textureHolder.get());
  tex->roleNamed = false;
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
  ParkTextureGPUObjects(bb);
  bb->SetScale(kx, ky);
  bb->SetSize(bb->width, bb->height);
  AttachHostTexture(bb, std::move(texture));
  Video::BindTextureSRV(bb);
}

} // namespace

void Video::ResizeTexture(GuestTexture *tex, u32 width, u32 height) {
  if (!tex || !tex->texture || (tex->width == width && tex->height == height))
    return;
  if (tex->viewDimension != TextureDimension::k2D)
    return;
  tex->width = width;
  tex->height = height;
  RecreateTexture(tex);
}

void Video::ResizeTexture(u32 texture_va, u32 width, u32 height) {
  if (auto *tex = HostResourceHeap::FromGuest<GuestTexture>(texture_va))
    ResizeTexture(tex, width, height);
}

void Video::ForgetPromoted(GuestTexture *tex) {
  auto &s = state();
  std::lock_guard lock(s.promoted_mutex);
  s.promoted.erase(tex);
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
    RecreateTexture(tex);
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
  REXBD_INFO(
              "host scale -> {:.3f}x{:.3f}: {} texture(s), {} surface(s), {} "
              "cpu-written left at the old scale",
              kx, ky, textures, surfaces, cpu_written);
}

void Video::PromoteForGPUWrite(GuestTexture *tex) {
  if (!tex || tex->scaleDecided)
    return;
  tex->scaleDecided = true;
  float kx = 1.0f;
  float ky = 1.0f;
  Output::HostScale(kx, ky);
  const bool depth = IsDepthFormat(tex->format);
  const bool eligible =
      tex->type == ResourceType::Texture && tex->texture &&
      tex->viewDimension == TextureDimension::k2D && tex->mipLevels <= 1 &&
      tex->depth <= 1 && tex->sampleCount == 1 && !tex->scaleExempt &&
      !tex->cpuWritten && tex->scaleX == 1.0f && tex->scaleY == 1.0f &&
      (depth || IsRenderTargetCapable(tex->format));
  if (!eligible)
    return;
  {
    auto &s = state();
    std::lock_guard lock(s.promoted_mutex);
    s.promoted.insert(tex);
  }
  if (kx == 1.0f && ky == 1.0f)
    return;
  tex->SetScale(kx, ky);
  RecreateTexture(tex);
}

void Video::DemoteForCPUWrite(GuestTexture *tex) {
  if (!tex || !tex->texture)
    return;
  if (tex->scaleX == 1.0f && tex->scaleY == 1.0f)
    return;
  tex->SetScale(1.0f, 1.0f);
  ForgetPromoted(tex);
  RecreateTexture(tex);
}

bool BuildHostTexture(GuestTexture *tex, std::string_view tag) {
  tex->SetSize(tex->width, tex->height);
  nri::TextureDesc desc =
      HostTextureDesc(tex->format, tex->hostWidth, tex->hostHeight);
  if (tex->type == ResourceType::RenderTarget)
    desc.usage |= nri::TextureUsageBits::COLOR_ATTACHMENT;
  desc.mipNum = static_cast<nri::Dim_t>(std::max(tex->mipLevels, 1u));
  desc.sampleNum = tex->sampleCount;

  AttachHostTexture(tex, CreateHostTexture(desc, tag));
  return tex->texture != nullptr;
}

void Video::RecreateTexture(GuestTexture *tex) {
  if (!HostDevice())
    return;

  RetireTextureBindings(tex);
  ParkTextureGPUObjects(tex);

  if (!BuildHostTexture(tex, "resized-texture")) {
    REXBD_ERROR("Texture resize to {}x{} failed", tex->width, tex->height);
    return;
  }
  if (!IsDepthFormat(tex->format))
    BindTextureSRV(tex);
}

} // namespace bd::gpu
