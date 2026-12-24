/**
 * @file    gpu/hooks/tweaks.cpp
 * @brief   Bodies for the cvar-gated rendering tweaks.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "gpu/hooks/tweaks.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>
#include <unordered_map>

#include <rex/ppc/hook.h>
#include <rex/logging/log_category.h>
#include <rex/memory/mapped_ptr.h>
#include <rex/ppc/context.h>
#include <rex/kernel/title_runtime.h>
#include <rex/types.h>
#include <rex/ppc/midasm.h>

#include "core/logging.h"
#include "core/mem.h"
#include "gpu/d3d.h"
#include "gpu/device.h"
#include "gpu/frame.h"
#include "gpu/host_resource_heap.h"
#include "gpu/output.h"
#include "gpu/reflection_visibility.h"
#include "core/cvar_table.h"
#include "gpu/settings.h"
#include "gpu/surface_registry.h"

namespace {
constexpr u32 kScreenUVScaleReg = 50;

// Visual::PlaneReflectInfo, a water object's planar reflection record. Only the
// fields read are named.
struct PlaneReflectInfo_t {
  u8 _pad00[0x08];
  u8 enabled;
  u8 _pad09[0x0C - 0x09];
  be_u32 texture;
  u8 _pad10[0xA0 - 0x10];
  be_i32 refMapOn;
  be_f32 scale;
  be_i32 width;
  be_i32 height;
  u8 _padB0[0x114 - 0xB0];
  be_f32 lastScale;
};
static_assert(offsetof(PlaneReflectInfo_t, enabled) == 0x08);
static_assert(offsetof(PlaneReflectInfo_t, texture) == 0x0C);
static_assert(offsetof(PlaneReflectInfo_t, refMapOn) == 0xA0);
static_assert(offsetof(PlaneReflectInfo_t, scale) == 0xA4);
static_assert(offsetof(PlaneReflectInfo_t, width) == 0xA8);
static_assert(offsetof(PlaneReflectInfo_t, height) == 0xAC);
static_assert(offsetof(PlaneReflectInfo_t, lastScale) == 0x114);
REX_STATIC_ASSERT_SIZE(PlaneReflectInfo_t, 0x118);

namespace addr {
constexpr u32 kSsScatterBlur = 0x82DF4344;
} // namespace addr
constexpr u32 kSsScatterPrepassWidth = 320;
constexpr u32 kSsScatterPrepassHeight = 180;
constexpr f64 kSsScatterStockTextureDim = 256.0;

// One target size mcl::posteffect_manager::Render keeps a pair of bloom
// targets for.
struct BloomPoolEntry_t {
  /* 0x00 */ be_i32 width;
  /* 0x04 */ be_i32 height;
  /* 0x08 */ be_u32 useCount;
  /* 0x0C */ u8 unk_0x0C[0x4C - 0x0C];
};
static_assert(offsetof(BloomPoolEntry_t, useCount) == 0x08);
REX_STATIC_ASSERT_SIZE(BloomPoolEntry_t, 0x4C);

struct PosteffectManager_t {
  /* 0x0000 */ u8 unk_0x0000[0x30A8];
  /* 0x30A8 */ BloomPoolEntry_t bloomPool[2];
};
static_assert(offsetof(PosteffectManager_t, bloomPool) == 0x30A8);

// bdShaderConstantFlush's argument. The range ends before endRegister.
struct ShaderConstantFlush_t {
  /* 0x00 */ be_u32 flags;
  /* 0x04 */ be_u32 startRegister;
  /* 0x08 */ be_u32 endRegister;
  /* 0x0C */ be_u32 data;
};
static_assert(offsetof(ShaderConstantFlush_t, data) == 0x0C);

struct ShaderConstant_t {
  be_f32 x;
  be_f32 y;
  be_f32 z;
  be_f32 w;
};
REX_STATIC_ASSERT_SIZE(ShaderConstant_t, 0x10);

