/**
 * @file    gpu/hooks/state.cpp
 * @brief   Hooks that set the draw state: targets, viewport and bindings.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include <rex/ppc/hook.h>
#include <rex/types.h>

#include "gpu/d3d.h"
#include "gpu/device.h"
#include "gpu/format.h"
#include "gpu/host_resource_heap.h"
#include "gpu/native_texture_mirror.h"
#include "gpu/physical_buffers.h"

namespace {

void D3DDevice_SetViewport_hook(
    rex::memory::MappedPtr<bd::gpu::D3DDevice> pDevice,
    rex::memory::MappedPtr<bd::gpu::D3DViewport9> pViewport) {
  if (!pViewport) {
    return;
  }

  const float min_z = float(pViewport->MinZ);
  const float max_z = float(pViewport->MaxZ);
  bd::gpu::Video::SetViewport(
      {.x = static_cast<float>(u32(pViewport->X)),
       .y = static_cast<float>(u32(pViewport->Y)),
       .width = static_cast<float>(u32(pViewport->Width)),
       .height = static_cast<float>(u32(pViewport->Height)),
       .depthMin = min_z,
       .depthMax = max_z});

  if (pDevice) {
    pDevice->viewport.X = u32(pViewport->X);
    pDevice->viewport.Y = u32(pViewport->Y);
    pDevice->viewport.Width = u32(pViewport->Width);
    pDevice->viewport.Height = u32(pViewport->Height);
    pDevice->viewport.MinZ = min_z;
    pDevice->viewport.MaxZ = max_z;
  }
}

void D3DDevice_SetRenderTarget_hook(
    rex::memory::MappedPtr<bd::gpu::D3DDevice> pDevice, u32 RenderTargetIndex,
    rex::memory::MappedPtr<bd::gpu::D3DSurface> pRenderTarget) {
  auto *surface = bd::gpu::HostResourceHeap::FromGuest<bd::gpu::GuestTexture>(
      pRenderTarget.GetGuestAddress());

  // Maintain the device RT shadow the recompiled D3DDevice_GetRenderTarget
  // reads: the RT stack push/pop (every Sofdec movie frame) saves via the
  // getter and restores via Set, so a stale shadow un-binds the real RT after
  // each stack pop.
  if (pDevice && RenderTargetIndex < 4) {
    pDevice->renderTargetShadow[RenderTargetIndex] =
        pRenderTarget.GetGuestAddress();
  }

  // MRT is not modeled. BD issues SetRenderTarget(idx=1..3, NULL) every frame
  // after binding RT[0], and writing those into state would clobber the real
  // RT[0].
  if (RenderTargetIndex != 0)
    return;

  bd::gpu::Video::PromoteForGPUWrite(surface);
  auto &s = bd::gpu::state();

  // FlushRenderState bakes the new RT's format into the PSO, so the bound
  // targets have to change with it.
  if (s.render_target != surface)
    s.draw_framebuffer_bound = false;

  s.render_target = surface;
  bd::gpu::Video::SetDirtyValue<nri::Sample_t>(
      s.dirtyStates.pipelineState, s.pipelineState.sampleCount,
      surface != nullptr ? surface->sampleCount : nri::Sample_t{1});

  bd::gpu::Video::SetDefaultViewport(pDevice, surface);
}

void D3DDevice_SetDepthStencilSurface_hook(
    rex::memory::MappedPtr<bd::gpu::D3DDevice> pDevice,
    rex::memory::MappedPtr<bd::gpu::D3DSurface> pZStencilSurface) {
  auto *surface = bd::gpu::HostResourceHeap::FromGuest<bd::gpu::GuestTexture>(
      pZStencilSurface.GetGuestAddress());
  // Shadow for the recompiled D3DDevice_GetDepthStencilSurface (+0x2F98). Raw
  // VA as given, the pop's re-Set re-applies the type filter below.
  if (pDevice) {
    pDevice->depthStencilShadow = pZStencilSurface.GetGuestAddress();
  }
  if (surface) {
    const bool is_depth =
        surface->type == bd::gpu::ResourceType::DepthStencil ||
        (surface->type == bd::gpu::ResourceType::Texture &&
         bd::gpu::IsDepthFormat(surface->format));
    if (!is_depth)
      surface = nullptr;
  }

  bd::gpu::Video::PromoteForGPUWrite(surface);
  auto &s = bd::gpu::state();

  if (s.depth_stencil != surface)
    s.draw_framebuffer_bound = false;

  s.depth_stencil = surface;

  bd::gpu::Video::SetDefaultViewport(pDevice, surface);
}

void D3DDevice_SetScissorRect_hook(
    rex::memory::MappedPtr<bd::gpu::D3DDevice> /*pDevice*/,
    rex::memory::MappedPtr<bd::gpu::D3DRect> pRect) {
  if (!pRect) {
    return;
  }
  // Scissor always tracks the viewport extent in FlushViewport, so the rect
  // values are unused, and only the dirty mark matters.
  bd::gpu::state().dirtyStates.scissorRect = true;
}

