/**
 * @file    gpu/graveyard.cpp
 * @brief   Parking a dying guest resource's GPU objects in the per-slot
 *          graveyards, and freeing them once the fence they were parked
 *          behind has been awaited.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "gpu/device.h"

#include <memory>
#include <mutex>

#include <plume_render_interface.h>
#include <rex/platform/perf.h>
#include <rex/memory.h>
#include <rex/kernel/title_runtime.h>


#include "core/logging.h"
#include "gpu/frame.h"
#include "gpu/host_resource_heap.h"
#include "core/mem.h"

namespace bd::gpu {

namespace {

void DetachMirrorsLocked(VideoState &s, GuestTexture *dead) {
  if (s.render_target == dead)
    s.render_target = nullptr;
  if (s.depth_stencil == dead)
    s.depth_stencil = nullptr;
  if (s.last_drawn_rt == dead)
    s.last_drawn_rt = nullptr;
  if (s.fullscreen_chain_head == dead)
    s.fullscreen_chain_head = nullptr;
  if (s.scene_depth == dead)
    s.scene_depth = nullptr;
  if (s.last_resolved_dst == dead)
    s.last_resolved_dst = nullptr;
  for (u32 i = 0; i < 16; ++i) {
    if (s.textures[i] == dead)
      s.BindTextureSlot(i, nullptr);
  }
  if (dead->mappedMemory) {
    bd::mem::SystemFree(dead->mappedMemory);
    dead->mappedMemory = 0;
  }
  s.draw_framebuffer_bound = false;
}

bool DrainResolveLinksLocked(VideoState &s, GuestTexture *tex,
                             bool aliasable_only) {
  const bool recorded = MaterializeOutboundLocked(s, tex, aliasable_only);
  DetachSourceSurfaceLocked(s, tex);
  for (GuestTexture *dst : tex->destinationTextures) {
    if (dst && dst->sourceSurface == tex) {
      if (!dst->pendingDestroy) {
        REXBD_WARN_FIRST(8, "unmaterialized resolve link into {}x{} fmt={} dropped "
                            "(content lost)",
                         dst->width, dst->height, u32(dst->format));
      }
      dst->SetSourceSurface(nullptr);
    }
  }
  tex->destinationTextures.clear();
  return recorded;
}

} // namespace

void ParkTextureGPUObjects(GuestTexture *tex) {
  if (!tex)
    return;
  if (tex->textureHolder) {
    Video::ParkTextureUntilFence(std::move(tex->textureHolder));
  }
  tex->SetTexture(nullptr);
  if (tex->textureView) {
    Video::ParkTextureUntilFence(std::move(tex->textureView));
  }
  if (tex->companion2D)
    ParkTextureGPUObjects(tex->companion2D.get());
  if (tex->companionCube)
    ParkTextureGPUObjects(tex->companionCube.get());
}

void DestroyResourceNow(u32 guest_va, ResourceType type) {
  void *host = bd::mem::at<u8>(guest_va);
  switch (type) {
  case ResourceType::Texture:
  case ResourceType::VolumeTexture:
  case ResourceType::RenderTarget:
  case ResourceType::DepthStencil: {
    auto *tex = static_cast<GuestTexture *>(host);
    Video::ForgetPromoted(tex);
    Video::NotifyTextureDestroyed(tex);
    ParkTextureGPUObjects(tex);
    HostResourceHeap::Free(tex);
    break;
  }
  case ResourceType::VertexBuffer:
  case ResourceType::IndexBuffer: {
    auto *buf = static_cast<GuestBuffer *>(host);
    if (buf->buffer) {
      Video::ScrubBufferBindings(buf->buffer.get());
      Video::ParkBufferUntilFence(std::move(buf->buffer));
    }
    if (buf->ownsMirror && buf->guestMirrorVa) {
      bd::mem::SystemFree(buf->guestMirrorVa);
    }
    HostResourceHeap::Free(buf);
    break;
  }
  // Only Video::DetachTitle destroys these. The engine never releases them.
  case ResourceType::VertexShader:
  case ResourceType::PixelShader:
    HostResourceHeap::Free(static_cast<GuestShader *>(host));
    break;
  case ResourceType::VertexDeclaration:
    HostResourceHeap::Free(static_cast<GuestVertexDeclaration *>(host));
    break;
  default:
    break;
  }
}

void Video::ParkTextureUntilFence(std::unique_ptr<plume::RenderTexture> tex) {
  std::lock_guard lock(state().mutex);
  ParkTextureUntilFenceLocked(std::move(tex));
}

void Video::ParkTextureUntilFence(
    std::unique_ptr<plume::RenderTextureView> view) {
  std::lock_guard lock(state().mutex);
  ParkTextureUntilFenceLocked(std::move(view));
}

void Video::ParkTextureUntilFenceLocked(
    std::unique_ptr<plume::RenderTexture> tex) {
  if (!tex)
    return;
  auto &s = state();
  s.texture_graveyard[Video::RetireSlot("texture")].push_back(std::move(tex));
}

void Video::ParkTextureUntilFenceLocked(
    std::unique_ptr<plume::RenderTextureView> view) {
  if (!view)
    return;
  auto &s = state();
  s.texture_view_graveyard[Video::RetireSlot("texture view")].push_back(
      std::move(view));
}

void Video::ParkBufferUntilFence(std::unique_ptr<plume::RenderBuffer> buffer) {
  if (!buffer)
    return;
  auto &s = state();
  std::lock_guard lock(s.mutex);
  s.buffer_graveyard[Video::RetireSlot("buffer")].push_back(std::move(buffer));
}

std::vector<std::unique_ptr<plume::RenderFramebuffer>>
RemoveTextureFramebuffersLocked(VideoState &s, GuestTexture *dead) {
  std::vector<std::unique_ptr<plume::RenderFramebuffer>> retired;
  if (!dead->framebufferAttached)
    return retired;

  REX_PROFILE_SCOPE("FbCacheInvalidate");
  const plume::RenderTexture *dead_texture = dead->texture;
  for (auto it = s.framebuffer_owners.begin();
       it != s.framebuffer_owners.end();) {
    GuestTexture *owner = *it;
    if (owner == dead) {
      for (auto &entry : owner->framebuffers)
        retired.push_back(std::move(entry.second));
      owner->framebuffers.clear();
    } else if (dead_texture) {
      if (auto entry = owner->framebuffers.extract(dead_texture); !entry.empty())
        retired.push_back(std::move(entry.mapped()));
    }
    if (owner->framebuffers.empty())
      it = s.framebuffer_owners.erase(it);
    else
      ++it;
  }
  return retired;
}

void RetireTextureBindingsLocked(VideoState &s, GuestTexture *dead) {
  auto framebuffers = RemoveTextureFramebuffersLocked(s, dead);
  if (!framebuffers.empty()) {
    auto &graveyard =
        s.framebuffer_graveyard[Video::RetireSlot("framebuffer")];
    for (auto &fb : framebuffers)
      graveyard.push_back(std::move(fb));
  }
  ReleaseTextureSRVLocked(s, dead);
  if (dead->companion2D) {
    ReleaseTextureSRVLocked(s, dead->companion2D.get());
  }
  if (dead->companionCube) {
    ReleaseTextureSRVLocked(s, dead->companionCube.get());
  }
}

void Video::RetireTextureBindings(GuestTexture *tex) {
  if (!tex)
    return;
  auto &s = state();
  std::lock_guard lock(s.mutex);
  RetireTextureBindingsLocked(s, tex);
  tex->pendingGPURead =
      DrainResolveLinksLocked(s, tex, /*aliasable_only=*/true);
  s.draw_framebuffer_bound = false;
}

void Video::NotifyTextureDestroyed(GuestTexture *dead) {
  if (!dead)
    return;
  auto &s = state();
  std::lock_guard lock(s.mutex);
  RetireTextureBindingsLocked(s, dead);
  dead->pendingGPURead =
      DrainResolveLinksLocked(s, dead, /*aliasable_only=*/true);
  DetachMirrorsLocked(s, dead);
}

void Video::ReissueSurface(GuestTexture *surface) {
  if (!surface)
    return;
  auto &s = state();
  std::lock_guard lock(s.mutex);
  DrainResolveLinksLocked(s, surface, /*aliasable_only=*/false);
}

} // namespace bd::gpu