// The quad the motion blur pass hands bdDrawPrimitive.
struct MotionBlurVertex_t {
  /* 0x00 */ be_f32 x;
  /* 0x04 */ be_f32 y;
  /* 0x08 */ u8 unk_0x08[0x28 - 0x08];
};
REX_STATIC_ASSERT_SIZE(MotionBlurVertex_t, 0x28);

constexpr u32 kMotionBlurQuadVertices = 4;

constexpr u32 kFlushPixelShader = 2;
// g_vWaveParams1 in bd_water_ps.
constexpr u32 kWaveParams1Register = 51;

// Bumped on the engine thread when a stage loads or unloads. A return to title
// destroys Scripts without an unload, so the next load is what catches it. The
// size caches below are read and cleared only on the render thread, by the hook
// that owns each one.
std::atomic<u32> g_stageEpoch{0};

bool (*g_eventScene)() = nullptr;
bool (*g_cameraCut)() = nullptr;
f32 (*g_sceneRenderScale)() = nullptr;

template <class Map> void ClearOnStageChange(Map &cache, u32 &seen) {
  const u32 epoch = g_stageEpoch.load(std::memory_order_relaxed);
  if (seen == epoch)
    return;
  seen = epoch;
  cache.clear();
}

bool BloomQualityChanged(u32 owner) {
  static std::unordered_map<u32, bd::BloomQuality> applied;
  static u32 seen = 0;
  ClearOnStageChange(applied, seen);
  const bd::BloomQuality quality =
      static_cast<bd::BloomQuality>(bd::cvars::Get().bloom_quality.Get());
  auto &entry = applied.try_emplace(owner, quality).first->second;
  if (entry == quality)
    return false;
  entry = quality;
  return true;
}

void InvalidatePoolKeys(PosteffectManager_t *owner) {
  if (!owner)
    return;
  for (BloomPoolEntry_t &entry : owner->bloomPool) {
    entry.width = 0;
    entry.height = 0;
  }
}

f64 BloomTargetScale() {
  switch (static_cast<bd::BloomQuality>(
      bd::cvars::Get().bloom_quality.Get())) {
  case bd::BloomQuality::Low:
    return 0.5;
  case bd::BloomQuality::Medium:
    return 1.0;
  case bd::BloomQuality::High:
    break;
  }
  return 2.0;
}

// The step is a constant over the target's logical dims, so a host scale of
// kx by ky spreads each tap over kx by ky host pixels. Off 16:9 that stretches
// the kernel by kx / ky, so the width is folded back to the height's scale.
void ScaleBlurTapStep(PPCRegister &w, PPCRegister &h, f64 grown) {
  f32 kx = 1.0f;
  f32 ky = 1.0f;
  bd::gpu::Output::HostScale(kx, ky);
  const f64 aspect = static_cast<f64>(kx) / static_cast<f64>(ky);
  const f64 s = bd::gpu::SceneRenderScale() * grown;
  if (s == 1.0 && aspect == 1.0)
    return;
  w.f64 = w.f64 * aspect / s;
  h.f64 /= s;
}

// The prepass's logical size at the scene's render rate.
void SsScatterPrepassSize(u32 &w, u32 &h) {
  const f64 rate = bd::gpu::SceneRenderScale();
  w = static_cast<u32>(std::lround(kSsScatterPrepassWidth * rate));
  h = static_cast<u32>(std::lround(kSsScatterPrepassHeight * rate));
}

// The scattering texture follows the render rate and the output size, so its
// blur steps over the stock 256x256 texel to keep the kernel's width on
// screen. The width folds to the height's scale as in ScaleBlurTapStep.
void PinScatterBlurTapStep(PPCRegister &w, PPCRegister &h) {
  f32 kx = 1.0f;
  f32 ky = 1.0f;
  bd::gpu::Output::HostScale(kx, ky);
  w.f64 = kSsScatterStockTextureDim * static_cast<f64>(kx) /
          static_cast<f64>(ky);
  h.f64 = kSsScatterStockTextureDim;
}

