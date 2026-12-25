/**
 * @file    gpu/hooks/resource.cpp
 * @brief   Guest hooks that create, describe, lock and release D3D resources.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include <algorithm>
#include <format>

#include <rex/memory.h>
#include <rex/ppc/hook.h>
#include <rex/types.h>

#include "core/logging.h"
#include "core/mem.h"
#include "gpu/d3d.h"
#include "gpu/device.h"
#include "gpu/format.h"
#include "gpu/host_heap.h"
#include "gpu/native_texture_mirror.h"
#include "gpu/nri_interface.h"
#include "gpu/output.h"
#include "gpu/physical_buffers.h"
#include "gpu/surface_registry.h"

namespace {

constexpr double kTargetAlignment = 8.0;

bool IsFullFrameScene(u32 width, u32 height) {
  const double scale = bd::gpu::SceneRenderScale();
  return width + kTargetAlignment >= bd::gpu::kDesignCanvasWidth * scale &&
         height + kTargetAlignment >= bd::gpu::kDesignCanvasHeight * scale;
}

bd::gpu::GuestTexture *D3DDevice_CreateSurface_hook(u32 width, u32 height,
                                                    u32 format,
                                                    u32 multi_sample,
                                                    u32 params_va) {
  const nri::Sample_t msaa_count =
      (multi_sample != 0 && IsFullFrameScene(width, height) &&
       bd::gpu::Video::CvarMSAASampleCount() != 1)
          ? bd::gpu::Video::CvarMSAASampleCount()
          : 1;

  return bd::gpu::SurfaceRegistry::Get(width, height, format,
                                       static_cast<u32>(msaa_count));
}

// D3DDevice_CreateTexture is __stdcall and returns D3DBaseTexture*:
//   (DWORD Width, DWORD Height, DWORD Depth, DWORD Levels, DWORD Usage,
//    D3DFORMAT Format, D3DPOOL UnusedPool, D3DRESOURCETYPE D3DType).
bd::gpu::GuestTexture *D3DDevice_CreateTexture_hook(u32 width, u32 height,
                                                    u32 depth, u32 levels,
                                                    u32 /*usage*/, u32 format,
                                                    u32 /*pool*/,
                                                    u32 d3d_type) {
  // d3d_type: 0x11=D3DRTYPE_VOLUMETEXTURE -> 3D, 0x12=D3DRTYPE_CUBETEXTURE ->
  // cube (Texture type, 2D dimension + 6 layers), else plain 2D.
  const bool exempt = bd::gpu::SurfaceRegistry::TakeExemption(width, height);
  const bool is_volume = (d3d_type == bd::gpu::kGetTypeVolumeTexture);
  const bool is_cube = (d3d_type == bd::gpu::kGetTypeCubeTexture);
  const auto rtype = is_volume ? bd::gpu::ResourceType::VolumeTexture
                               : bd::gpu::ResourceType::Texture;
  const auto view_dimension =
      is_volume ? bd::gpu::TextureDimension::k3D
      : is_cube ? bd::gpu::TextureDimension::kCube
                : bd::gpu::TextureDimension::k2D;
  auto *texture =
      bd::gpu::HostResourceHeap::Alloc<bd::gpu::GuestTexture>(rtype);
  if (!texture) {
    REXBD_ERROR("CreateTexture: host resource heap exhausted");
    return nullptr;
  }

  bd::gpu::InitResourceHeader(texture->x360.as_texture.resource,
                              bd::gpu::D3DResourceType::kTexture);

  const nri::Format host_format = bd::gpu::ConvertGuestFormat(format);
  const bool is_depth = bd::gpu::IsDepthFormat(host_format);
  texture->SetSize(width, height);
  texture->scaleExempt = exempt;
  texture->depth = depth;
  texture->mipLevels = levels;
  texture->format = host_format;
  texture->guestFormat = format;
  texture->SetViewDimension(view_dimension);

  if (bd::gpu::Video::HostDevice()) {
    const bool created = texture->SetTexture(bd::gpu::CreateHostTexture(
        texture->HostDesc(), std::format("texture {}x{}", texture->hostWidth,
                                         texture->hostHeight)));
    // Without a descriptorIndex the copy_color path in Present can't sample an
    // RT and falls back to clear-only (black). A depth texture gets its
    // descriptor from the first resolve that samples it.
    if (created && (is_volume || !is_depth))
      bd::gpu::Video::BindTextureSRV(texture);
  } else {
    REXBD_ERROR("CreateTexture fired before Video host device exists");
  }
  return texture;
}

