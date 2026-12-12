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

#include <mutex>
#include <vector>

#include <plume_render_interface.h>

#include "core/logging.h"
#include "gpu/format.h"
#include "gpu/host_resource_heap.h"
#include "gpu/surface_registry.h"

namespace bd::gpu {

void Video::ResizeTexture(GuestTexture *tex, u32 width, u32 height) {
  if (!tex || !tex->texture || (tex->width == width && tex->height == height))
    return;
  if (tex->viewDimension != plume::RenderTextureViewDimension::TEXTURE_2D)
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
  if (generation == applied)
    return;
  applied = generation;

  float kx = 1.0f;
  float ky = 1.0f;
  Output::HostScale(kx, ky);

  auto &s = state();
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
      tex->viewDimension == plume::RenderTextureViewDimension::TEXTURE_2D &&
      tex->mipLevels <= 1 && tex->depth <= 1 &&
      tex->sampleCount == plume::RenderSampleCount::COUNT_1 &&
      !tex->scaleExempt && !tex->cpuWritten && tex->scaleX == 1.0f &&
      tex->scaleY == 1.0f && (depth || IsRenderTargetCapable(tex->format));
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

void Video::RecreateTexture(GuestTexture *tex) {
  const u32 width = tex->width;
  const u32 height = tex->height;
  auto *device = HostDevice();
  if (!device)
    return;

  RetireTextureBindings(tex);
  ParkTextureGPUObjects(tex);

  const bool is_depth = IsDepthFormat(tex->format);
  plume::RenderTextureFlags flags = plume::RenderTextureFlag::NONE;
  if (is_depth) {
    flags = plume::RenderTextureFlag::DEPTH_TARGET;
  } else if (IsRenderTargetCapable(tex->format)) {
    flags = plume::RenderTextureFlag::RENDER_TARGET;
  }
  plume::RenderTextureDesc desc = plume::RenderTextureDesc::Texture2D(
      GuestTexture::HostExtent(width, tex->scaleX),
      GuestTexture::HostExtent(height, tex->scaleY),
      tex->mipLevels ? tex->mipLevels : 1, tex->format, flags);
  desc.multisampling.sampleCount = tex->sampleCount;

  tex->textureHolder = CreateHostTexture(device, desc, "resized-texture");
  tex->SetTexture(tex->textureHolder.get());
  tex->roleNamed = false;
  if (!tex->texture) {
    REXBD_ERROR("Texture resize to {}x{} failed", width, height);
    return;
  }
  tex->SetSize(width, height);
  tex->SetLayout(plume::RenderTextureLayout::UNKNOWN);
  tex->framebufferAttached = false;
  if (!is_depth)
    BindTextureSRV(tex);
}

} // namespace bd::gpu