void ScaleTargetDims(PPCRegister &w, PPCRegister &h, f64 s) {
  if (s == 1.0)
    return;
  w.u32 = std::max(1u, static_cast<u32>(w.u32 * s));
  h.u32 = std::max(1u, static_cast<u32>(h.u32 * s));
}
} // namespace

namespace bd::gpu {

// Event scenes hold BD's authored coverage, so pin it to original for the
// duration of an .evt scene.
f64 ShadowCoverageScale() {
  return g_eventScene && g_eventScene()
             ? 1.0
             : bd::cvars::Get().shadow_distance.Get();
}

void Video::SetSunShadowNear(const SunShadowNear &nearMap) {
  auto &s = state();
  std::lock_guard lock(s.mutex);
  auto &held = s.sun_shadow_near;
  held.texture =
      nearMap.texture ? HostResourceHeap::FromGuest<GuestTexture>(nearMap.texture)
                      : nullptr;
  std::copy_n(nearMap.uv, 4, held.uv);
  std::copy_n(nearMap.depth, 2, held.depth);
  held.band = nearMap.band;
}

void Video::BeginSunShadowNearPass(u32 texture_va) {
  constexpr u8 kSunShadowNearPool = 1;
  SurfaceRegistry::SetPool(kSunShadowNearPool);
  auto &s = state();
  std::lock_guard lock(s.mutex);
  if (auto *texture = HostResourceHeap::FromGuest<GuestTexture>(texture_va))
    DetachSourceSurfaceLocked(s, texture);
}

void Video::EndSunShadowNearPass() { SurfaceRegistry::SetPool(0); }

f32 SceneRenderScale() {
  return g_sceneRenderScale ? g_sceneRenderScale() : 1.0f;
}

void Video::SetEventSceneTest(bool (*test)()) { g_eventScene = test; }

void Video::SetCameraCutTest(bool (*test)()) { g_cameraCut = test; }

void Video::SetSceneRenderScaleSource(f32 (*source)()) {
  g_sceneRenderScale = source;
}

void Video::InvalidateStageCaches() {
  g_stageEpoch.fetch_add(1, std::memory_order_relaxed);
}

} // namespace bd::gpu

REX_MIDASM_BRANCH(bdSceneTilingSuppressHook, ()) { return true; }
REX_MIDASM_AT(bdSceneTilingSuppressHook, kbdSceneTilingSuppressHook, before,
              kbdSceneTilingSuppressHook_Target);

// BD sizes each plane reflection from its authored scale, scale x 320 wide
// between 128 and 1280, so most mirrors draw below the 1280 x 720 scene they
// sit in. Medium doubles that size, up to the scene's width. High gives every
// reflection the scene's width, supersampling included. Every reflection is
// then host-scaled like the scene.
REX_MIDASM_HOOK(bdReflectionResolutionScaleHook,
                (rex::memory::MappedPtr<PlaneReflectInfo_t> info)) {
  if (!info)
    return;

  const u32 stock = static_cast<u32>(info->width);
  u32 width = stock;

  const bd::ReflectionQuality quality =
      static_cast<bd::ReflectionQuality>(
          bd::cvars::Get().reflection_quality.Get());
  if (quality != bd::ReflectionQuality::Low) {
    constexpr u32 kMediumGrowth = 2;
    const u32 scene_w = static_cast<u32>(bd::gpu::kDesignCanvasWidth *
                                         bd::gpu::SceneRenderScale()) &
                        ~31u;
    const u32 scaled = quality == bd::ReflectionQuality::High
                           ? scene_w
                           : std::min(stock * kMediumGrowth, scene_w);
    if (scaled > stock)
      width = scaled;
  }
  info->width = static_cast<i32>(width);

  static std::unordered_map<u32, u32> forced;
  static u32 seen = 0;
  ClearOnStageChange(forced, seen);
  u32 &last = forced[info.GetGuestAddress()];
  if (last != width) {
    last = width;
    info->lastScale = -1.0f;
  }
}
REX_MIDASM_AT(bdReflectionResolutionScaleHook, kbdReflectionResolutionScaleHook,
              before, r31);