bd::gpu::GuestBuffer *CreateMirroredBuffer(bd::gpu::ResourceType type,
                                           const char *name, u32 length) {
  auto *b = bd::gpu::HostResourceHeap::Alloc<bd::gpu::GuestBuffer>(type);
  if (!b) {
    REXBD_ERROR("{}: host resource heap exhausted", name);
    return nullptr;
  }
  b->guestMirrorVa = bd::mem::SystemAlloc(length, 0x20);
  if (!b->guestMirrorVa) {
    REXBD_ERROR("{}: mirror alloc failed ({} bytes)", name, length);
    bd::gpu::HostResourceHeap::Free(b);
    return nullptr;
  }
  b->ownsMirror = true;
  bd::mem::Zero(b->guestMirrorVa, length);
  b->dataSize = length;
  bd::gpu::InitResourceHeader(b->x360.resource,
                              type == bd::gpu::ResourceType::IndexBuffer
                                  ? bd::gpu::D3DResourceType::kIndexBuffer
                                  : bd::gpu::D3DResourceType::kVertexBuffer);
  b->x360.FetchLo = b->guestMirrorVa;
  b->x360.FetchHi = length;
  return b;
}

u32 LockBufferMirror(u32 buffer, u32 offset_to_lock,
                     bd::gpu::ResourceType type) {
  // The mirror reflection plane fetch (mcl_mirror_FetchReflectionPlaneTri)
  // locks an engine-owned struct and reads the result without a null check.
  auto *b = bd::gpu::PhysicalBuffers::Get().Resolve(buffer, type);
  if (!b || !b->guestMirrorVa)
    return 0;
  return b->guestMirrorVa + offset_to_lock;
}

// CreateVertexBuffer / CreateIndexBuffer. A guest-visible scratch mirror is
// allocated up-front so Lock returns stable memory and repeated Locks reuse it.
bd::gpu::GuestBuffer *D3DDevice_CreateVertexBuffer_hook(u32 length,
                                                        u32 /*usage*/,
                                                        u32 /*fvf*/,
                                                        u32 /*pool*/) {
  return CreateMirroredBuffer(bd::gpu::ResourceType::VertexBuffer,
                              "CreateVertexBuffer", length);
}

bd::gpu::GuestBuffer *D3DDevice_CreateIndexBuffer_hook(u32 length,
                                                       u32 /*usage*/,
                                                       u32 format,
                                                       u32 /*pool*/) {
  auto *b = CreateMirroredBuffer(bd::gpu::ResourceType::IndexBuffer,
                                 "CreateIndexBuffer", length);
  if (!b)
    return nullptr;
  // The engine also creates "untyped" IBs with format=0 (D3DFMT_UNKNOWN), which
  // draw as 16-bit.
  b->indexType = format == u32(bd::gpu::D3DIndexFormat::kIndex32)
                     ? nri::IndexType::UINT32
                     : nri::IndexType::UINT16;
  return b;
}

u32 D3DVertexBuffer_Lock_hook(u32 buffer, u32 offset_to_lock, u32 size_to_lock,
                              u32 flags) {
  return LockBufferMirror(buffer, offset_to_lock,
                          bd::gpu::ResourceType::VertexBuffer);
}

u32 D3DIndexBuffer_Lock_hook(u32 buffer, u32 offset_to_lock, u32 size_to_lock,
                             u32 flags) {
  return LockBufferMirror(buffer, offset_to_lock,
                          bd::gpu::ResourceType::IndexBuffer);
}

// Allocate the host buffer to match the mirror size, then byte swap the mirror
// into it. stride_bytes is 2 or 4: VBs are always
// 4 (engine writes BE dwords), IBs track their own format.
void UnlockGuestBuffer(bd::gpu::GuestBuffer *b, u32 stride_bytes) {
  if (!b || !b->guestMirrorVa || b->dataSize == 0)
    return;
  if (!bd::gpu::Video::HostDevice())
    return;

  const bool is_index = b->type == bd::gpu::ResourceType::IndexBuffer;
  if (!b->buffer) {
    b->buffer = bd::gpu::CreateHostBuffer(
        {.size = b->dataSize,
         .usage = is_index ? nri::BufferUsageBits::INDEX
                           : nri::BufferUsageBits::VERTEX},
        bd::gpu::GeometryMemory(bd::gpu::GeometryClass::Dynamic),
        is_index ? "host-ib" : "host-vb");
    if (!b->buffer)
      return;
  }

  bd::gpu::PhysicalBuffers::UploadSwapped(*b->buffer, 0, b->guestMirrorVa,
                                          b->dataSize, stride_bytes);
}

