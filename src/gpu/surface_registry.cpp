/**
 * @file    gpu/surface_registry.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "gpu/surface_registry.h"

#include <format>
#include <functional>
#include <mutex>
#include <unordered_map>
#include <vector>

#include <rex/hash.h>
#include <rex/platform/perf.h>
#include <rex/types.h>

#include "core/logging.h"
#include "gpu/d3d.h"
#include "gpu/device.h"
#include "gpu/format.h"
#include "gpu/host_resource_heap.h"
#include "gpu/nri_interface.h"
#include "gpu/output.h"
#include "gpu/resources.h"

namespace bd::gpu {

namespace {

constexpr u64 kIdleFramesBeforeRetire = 900;

struct PendingExemption {
  bool set = false;
  u32 width = 0;
  u32 height = 0;
};
thread_local PendingExemption t_exempt_next;
thread_local u8 t_pool = 0;

struct Key {
  u64 shape = 0;
  u64 host = 0;
  bool operator==(const Key &o) const {
    return shape == o.shape && host == o.host;
  }
};

struct KeyHash {
  size_t operator()(const Key &k) const {
    return rex::hash_combine(0, k.shape, k.host);
  }
};

Key MakeKey(u32 width, u32 height, u32 format, u32 sample_count,
            bool is_depth, bool exempt, u8 pool, u32 host_width,
            u32 host_height) {
  return {(u64(width & 0xFFFF)) | (u64(height & 0xFFFF) << 16) |
              (u64(format & 0xFF) << 32) |
              (u64(sample_count & 0xF) << 40) |
              (u64(is_depth ? 1u : 0u) << 44) |
              (u64(exempt ? 1u : 0u) << 45) | (u64(pool) << 46),
          (u64(host_width) << 32) | host_height};
}

struct Entry {
  GuestTexture *surface = nullptr;
  u64 last_frame = 0;
};

struct Registry {
  std::mutex mutex;
  std::unordered_map<Key, std::vector<Entry>, KeyHash> surfaces;
  u64 frame = 0;
};

Registry &registry() {
  static Registry r;
  return r;
}

bool Held(const GuestTexture *surface) {
  return u32(surface->x360.as_surface.resource.ReferenceCount) != 0;
}

GuestTexture *CreateSurface(u32 width, u32 height, u32 guest_format,
                            nri::Format format, u32 sample_count,
                            float scale_x, float scale_y, bool exempt,
                            u8 pool) {
  const bool is_depth = IsDepthFormat(format);
  auto *surface = HostResourceHeap::Alloc<GuestTexture>(
      is_depth ? ResourceType::DepthStencil : ResourceType::RenderTarget);
  if (!surface) {
    REXBD_ERROR("CreateSurface: host resource heap exhausted");
    return nullptr;
  }
  InitResourceHeader(surface->x360.as_surface.resource,
                     D3DResourceType::kSurface);

  surface->SetScale(scale_x, scale_y);
  surface->scaleExempt = exempt;
  surface->surfacePool = pool;
  surface->SetSize(width, height);
  surface->format = format;
  surface->guestFormat = guest_format;
  surface->SetViewDimension(TextureDimension::k2D);
  surface->SetSampleCount(static_cast<nri::Sample_t>(sample_count));

  nri::TextureDesc desc =
      HostTextureDesc(format, surface->hostWidth, surface->hostHeight);
  if (!is_depth)
    desc.usage |= nri::TextureUsageBits::COLOR_ATTACHMENT;
  desc.sampleNum = surface->sampleCount;

  if (Video::HostDevice()) {
    surface->textureHolder = CreateHostTexture(
        desc, std::format("surface {}x{} x{} {}", surface->hostWidth,
                          surface->hostHeight, sample_count,
                          is_depth ? "depth" : "color"));
    surface->SetTexture(surface->textureHolder.get());
    if (surface->texture && !is_depth)
      Video::BindTextureSRV(surface);
  } else {
    REXBD_ERROR("CreateSurface fired before Video host device exists");
  }
  surface->registered = true;
  return surface;
}

// Same GuestTexture, new host resource at the new scale. Contents are dropped.
void RecreateSurface(GuestTexture *surface, float scale_x, float scale_y) {
  surface->SetScale(scale_x, scale_y);
  Video::RecreateTexture(surface);
  if (!surface->texture) {
    REXBD_ERROR("surface rescale failed for {:08X}",
                 HostResourceHeap::ToGuest(surface));
    return;
  }
}

Key KeyOf(const GuestTexture *surface) {
  return MakeKey(surface->width, surface->height,
                 static_cast<u32>(surface->format),
                 static_cast<u32>(surface->sampleCount),
                 IsDepthFormat(surface->format), surface->scaleExempt,
                 surface->surfacePool, surface->hostWidth, surface->hostHeight);
}

void ResetIssuedSurface(GuestTexture *surface, u32 guest_format,
                        bool is_depth) {
  InitResourceHeader(surface->x360.as_surface.resource,
                     D3DResourceType::kSurface);
  Video::ReissueSurface(surface);
  surface->resolveExpScale = 1.0f;
  surface->resolveLevel = 0;
  surface->resolveFace = 0;
  surface->pendingDestroy = false;
  surface->pendingGPURead = false;
  surface->reflection = false;
  surface->fresh = true;
  GuestTexture::MarkStateChanged();
  surface->guestFormat = guest_format;
  if (surface->texture && !is_depth)
    Video::BindTextureSRV(surface);
}

void DestroySurfaces(const std::vector<GuestTexture *> &surfaces) {
  for (GuestTexture *surface : surfaces) {
    surface->registered = false;
    Video::NotifyTextureDestroyed(surface);
    ParkTextureGPUObjects(surface);
    HostResourceHeap::Free(surface);
  }
}

} // namespace

Attachment GuestTexture::Target() {
  if (!texture)
    return {};
  const bool depth = IsDepthFormat(format);
  if (!attachmentView) {
    // The view of a volume covers all of it on Vulkan and cannot be drawn to.
    if (viewDimension == TextureDimension::k3D)
      return {};
    const nri::TextureUsageBits usage =
        depth ? nri::TextureUsageBits::DEPTH_STENCIL_ATTACHMENT
              : nri::TextureUsageBits::COLOR_ATTACHMENT;
    if (!(NRIInterface::Get().GetTextureDesc(*texture).usage & usage))
      return {};
    attachmentView = CreateHostTextureView(
        {.texture = texture,
         .type = depth ? nri::TextureView::DEPTH_STENCIL_ATTACHMENT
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

GuestTexture *SurfaceRegistry::Get(u32 width, u32 height, u32 guest_format,
                                   u32 sample_count) {
  const nri::Format format = ConvertGuestFormat(guest_format);
  const bool is_depth = IsDepthFormat(format);
  float scale_x = 1.0f;
  float scale_y = 1.0f;
  const bool exempt = TakeExemption(width, height);
  if (!exempt)
    Output::HostScale(scale_x, scale_y);
  const Key key = MakeKey(width, height, static_cast<u32>(format),
                          sample_count, is_depth, exempt, t_pool,
                          GuestTexture::HostExtent(width, scale_x),
                          GuestTexture::HostExtent(height, scale_y));
  Registry &r = registry();
  GuestTexture *surface = nullptr;
  {
    std::lock_guard<std::mutex> lock(r.mutex);
    std::vector<Entry> &entries = r.surfaces[key];
    for (Entry &entry : entries) {
      if (Held(entry.surface))
        continue;
      entry.last_frame = r.frame;
      surface = entry.surface;
      break;
    }
    if (!surface) {
      surface = CreateSurface(width, height, guest_format, format,
                              sample_count, scale_x, scale_y, exempt, t_pool);
      if (!surface) {
        if (entries.empty())
          r.surfaces.erase(key);
        return nullptr;
      }
      entries.push_back({surface, r.frame});
      return surface;
    }
  }
  ResetIssuedSurface(surface, guest_format, is_depth);
  return surface;
}

void SurfaceRegistry::ExemptNext(u32 width, u32 height) {
  t_exempt_next = {true, width, height};
}

void SurfaceRegistry::SetPool(u8 pool) { t_pool = pool; }

bool SurfaceRegistry::TakeExemption(u32 width, u32 height) {
  const PendingExemption pending = t_exempt_next;
  t_exempt_next = {};
  return pending.set && pending.width == width && pending.height == height;
}

u32 SurfaceRegistry::Rescale(float kx, float ky) {
  Registry &r = registry();
  std::vector<GuestTexture *> idle;
  u32 recreated = 0;
  {
    std::lock_guard<std::mutex> lock(r.mutex);
    std::vector<Entry> held;
    for (auto it = r.surfaces.begin(); it != r.surfaces.end();) {
      std::vector<Entry> &entries = it->second;
      for (auto e = entries.begin(); e != entries.end();) {
        GuestTexture *surface = e->surface;
        if (surface->scaleExempt ||
            (surface->scaleX == kx && surface->scaleY == ky)) {
          ++e;
          continue;
        }
        if (Held(surface))
          held.push_back(*e);
        else
          idle.push_back(surface);
        e = entries.erase(e);
      }
      if (entries.empty())
        it = r.surfaces.erase(it);
      else
        ++it;
    }
    for (const Entry &entry : held) {
      RecreateSurface(entry.surface, kx, ky);
      r.surfaces[KeyOf(entry.surface)].push_back(entry);
      ++recreated;
    }
  }
  for (GuestTexture *surface : idle) {
    surface->registered = false;
    Video::QueueResourceDestroy(HostResourceHeap::ToGuest(surface),
                                surface->type);
  }
  return recreated + static_cast<u32>(idle.size());
}

void SurfaceRegistry::Tick() {
  const nri::Sample_t msaa = Video::CvarMSAASampleCount();
  Registry &r = registry();
  std::vector<GuestTexture *> retired;
  {
    std::lock_guard<std::mutex> lock(r.mutex);
    const u64 frame = ++r.frame;
    for (auto it = r.surfaces.begin(); it != r.surfaces.end();) {
      std::vector<Entry> &entries = it->second;
      for (auto e = entries.begin(); e != entries.end();) {
        const nri::Sample_t samples = e->surface->sampleCount;
        const bool replaced = samples != 1 && samples != msaa;
        const u64 idle_limit = replaced ? kNumFrames : kIdleFramesBeforeRetire;
        if (Held(e->surface) || frame - e->last_frame <= idle_limit) {
          ++e;
          continue;
        }
        retired.push_back(e->surface);
        e = entries.erase(e);
      }
      if (entries.empty())
        it = r.surfaces.erase(it);
      else
        ++it;
    }
  }
  if (retired.empty())
    return;
  REX_PROFILE_SCOPE("SurfaceRegistryRetire");
  DestroySurfaces(retired);
}

void SurfaceRegistry::Clear() {
  Registry &r = registry();
  std::vector<GuestTexture *> surfaces;
  {
    std::lock_guard<std::mutex> lock(r.mutex);
    for (const auto &[key, entries] : r.surfaces) {
      for (const Entry &entry : entries)
        surfaces.push_back(entry.surface);
    }
    r.surfaces.clear();
  }
  DestroySurfaces(surfaces);
}

} // namespace bd::gpu