// bdRenderViewSubmit renders the stage's reflection whenever the stage has one,
// even with no water or mirror on screen. Clearing the loaded enabled flag
// takes its own skip.
REX_MIDASM_HOOK(bdPlaneReflectVisibleHook,
                (rex::memory::MappedPtr<PlaneReflectInfo_t> info,
                 PPCRegister &enabled)) {
  const bool renders = info && enabled.u32 && i32(info->refMapOn);
  const auto *texture =
      renders ? bd::gpu::HostResourceHeap::FromGuest<bd::gpu::GuestTexture>(
                    u32(info->texture))
              : nullptr;
  static u32 seen = 0;
  const u32 epoch = g_stageEpoch.load(std::memory_order_relaxed);
  std::lock_guard lock(bd::gpu::state().mutex);
  auto &visibility = bd::gpu::ReflectionVisibility::Get();
  if (epoch != seen || (g_cameraCut && g_cameraCut()))
    visibility.Reset();
  seen = epoch;
  if (visibility.Hidden(texture))
    enabled.u64 = 0;
}
REX_MIDASM_AT(bdPlaneReflectVisibleHook, kbdPlaneReflectVisibleHook, after, r31,
              r10);

REX_MIDASM_HOOK(bdReflectionSurfaceTagHook, (u32 surfaceVA)) {
  auto *surface =
      bd::gpu::HostResourceHeap::FromGuest<bd::gpu::GuestTexture>(surfaceVA);
  if (surface)
    surface->reflection = true;
}
REX_MIDASM_AT(bdReflectionSurfaceTagHook, kbdReflectionSurfaceTagHook_1, after,
              r3);
REX_MIDASM_AT(bdReflectionSurfaceTagHook, kbdReflectionSurfaceTagHook_2, after,
              r3);

REX_MIDASM_HOOK(bdReflectionTextureSeedHook, (u32 textureVA)) {
  auto *texture =
      bd::gpu::HostResourceHeap::FromGuest<bd::gpu::GuestTexture>(textureVA);
  if (!texture)
    return;
  texture->reflection = true;
  bd::gpu::Video::ClearTexture(texture, bd::gpu::kOpaqueBlackArgb);
}
REX_MIDASM_AT(bdReflectionTextureSeedHook, kbdReflectionTextureSeedHook_1,
              after, r3);
REX_MIDASM_AT(bdReflectionTextureSeedHook, kbdReflectionTextureSeedHook_2,
              after, r3);

// The light frustum is world-space and receivers sample by UV, so a larger map
// is just finer with no shader change.
REX_MIDASM_HOOK(bdShadowResolutionScaleHook, (PPCRegister &r3, PPCRegister &r4)) {
  const u32 d = static_cast<u32>(bd::cvars::Get().shadow_dimension.Get());
  r3.u32 = d;
  r4.u32 = d;
  bd::gpu::SurfaceRegistry::ExemptNext(d, d);
}
REX_MIDASM_AT(bdShadowResolutionScaleHook, kbdShadowResolutionScaleHook_1,
              before, r3, r4);
REX_MIDASM_AT(bdShadowResolutionScaleHook, kbdShadowResolutionScaleHook_2,
              before, r3, r4);

// The cube shadow depth surface is created at its own size.
REX_MIDASM_HOOK(bdShadowTargetExemptHook, (u32 width, u32 height)) {
  bd::gpu::SurfaceRegistry::ExemptNext(width, height);
}
REX_MIDASM_AT(bdShadowTargetExemptHook, kbdShadowTargetExemptHook, before, r3,
              r4);