u32 D3DVertexBuffer_Unlock_hook(u32 buffer) {
  auto *b = bd::gpu::HostResourceHeap::FromGuest<bd::gpu::GuestBuffer>(buffer);
  UnlockGuestBuffer(b, /*stride_bytes=*/4);
  return 0;
}

u32 D3DIndexBuffer_Unlock_hook(u32 buffer) {
  auto *b = bd::gpu::HostResourceHeap::FromGuest<bd::gpu::GuestBuffer>(buffer);
  const u32 stride = b && b->indexType == nri::IndexType::UINT16 ? 2u : 4u;
  UnlockGuestBuffer(b, stride);
  return 0;
}

u32 D3DResource_Release_hook(rex::memory::MappedPtr<bd::gpu::D3DResource> res) {
  if (!res)
    return 0;
  bd::gpu::ResourceType type;
  if (!bd::gpu::HostResourceHeap::GetType(res.GetGuestAddress(), &type))
    return 0;
  const u32 prev = res->ReferenceCount;
  if (prev == 0)
    return 0;
  const u32 next = prev - 1;
  res->ReferenceCount = next;
  if (next == 0) {
    bd::gpu::Video::QueueResourceDestroy(res.GetGuestAddress(), type);
  }
  return next;
}

u32 D3DResource_AddRef_hook(rex::memory::MappedPtr<bd::gpu::D3DResource> res) {
  if (!res)
    return 0;
  bd::gpu::ResourceType ignored;
  if (!bd::gpu::HostResourceHeap::GetType(res.GetGuestAddress(), &ignored))
    return 0;
  const u32 next = u32(res->ReferenceCount) + 1;
  res->ReferenceCount = next;
  return next;
}

void D3DResource_Destroy_hook(u32 res_guest) {
  if (!res_guest)
    return;
  bd::gpu::ResourceType type;
  if (bd::gpu::HostResourceHeap::GetType(res_guest, &type))
    bd::gpu::Video::QueueResourceDestroy(res_guest, type);
}

u32 D3DResource_GetType_hook(u32 res_guest) {
  bd::gpu::ResourceType type;
  if (bd::gpu::HostResourceHeap::GetType(res_guest, &type)) {
    switch (type) {
    case bd::gpu::ResourceType::RenderTarget:
    case bd::gpu::ResourceType::DepthStencil:
      return u32(bd::gpu::D3DResourceType::kSurface);
    case bd::gpu::ResourceType::Texture:
      return u32(bd::gpu::D3DResourceType::kTexture);
    case bd::gpu::ResourceType::VolumeTexture:
      return bd::gpu::kGetTypeVolumeTexture;
    case bd::gpu::ResourceType::VertexBuffer:
      return u32(bd::gpu::D3DResourceType::kVertexBuffer);
    case bd::gpu::ResourceType::IndexBuffer:
      return u32(bd::gpu::D3DResourceType::kIndexBuffer);
    default:
      return 0;
    }
  }
  // Native mirror path (bdAllocRenderBuffer textures registered in
  // g_native_mirrors but not HostResourceHeap). Resolve and check dimension.
  auto *tex = bd::gpu::ResolveGuestTexture(res_guest);
  if (tex) {
    if (tex->viewDimension == bd::gpu::TextureDimension::k3D)
      return bd::gpu::kGetTypeVolumeTexture;
    if (tex->viewDimension == bd::gpu::TextureDimension::kCube)
      return bd::gpu::kGetTypeCubeTexture;
    return u32(bd::gpu::D3DResourceType::kTexture);
  }
  return 0;
}

bd::gpu::GuestSurfaceLevel *D3DTexture_GetSurfaceLevel_hook(u32 texture_guest,
                                                            u32 level) {
  auto *surf = bd::gpu::HostResourceHeap::Alloc<bd::gpu::GuestSurfaceLevel>();
  if (!surf)
    return nullptr;
  surf->x360.resource.Common = 0x44100004u;
  surf->x360.resource.ReferenceCount = 1u;
  surf->x360.resource.BaseFlush = 0xFFFF0000u;
  surf->x360.SurfaceInfo = texture_guest;
  surf->x360.DepthInfo = level << 28; // encodes mip level
  return surf;
}

