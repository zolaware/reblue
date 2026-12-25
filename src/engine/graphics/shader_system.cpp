/**
 * @file    engine/graphics/shader_system.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "engine/graphics/shader_system.h"

#include <mutex>
#include <span>

#include <rex/ppc/hook.h>
#include <rex/types.h>

#include "core/logging.h"
#include "core/mem.h"
#include "gpu/gpu.h"

#if defined(REBLUE_D3D12)
#include "src/engine/graphics/hlsl/bd_2d_blit_ps.hlsl.dxil.h"
#include "src/engine/graphics/hlsl/bd_2d_blit_vs.hlsl.dxil.h"
#include "src/engine/graphics/hlsl/bd_pe_ps_brightpass_clamp.hlsl.dxil.h"
#include "src/engine/graphics/hlsl/bd_pe_ps_ms_bright_clamp.hlsl.dxil.h"
#else
#include "src/engine/graphics/hlsl/bd_2d_blit_ps.hlsl.spirv.h"
#include "src/engine/graphics/hlsl/bd_2d_blit_vs.hlsl.spirv.h"
#include "src/engine/graphics/hlsl/bd_pe_ps_brightpass_clamp.hlsl.spirv.h"
#include "src/engine/graphics/hlsl/bd_pe_ps_ms_bright_clamp.hlsl.spirv.h"
#endif

namespace bd::engine {

namespace addr {
inline constexpr u32 kHcgVSTable = 0x82DDB290;
inline constexpr u32 kHcgVSTableEnd = 0x82DDB690; // exclusive
inline constexpr u32 kHcgPSTable = 0x82DDB690;
inline constexpr u32 kHcgPSTableEnd = 0x82DDBA90; // exclusive
} // namespace addr

namespace {

#if defined(REBLUE_D3D12)
constexpr std::span<const u8> kBlitVS = g_bd_2d_blit_vs_dxil;
constexpr std::span<const u8> kBlitPS = g_bd_2d_blit_ps_dxil;
constexpr std::span<const u8> kBrightpassClampPS =
    g_bd_pe_ps_brightpass_clamp_dxil;
constexpr std::span<const u8> kMsBrightClampPS =
    g_bd_pe_ps_ms_bright_clamp_dxil;
#else
constexpr std::span<const u8> kBlitVS = g_bd_2d_blit_vs_spirv;
constexpr std::span<const u8> kBlitPS = g_bd_2d_blit_ps_spirv;
constexpr std::span<const u8> kBrightpassClampPS =
    g_bd_pe_ps_brightpass_clamp_spirv;
constexpr std::span<const u8> kMsBrightClampPS =
    g_bd_pe_ps_ms_bright_clamp_spirv;
#endif

constexpr u64 kBrightpassPSHash = 0xFFDBD782126EB6E8ull;
constexpr u64 kMsBrightPSHash = 0xD386EA2FABF16CE9ull;

gpu::GuestShader *g_blitVS = nullptr;
gpu::GuestShader *g_blitPS = nullptr;
std::mutex g_blitShaderMutex;

u32 FindEmptyHcgSlot(u32 base, u32 end) {
  for (u32 va = base; va < end; va += 4) {
    const auto *slot = mem::at<const be_u32>(va);
    if (slot && slot->Get() == 0)
      return va;
  }
  return 0;
}

gpu::GuestShader *GetOrCreateBlitShader(gpu::ResourceType type,
                                        std::span<const u8> code,
                                        gpu::GuestShader *&cached) {
  if (cached)
    return cached;
  auto *shader = gpu::HostResourceHeap::Alloc<gpu::GuestShader>(type);
  if (!shader) {
    REXBD_ERROR("hcg*ShaderCreateByHlsl_hook: shader allocation failed "
                "(type={})",
                static_cast<u32>(type));
    return nullptr;
  }
  shader->shaders[0] = {.stage = type == gpu::ResourceType::PixelShader
                                     ? nri::StageBits::FRAGMENT_SHADER
                                     : nri::StageBits::VERTEX_SHADER,
                        .bytecode = code.data(),
                        .size = code.size(),
                        .entryPointName = "main"};
  cached = shader;
  return shader;
}

u32 CreateByHlsl(gpu::ResourceType type, std::span<const u8> code,
                 gpu::GuestShader *&cached, u32 table, u32 tableEnd) {
  std::lock_guard lock(g_blitShaderMutex);
  auto *shader = GetOrCreateBlitShader(type, code, cached);
  if (!shader)
    return 0;
  const u32 slot = FindEmptyHcgSlot(table, tableEnd);
  if (!slot) {
    REXBD_ERROR("hcg*ShaderCreateByHlsl_hook: slot table full");
    return 0;
  }
  mem::store<u32>(slot, gpu::HostResourceHeap::ToGuest(shader));
  return slot;
}

u32 hcgVertexShaderCreateByHlsl_hook() {
  return CreateByHlsl(gpu::ResourceType::VertexShader, kBlitVS, g_blitVS,
                      addr::kHcgVSTable, addr::kHcgVSTableEnd);
}

u32 hcgPixelShaderCreateByHlsl_hook() {
  return CreateByHlsl(gpu::ResourceType::PixelShader, kBlitPS, g_blitPS,
                      addr::kHcgPSTable, addr::kHcgPSTableEnd);
}

} // namespace

// The console saturates the bloom mask when it exports to EDRAM, and an FP16
// target does not. Both replacements write an alpha of 1.
void ShaderSystem::Init() {
  gpu::Video::ReplacePixelShader(kBrightpassPSHash, kBrightpassClampPS);
  gpu::Video::ReplacePixelShader(kMsBrightPSHash, kMsBrightClampPS);
}

void ShaderSystem::DetachTitle() {
  std::lock_guard lock(g_blitShaderMutex);
  g_blitVS = nullptr;
  g_blitPS = nullptr;
}

} // namespace bd::engine

REX_HOOK(hcgVertexShaderCreateByHlsl,
         bd::engine::hcgVertexShaderCreateByHlsl_hook);
REX_HOOK(hcgPixelShaderCreateByHlsl,
         bd::engine::hcgPixelShaderCreateByHlsl_hook);
