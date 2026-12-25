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

#include <mutex>
#include <span>
#include <utility>

#include <rex/platform/perf.h>

#include "core/logging.h"
#include "core/mem.h"
#include "gpu/frame.h"
#include "gpu/host_resource_heap.h"
#include "gpu/nri_interface.h"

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

void DrainResolveLinksLocked(VideoState &s, GuestTexture *tex,
                             bool aliasable_only) {
  MaterializeOutboundLocked(s, tex, aliasable_only);
  DetachSourceSurfaceLocked(s, tex);
  for (GuestTexture *dst : tex->destinationTextures) {
    if (dst && dst->sourceSurface == tex) {
      if (s.ready && !s.shutting_down.load(std::memory_order_acquire) &&
          !dst->pendingDestroy) {
        REXBD_WARN_FIRST(8, "unmaterialized resolve link into {}x{} fmt={} dropped "
                            "(content lost)",
                         dst->width, dst->height, u32(dst->format));
      }
      dst->SetSourceSurface(nullptr);
    }
  }
  tex->destinationTextures.clear();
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
  if (tex->attachmentView) {
    Video::ParkTextureUntilFence(std::move(tex->attachmentView));
  }
  if (tex->companion2D)
    ParkTextureGPUObjects(tex->companion2D.get());
  if (tex->companionCube)
    ParkTextureGPUObjects(tex->companionCube.get());
}

namespace {

void DestroyResource(u32 guest_va, ResourceType type) {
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

} // namespace

void DestroyResources(std::span<const ResourceEntry> entries) {
  REX_PROFILE_SCOPE("DestroyResources");
  for (const ResourceEntry &entry : entries) {
    if (!IsTexture(entry.type))
      continue;
    if (auto *tex = HostResourceHeap::FromGuest<GuestTexture>(entry.guest_va))
      tex->pendingDestroy = true;
  }
  for (const ResourceEntry &entry : entries) {
    state().deferred_destroy.Done(entry.guest_va);
    DestroyResource(entry.guest_va, entry.type);
  }
}

void Video::ParkTextureUntilFence(NRIPtr<nri::Texture> tex) {
  std::lock_guard lock(state().mutex);
  ParkTextureUntilFenceLocked(std::move(tex));
}

void Video::ParkTextureUntilFence(NRIPtr<nri::Descriptor> view) {
  std::lock_guard lock(state().mutex);
  ParkTextureUntilFenceLocked(std::move(view));
}

void Video::ParkTextureUntilFenceLocked(NRIPtr<nri::Texture> tex) {
  if (!tex)
    return;
  auto &s = state();
  if (s.command_list)
    s.command_list->RemoveTarget(tex.get());
  s.texture_graveyard[s.recording_slot()].push_back(std::move(tex));
}

void Video::ParkTextureUntilFenceLocked(NRIPtr<nri::Descriptor> view) {
  if (!view)
    return;
  auto &s = state();
  s.texture_view_graveyard[s.recording_slot()].push_back(std::move(view));
}

void Video::ParkBufferUntilFence(NRIPtr<nri::Buffer> buffer) {
  if (!buffer)
    return;
  auto &s = state();
  std::lock_guard lock(s.mutex);
  s.buffer_graveyard[s.recording_slot()].push_back(std::move(buffer));
}

void RetireTextureBindingsLocked(VideoState &s, GuestTexture *dead) {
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
  DrainResolveLinksLocked(s, tex, /*aliasable_only=*/true);
  s.draw_framebuffer_bound = false;
}

void Video::NotifyTextureDestroyed(GuestTexture *dead) {
  if (!dead)
    return;
  auto &s = state();
  std::lock_guard lock(s.mutex);
  RetireTextureBindingsLocked(s, dead);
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
