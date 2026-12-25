/**
 * @file    gpu/hooks/shader.cpp
 * @brief   Guest hooks that create shader and vertex declaration objects.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include <rex/ppc/hook.h>
#include <rex/types.h>

#include "gpu/device.h"
#include "gpu/vertex_declaration.h"

namespace {

// Replaces the engine's declaration struct with a HostResourceHeap
// GuestVertexDeclaration so SetVertexDeclaration_hook can FromGuest it. The
// engine only stores and forwards the pointer, so the layout need not match.
bd::gpu::GuestVertexDeclaration *hcgCreateVertexDeclaration_hook(
    rex::memory::MappedPtr<bd::gpu::GuestVertexElement> elements) {
  if (!elements)
    return nullptr;
  return bd::gpu::CreateVertexDeclaration(
      static_cast<bd::gpu::GuestVertexElement *>(elements));
}

bd::gpu::GuestShader *hcgCreateVertexShaderResource_hook(MappedU32 function) {
  if (!function)
    return nullptr;
  auto *shader = bd::gpu::CreateShader(static_cast<const be_u32 *>(function),
                                       bd::gpu::ResourceType::VertexShader);
  return shader;
}

bd::gpu::GuestShader *hcgCreatePixelShaderResource_hook(MappedU32 function) {
  if (!function)
    return nullptr;
  auto *shader = bd::gpu::CreateShader(static_cast<const be_u32 *>(function),
                                       bd::gpu::ResourceType::PixelShader);
  return shader;
}

} // namespace

REX_HOOK(D3DDevice_CreateVertexDeclaration, hcgCreateVertexDeclaration_hook);
REX_HOOK(D3DDevice_CreateVertexShader, hcgCreateVertexShaderResource_hook);
REX_HOOK(D3DDevice_CreatePixelShader, hcgCreatePixelShaderResource_hook);
