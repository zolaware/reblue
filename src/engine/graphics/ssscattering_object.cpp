/**
 * @file    engine/graphics/ssscattering_object.cpp
 * @brief   Subsurface scattering on field characters.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "engine/graphics/ssscattering_object.h"

#include <cmath>
#include <iterator>
#include <optional>

#include <rex/ppc/context.h>
#include <rex/ppc/hook.h>
#include <rex/ppc/midasm.h>
#include <rex/types.h>

#include "core/cvar_table.h"
#include "core/mem.h"
#include "engine/battle/battle_camera_task.h"
#include "engine/chara/chara.h"
#include "engine/game/game.h"
#include "engine/graphics/shadow_map_info.h"
#include "engine/graphics/visual_object.h"
#include "engine/graphics/visual_render.h"
#include "engine/state_layout.h"
#include "gpu/gpu.h"

REX_IMPORT(__imp__D3DDevice_SetPixelShaderConstantFN,
           DeviceSetPixelShaderConstantFN, void(u32, u32, u32, u32, u64));
// The hooked entry, to update the host draw state.
REX_IMPORT(D3DDevice_SetTexture, DeviceSetTexture, void(u32, u32, u32, u64));

namespace bd::engine {

namespace addr {
REX_GUEST_GLOBAL(be_i32, kShadowLightType, 0x82774168); // g_shadowLightType
constexpr u32 kSsScatterBlur = 0x82DF4344;
} // namespace addr

namespace {

// bdCameraRender turns a model with this render pass into toon technique 1, or
// mirror technique 11, on every draw.
constexpr i32 kRenderPassChara = 12;
// bd_ssscatter_ps. The prepass draws only objects with this technique.
constexpr i32 kTechniqueSsScatter = 12;
// bdRenderViewSubmit selects shader column 1 for this light type, and the
// scattering technique has no column 1.
constexpr i32 kShadowLightTypeColumnOne = 2;

constexpr u32 kSsScatterConstantReg = 50;
constexpr u32 kSsScatterConstantCount = 3;
// m_Pending PS bits of register groups 12 (c48..c51) and 13 (c52..c55).
constexpr u64 kSsScatterConstantMask =
    (1ull << (63 - kSsScatterConstantReg / 4)) |
    (1ull << (63 - (kSsScatterConstantReg + kSsScatterConstantCount - 1) / 4));
constexpr u32 kSsScatterSampler = 12;
// The pending mask mcl__ssscattering_object__BindConstantsAndTexture passes
// with sampler 12.
constexpr u64 kSsScatterSamplerMask = 0x80000000ull;

constexpr u32 kSsScatterPrepassWidth = 320;
constexpr u32 kSsScatterPrepassHeight = 180;
constexpr f64 kSsScatterStockTextureDim = 256.0;

// Render thread only.
struct HostState {
  u32 ssScatterConstants = 0;
};

std::optional<HostState> g_host;

bool SsScatterPass() {
  const auto mode =
      static_cast<CameraRenderMode>(mem::global_load(addr::kCameraRenderMode));
  return mode == CameraRenderMode::kMain ||
         mode == CameraRenderMode::kSsScatterPrepass;
}

bool DrawsWithSsScatter(u32 visualObject) {
  if (!cvars::SsScatterTable::Get().chara.Get() || !SsScatterPass())
    return false;
  if (mem::global_load(addr::kShadowLightType) == kShadowLightTypeColumnOne)
    return false;
  if (Game::Get().BattleCameraTask())
    return false;
  const auto *object = mem::try_at<const VisualObject_t>(visualObject);
  if (!object || i32(object->renderPass) != kRenderPassChara)
    return false;
  const Chara chara = Chara::FromVisualObject(visualObject);
  if (!chara || chara.IsEnemy())
    return false;
  const auto *vo = mem::try_at<const CharaVO_t>(visualObject);
  return vo && u32(vo->mirror) == 0;
}

// The prepass's logical size at the scene's render rate.
void SsScatterPrepassSize(u32 &w, u32 &h) {
  const f64 rate = VisualRender::SceneRenderScale();
  w = static_cast<u32>(std::lround(kSsScatterPrepassWidth * rate));
  h = static_cast<u32>(std::lround(kSsScatterPrepassHeight * rate));
}

} // namespace

bool SsScatteringObject::IsBlur(u32 blur) {
  return blur == addr::kSsScatterBlur;
}

void SsScatteringObject::PinBlurTapStep(f64 &w, f64 &h) {
  f32 kx = 1.0f;
  f32 ky = 1.0f;
  gpu::Output::HostScale(kx, ky);
  w = kSsScatterStockTextureDim * static_cast<f64>(kx) / static_cast<f64>(ky);
  h = kSsScatterStockTextureDim;
}

void SsScatteringObject::Bind() {
  if (!g_host->ssScatterConstants)
    g_host->ssScatterConstants = gpu::HostHeap::Get().AllocGuest(
        kSsScatterConstantCount * 4 * sizeof(f32), 16);
  auto *constants = mem::try_at<be_f32>(g_host->ssScatterConstants);
  const u32 device = mem::global_load(addr::kD3DDevice);
  if (!constants || !device)
    return;
  const auto &s = cvars::SsScatterTable::Get();
  const f64 values[kSsScatterConstantCount * 4] = {
      s.tex_marge_k.Get(),
      static_cast<f64>(s.reflect_mode.Get()),
      s.reflect_k.Get(),
      s.light_pow_k.Get(),
      s.dif_r.Get(),
      s.dif_g.Get(),
      s.dif_b.Get(),
      s.depth_k.Get(),
      s.amb_r.Get(),
      s.amb_g.Get(),
      s.amb_b.Get(),
      s.depth_pow.Get(),
  };
  for (u32 i = 0; i < std::size(values); ++i)
    constants[i] = static_cast<f32>(values[i]);
  DeviceSetPixelShaderConstantFN(device, kSsScatterConstantReg,
                                 g_host->ssScatterConstants,
                                 kSsScatterConstantCount,
                                 kSsScatterConstantMask);
  const auto *info =
      mem::try_at<const ShadowMapInfo_t>(addr::kProjectorMapInfos);
  DeviceSetTexture(device, kSsScatterSampler, info ? u32(info->texture2) : 0u,
                   kSsScatterSamplerMask);
}

void SsScatteringObject::AttachTitle() { g_host.emplace(); }

void SsScatteringObject::DetachTitle() { g_host.reset(); }

} // namespace bd::engine

// All three technique paths of bdCameraRender join here, after the character
// branch has set toon technique 1 and before the scene tree draws. Base
// technique 12 draws as technique 12 in the main pass and 13 in the prepass.
REX_MIDASM_HOOK(bdCameraRenderSsScatterHook, (u32 visualObject)) {
  if (!bd::engine::DrawsWithSsScatter(visualObject))
    return;
  if (auto *vo = bd::mem::try_at<bd::engine::VisualObject_t>(visualObject))
    vo->baseTechnique = bd::engine::kTechniqueSsScatter;
}
REX_MIDASM_AT(bdCameraRenderSsScatterHook, kbdCameraRenderSsScatterHook, before,
              r31);

// bdRenderInfoSelectTechnique calls this after each technique selection, where
// a native scattering object binds its material.
REX_DETOUR(CharaVO__BindConstantsAndTexture, void, (u32 visualObject)) {
  original(visualObject);
  const auto *vo =
      bd::mem::try_at<const bd::engine::VisualObject_t>(visualObject);
  if (vo && i32(vo->baseTechnique) == bd::engine::kTechniqueSsScatter &&
      bd::engine::DrawsWithSsScatter(visualObject))
    bd::engine::SsScatteringObject::Bind();
}

// The subsurface scattering prepass color and depth targets, created every
// frame, take the render rate here and the host scale in SurfaceRegistry.
REX_MIDASM_HOOK(bdSsScatterPrepassSizeHook,
                (PPCRegister &r3, PPCRegister &r4)) {
  u32 w = 0;
  u32 h = 0;
  bd::engine::SsScatterPrepassSize(w, h);
  r3.u32 = w;
  r4.u32 = h;
}
REX_MIDASM_AT(bdSsScatterPrepassSizeHook, kbdSsScatterPrepassSizeHook_1, before,
              r3, r4);
REX_MIDASM_AT(bdSsScatterPrepassSizeHook, kbdSsScatterPrepassSizeHook_2, before,
              r3, r4);

// The scattering texture starts at the prepass's 16:9 shape in place of
// 256x256, and takes the host scale on its first resolve.
REX_MIDASM_HOOK(bdSsScatterTextureSizeHook,
                (PPCRegister &r3, PPCRegister &r4)) {
  r3.u32 = bd::engine::kSsScatterPrepassWidth;
  r4.u32 = bd::engine::kSsScatterPrepassHeight;
}
REX_MIDASM_AT(bdSsScatterTextureSizeHook, kbdSsScatterTextureSizeHook, before,
              r3, r4);

// r6 is the scattering texture the prepass resolves into. It follows the
// render rate here, and the blur surfaces built from its size follow it.
REX_MIDASM_HOOK(bdSsScatterTextureResizeHook, (u32 textureVA)) {
  auto *texture =
      bd::gpu::HostResourceHeap::FromGuest<bd::gpu::GuestTexture>(textureVA);
  if (!texture)
    return;
  u32 w = 0;
  u32 h = 0;
  bd::engine::SsScatterPrepassSize(w, h);
  bd::gpu::Video::ResizeTexture(texture, w, h);
}
REX_MIDASM_AT(bdSsScatterTextureResizeHook, kbdSsScatterTextureResizeHook,
              before, r6);