// The subsurface scattering prepass color and depth targets, created every
// frame, take the render rate here and the host scale in SurfaceRegistry.
REX_MIDASM_HOOK(bdSsScatterPrepassSizeHook, (PPCRegister &r3, PPCRegister &r4)) {
  u32 w = 0;
  u32 h = 0;
  SsScatterPrepassSize(w, h);
  r3.u32 = w;
  r4.u32 = h;
}
REX_MIDASM_AT(bdSsScatterPrepassSizeHook, kbdSsScatterPrepassSizeHook_1, before,
              r3, r4);
REX_MIDASM_AT(bdSsScatterPrepassSizeHook, kbdSsScatterPrepassSizeHook_2, before,
              r3, r4);

// The scattering texture starts at the prepass's 16:9 shape in place of
// 256x256, and takes the host scale on its first resolve.
REX_MIDASM_HOOK(bdSsScatterTextureSizeHook, (PPCRegister &r3, PPCRegister &r4)) {
  r3.u32 = kSsScatterPrepassWidth;
  r4.u32 = kSsScatterPrepassHeight;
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
  SsScatterPrepassSize(w, h);
  bd::gpu::Video::ResizeTexture(texture, w, h);
}
REX_MIDASM_AT(bdSsScatterTextureResizeHook, kbdSsScatterTextureResizeHook,
              before, r6);

// The composite blur scale c27.y, stored at 4(r11) just above. The composite
// squares it to size the circle of confusion it picks a blur LOD with, so the
// square root of the wanted intensity is what makes half the setting read as
// half the blur.
REX_MIDASM_HOOK(bdDOFStrengthScaleHook, (ShaderConstant_t * constant)) {
  const f64 strength = bd::cvars::Get().dof_strength.Get();
  if (strength >= 1.0)
    return;
  if (!constant)
    return;
  constant->y =
      static_cast<f32>(static_cast<f32>(constant->y) * std::sqrt(strength));
}
REX_MIDASM_AT(bdDOFStrengthScaleHook, kbdDOFStrengthScaleHook, after, r11);

REX_MIDASM_HOOK(bdGaussianBlurTapStepHook, (PPCRegister &f0, PPCRegister &f13, u32 blur)) {
  if (blur == addr::kSsScatterBlur)
    PinScatterBlurTapStep(f0, f13);
  else
    ScaleBlurTapStep(f0, f13, 1.0);
}
REX_MIDASM_AT(bdGaussianBlurTapStepHook, kbdGaussianBlurTapStepHook, before, f0,
              f13, r28);

REX_MIDASM_HOOK(bdBloomBlurTapStepHook, (PPCRegister &f0, PPCRegister &f13)) {
  ScaleBlurTapStep(f0, f13, BloomTargetScale());
}
REX_MIDASM_AT(bdBloomBlurTapStepHook, kbdBloomBlurTapStepHook, before, f0, f13);

REX_MIDASM_HOOK(bdBloomTargetSizeHook, (PPCRegister &r4, PPCRegister &r5)) {
  ScaleTargetDims(r4, r5, BloomTargetScale());
}
REX_MIDASM_AT(bdBloomTargetSizeHook, kbdBloomTargetSizeHook_1, after, r4, r5);
REX_MIDASM_AT(bdBloomTargetSizeHook, kbdBloomTargetSizeHook_2, after, r4, r5);

REX_MIDASM_HOOK(bdBloomPoolInvalidateHook, (u32 owner)) {
  if (BloomQualityChanged(owner))
    InvalidatePoolKeys(bd::mem::at<PosteffectManager_t>(owner));
}
REX_MIDASM_AT(bdBloomPoolInvalidateHook, kbdBloomPoolInvalidateHook, before,
              r31);