void D3DDevice_SetVertexShader_hook(u32 /*device*/, u32 shader_guest) {
  auto *shader =
      bd::gpu::HostResourceHeap::FromGuest<bd::gpu::GuestShader>(shader_guest);
  bd::gpu::Video::SetVertexShader(shader);
}

void D3DDevice_SetPixelShader_hook(u32 /*device*/, u32 shader_guest) {
  auto *shader =
      bd::gpu::HostResourceHeap::FromGuest<bd::gpu::GuestShader>(shader_guest);
  bd::gpu::Video::SetPixelShader(shader);
}

void D3DDevice_SetVertexDeclaration_hook(u32 /*device*/, u32 decl_guest) {
  auto *decl =
      bd::gpu::HostResourceHeap::FromGuest<bd::gpu::GuestVertexDeclaration>(
          decl_guest);

  bd::gpu::Video::SetVertexDeclaration(decl);
}

void D3DDevice_SetTexture_hook(u32 /*device*/, u32 sampler, u32 texture_guest) {
  auto *tex = bd::gpu::ResolveGuestTexture(texture_guest);
  const bool unresolved = (!tex && texture_guest);
  if (unresolved) {
    // Unresolved (e.g. outside the supported native format set): green marker.
    tex = bd::gpu::GetOrCreateDebugTexture();
  }
  bd::gpu::Video::SetTexture(sampler, tex);
}

void D3DDevice_SetStreamSource_hook(u32 /*device*/, u32 stream,
                                    u32 buffer_guest, u32 offset, u32 stride) {
  auto *buf = bd::gpu::ResolveGuestBuffer(buffer_guest,
                                          bd::gpu::ResourceType::VertexBuffer);
  // An offset past the end reads zero, as an empty slot does.
  if (buf && buf->hasBuffer() && offset < buf->dataSize)
    bd::gpu::Video::SetVertexStream(stream, buf->bufferRef(offset), stride);
  else
    bd::gpu::Video::SetVertexStream(stream, {}, 0);
}

void D3DDevice_SetIndices_hook(u32 /*device*/, u32 indices_guest) {
  bd::gpu::Video::SetIndices(bd::gpu::ResolveGuestBuffer(
      indices_guest, bd::gpu::ResourceType::IndexBuffer));
}

} // namespace

// SetSamplerState is deliberately NOT hooked: its recompiled body writes the
// device fetch constants and flags them in m_Mask[2], which
// UploadSharedConstants consumes. Constant uploads are gated by the engine's
// own m_Mask[0] and m_Mask[1], which FlushDirtyConstantMasks consumes at draw
// time.

REX_HOOK(D3DDevice_SetViewport, D3DDevice_SetViewport_hook);
REX_HOOK(D3DDevice_SetRenderTarget, D3DDevice_SetRenderTarget_hook);
REX_HOOK(D3DDevice_SetDepthStencilSurface,
         D3DDevice_SetDepthStencilSurface_hook);
REX_HOOK(D3DDevice_SetScissorRect, D3DDevice_SetScissorRect_hook);
REX_HOOK(D3DDevice_SetVertexShader, D3DDevice_SetVertexShader_hook);
REX_HOOK(D3DDevice_SetPixelShader, D3DDevice_SetPixelShader_hook);
REX_HOOK(D3DDevice_SetVertexDeclaration, D3DDevice_SetVertexDeclaration_hook);
REX_HOOK(D3DDevice_SetTexture, D3DDevice_SetTexture_hook);
REX_HOOK(D3DDevice_SetStreamSource, D3DDevice_SetStreamSource_hook);
REX_HOOK(D3DDevice_SetIndices, D3DDevice_SetIndices_hook);