void WarnIfScaled(const bd::gpu::GuestTexture *tex, const char *what) {
  if (tex->scaleX == 1.0f && tex->scaleY == 1.0f)
    return;
  static rex::log::OncePerKey<1> warned;
  REXBD_WARN_ONCE(warned, 0, "{} on a host-scaled texture {}x{} (host {}x{})",
                  what, tex->width, tex->height, tex->hostWidth,
                  tex->hostHeight);
}

void LockTexture(u32 texture_guest,
                 rex::memory::MappedPtr<bd::gpu::D3DLockedRect> locked) {
  if (!locked)
    return;
  locked->Pitch = 0;
  locked->pBits = 0;
  auto *tex = bd::gpu::HostResourceHeap::FromGuest<bd::gpu::GuestTexture>(
      texture_guest);
  if (!tex || !tex->texture)
    return;
  tex->cpuWritten = true;
  WarnIfScaled(tex, "LockRect");
  const u32 pitch = tex->LockPitch();
  const u32 slice_pitch = pitch * tex->height;
  if (!slice_pitch)
    return;
  if (!tex->mappedMemory)
    tex->mappedMemory = bd::mem::SystemAlloc(slice_pitch, 0x10);
  if (!tex->mappedMemory)
    return;
  locked->Pitch = pitch;
  locked->pBits = tex->mappedMemory;
}

void D3DSurface_LockRect_hook(rex::memory::MappedPtr<const bd::gpu::D3DSurface> surface,
                              rex::memory::MappedPtr<bd::gpu::D3DLockedRect> locked,
                              u32 /*rect*/, u32 /*flags*/) {
  LockTexture(surface ? u32(surface->SurfaceInfo) : 0u, locked);
}

// CRIware/Sofdec movie frames. The guest LockRect path derefs
// *(*VdGlobalDevice+0)+0x2A08, null on the native device -> AV, so hand the
// engine the same scratch mirror surfaces use. pLockedRect is the 3rd arg here
// (textures carry a Level, surfaces don't).
void D3DLineTexture_LockRect_hook(u32 texture_guest, u32 /*level*/,
                                  rex::memory::MappedPtr<bd::gpu::D3DLockedRect> locked,
                                  u32 /*rect*/, u32 /*flags*/) {
  LockTexture(texture_guest, locked);
}

u32 D3DResource_Unlock_hook(u32 resource, u32 /*a2*/, u32 /*a3*/) {
  auto *tex =
      bd::gpu::HostResourceHeap::FromGuest<bd::gpu::GuestTexture>(resource);
  if (tex)
    tex->UploadMapped();
  return 0;
}

} // namespace

REX_HOOK(D3DDevice_CreateSurface, D3DDevice_CreateSurface_hook);
REX_HOOK(D3DDevice_CreateTexture, D3DDevice_CreateTexture_hook);
REX_HOOK(D3DDevice_CreateVertexBuffer, D3DDevice_CreateVertexBuffer_hook);
REX_HOOK(D3DDevice_CreateIndexBuffer, D3DDevice_CreateIndexBuffer_hook);
REX_HOOK(D3DVertexBuffer_Lock, D3DVertexBuffer_Lock_hook);
REX_HOOK(D3DIndexBuffer_Lock, D3DIndexBuffer_Lock_hook);
REX_HOOK(D3DVertexBuffer_Unlock, D3DVertexBuffer_Unlock_hook);
REX_HOOK(D3DIndexBuffer_Unlock, D3DIndexBuffer_Unlock_hook);
REX_HOOK(D3DSurface_LockRect, D3DSurface_LockRect_hook);
REX_HOOK(D3DLineTexture_LockRect, D3DLineTexture_LockRect_hook);
REX_HOOK(D3DResource_Unlock, D3DResource_Unlock_hook);
REX_HOOK(D3DResource_Release, D3DResource_Release_hook);
REX_HOOK(D3DResource_AddRef, D3DResource_AddRef_hook);
REX_HOOK(D3DResource_Destroy, D3DResource_Destroy_hook);
REX_HOOK(D3DResource_GetType, D3DResource_GetType_hook);
REX_HOOK(D3DTexture_GetSurfaceLevel, D3DTexture_GetSurfaceLevel_hook);