// The fountain water object authors c51.w = 1000 and bd_water_ps computes
// color = 2*c51.w*lit, so a glint reaches ~5748 HDR. 1.0 matches the milder
// sibling water object.
REX_MIDASM_HOOK(bdWaterSpecIntensityClampHook,
                (const ShaderConstantFlush_t *d)) {
  constexpr float ceiling = 1.0f;
  if (!d)
    return;
  if ((static_cast<u32>(d->flags) & kFlushPixelShader) == 0)
    return;
  const u32 startReg = d->startRegister;
  const u32 endReg = d->endRegister;
  if (startReg > kWaveParams1Register || endReg <= kWaveParams1Register)
    return;
  const u32 data = d->data;
  if (!data)
    return;
  auto *c = bd::mem::at<ShaderConstant_t>(
      data + (kWaveParams1Register - startReg) *
                 static_cast<u32>(sizeof(ShaderConstant_t)));
  if (c && static_cast<float>(c->w) > static_cast<float>(ceiling)) {
    c->w = static_cast<float>(ceiling);
  }
}
REX_MIDASM_AT(bdWaterSpecIntensityClampHook, kbdWaterSpecIntensityClampHook_1,
              before, r3);
REX_MIDASM_AT(bdWaterSpecIntensityClampHook, kbdWaterSpecIntensityClampHook_2,
              before, r3);

// The NDC->UV half-scale is always 0.5, but the guest derives it as
// sceneRT.dim/1280x720*0.5, so every resolution setting leaks into screen-space
// FX. Pixel stage only: Toon/Fur/caustics/cloud author VS reg50 as their own
// per-object data. The hook runs right before the writer ORs its group into
// m_Mask[1], so the pin rides the same upload.
REX_MIDASM_HOOK(bdCameraRefractionUvScaleHook, (bd::gpu::D3DDevice * dev)) {
  if (!dev)
    return;
  be_f32 *ps = dev->psFloatConstants[kScreenUVScaleReg];
  ps[0] = 0.5f;
  ps[1] = 0.5f;
}
REX_MIDASM_AT(bdCameraRefractionUvScaleHook, kbdCameraRefractionUvScaleHook_1,
              before, r11);
REX_MIDASM_AT(bdCameraRefractionUvScaleHook, kbdCameraRefractionUvScaleHook_2,
              before, r11);

// The motion blur PS clamps its sample UV to [0.01, 0.99], an inset that hid
// under X360 TV overscan. Its UV is the quad's own position attribute, so the
// inset cannot be applied independently of coverage, so +/-0.98 (= 2*0.99-1)
// puts the visible edge exactly on the clamp bound. r5 is the vertex buffer.
REX_MIDASM_HOOK(bdMotionBlurQuadInsetHook, (MotionBlurVertex_t * vertices)) {
  if (!vertices)
    return;
  for (u32 i = 0; i < kMotionBlurQuadVertices; ++i) {
    MotionBlurVertex_t &v = vertices[i];
    v.x = static_cast<float>(v.x) * 0.98f;
    v.y = static_cast<float>(v.y) * 0.98f;
  }
}
REX_MIDASM_AT(bdMotionBlurQuadInsetHook, kbdMotionBlurQuadInsetHook, before,
              r5);

// The engine drops a 2D prim with no trace when the Visual::Tag frame pool has
// under 0x25A00 bytes free, which is indistinguishable from a task never
// submitting one. f31 is the prim's z.
REX_MIDASM_HOOK(bdPrimBeginDropWarnHook, (f64 z)) {
  static u32 dropCount = 0;
  ++dropCount;
  if (dropCount <= 16 || (dropCount & 0x3FF) == 0)
    REXBD_WARN("bdPrimBegin: 2D prim dropped (z={}, {} total this session)",
            z, dropCount);
}
REX_MIDASM_AT(bdPrimBeginDropWarnHook, kbdPrimBeginDropWarnHook, before, f31);

// All 300 NTSC blocks across BD's shipped db_posteffect records are Enable 0,
// so the only place the scanline offset fires is the Battle Viewer.
REX_MIDASM_BRANCH(bdNtscFilterNoiseDisableHook, ()) {
  return !bd::cvars::Get().ntsc_filter.Get();
}
REX_MIDASM_AT(bdNtscFilterNoiseDisableHook, kbdNtscFilterNoiseDisableHook,
              before, kbdNtscFilterNoiseDisableHook_Target);