REX_IMPORT(__imp__D3DSurface_GetDesc, OriginalSurfaceGetDesc,
           void(u32, u32));
REX_IMPORT(__imp__D3DTexture_GetLevelDesc, OriginalTextureGetLevelDesc,
           void(u32, u32, u32));
REX_IMPORT(__imp__D3DVolumeTexture_GetLevelDesc,
           OriginalVolumeTextureGetLevelDesc, void(u32, u32, u32));

namespace {

u32 MipExtent(u32 base, u32 level) {
  return std::max(base >> (level < 16u ? level : 0u), 1u);
}

void FillSurfaceDesc(bd::gpu::D3DSurfaceDesc &desc,
                     const bd::gpu::GuestTexture &tex, u32 type, u32 level) {
  desc.Format = tex.guestFormat;
  desc.Type = type;
  desc.Usage = 0u;
  desc.Pool = 0u;
  desc.MultiSampleType = 0u;
  desc.MultiSampleQuality = 0u;
  desc.Width = MipExtent(tex.width, level);
  desc.Height = MipExtent(tex.height, level);
}

void D3DSurface_GetDesc_hook(u32 surfaceVA, u32 descVA) {
  auto *desc = bd::mem::at<bd::gpu::D3DSurfaceDesc>(descVA);
  if (!desc)
    return;

  const auto *surface = bd::mem::at<const bd::gpu::D3DSurface>(surfaceVA);
  auto *tex = bd::gpu::ResolveGuestTexture(surfaceVA);
  if (!tex && surface) {
    tex = bd::gpu::ResolveGuestTexture(surface->SurfaceInfo);
  }
  if (!tex) {
    // Unresolved: let the recompiled body decode the real SizeBits.
    OriginalSurfaceGetDesc(surfaceVA, descVA);
    return;
  }

  FillSurfaceDesc(*desc, *tex, u32(bd::gpu::D3DResourceType::kSurface), 0);
}

} // namespace

REX_HOOK(D3DSurface_GetDesc, D3DSurface_GetDesc_hook);

// The recompiled D3DTexture_GetLevelDesc runs XGComputeTextureTailSize, which
// divides by zero when the texture has no Xenos fetch constant, as reblue host
// textures do not. Fill D3DSURFACE_DESC from host fields instead.
namespace {

void D3DTexture_GetLevelDesc_hook(u32 texture_guest, u32 level, u32 descVA) {
  auto *desc = bd::mem::at<bd::gpu::D3DSurfaceDesc>(descVA);
  if (!desc)
    return;

  auto *tex = bd::gpu::ResolveGuestTexture(texture_guest);
  if (!tex) {
    // Unresolved: let the recompiled body decode it if it has a fetch constant.
    OriginalTextureGetLevelDesc(texture_guest, level, descVA);
    return;
  }

  FillSurfaceDesc(*desc, *tex,
                  tex->type == bd::gpu::ResourceType::VolumeTexture
                      ? bd::gpu::kGetTypeVolumeTexture
                      : u32(bd::gpu::D3DResourceType::kTexture),
                  level);
}

} // namespace

REX_HOOK(D3DTexture_GetLevelDesc, D3DTexture_GetLevelDesc_hook);

// Volume twin of D3DTexture_GetLevelDesc. D3DVOLUME_DESC adds Depth and has no
// MultiSample fields.
namespace {

void D3DVolumeTexture_GetLevelDesc_hook(u32 texture_guest, u32 level,
                                        u32 descVA) {
  auto *desc = bd::mem::at<bd::gpu::D3DVolumeDesc>(descVA);
  if (!desc)
    return;

  auto *tex = bd::gpu::ResolveGuestTexture(texture_guest);
  if (!tex) {
    // Unresolved: let the recompiled body decode it if it has a fetch constant.
    OriginalVolumeTextureGetLevelDesc(texture_guest, level, descVA);
    return;
  }

  desc->Format = tex->guestFormat;
  desc->Type = bd::gpu::kGetTypeVolumeTexture;
  desc->Usage = 0u;
  desc->Pool = 0u;
  desc->Width = MipExtent(tex->width, level);
  desc->Height = MipExtent(tex->height, level);
  desc->Depth = MipExtent(tex->depth, level);
}

} // namespace

REX_HOOK(D3DVolumeTexture_GetLevelDesc, D3DVolumeTexture_GetLevelDesc_hook);
