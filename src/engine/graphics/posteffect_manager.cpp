/**
 * @file    engine/graphics/posteffect_manager.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "engine/graphics/posteffect_manager.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>

#include <rex/ppc/context.h>
#include <rex/ppc/midasm.h>
#include <rex/types.h>

#include "core/cvar_table.h"
#include "core/settings.h"
#include "engine/graphics/ssscattering_object.h"
#include "engine/graphics/visual_object.h"
#include "engine/graphics/visual_render.h"
#include "gpu/gpu.h"

namespace bd::engine {

namespace {

// The quad the motion blur pass hands bdDrawPrimitive.
struct MotionBlurVertex_t {
  /* 0x00 */ be_f32 x;
  /* 0x04 */ be_f32 y;
  /* 0x08 */ u8 unk_0x08[0x28 - 0x08];
};
REX_STATIC_ASSERT_SIZE(MotionBlurVertex_t, 0x28);

constexpr u32 kMotionBlurQuadVertices = 4;

bool BloomQualityChanged(u32 owner) {
  static std::unordered_map<u32, BloomQuality> applied;
  static u32 seen = 0;
  VisualObject::ClearOnStageChange(applied, seen);
  const BloomQuality quality =
      static_cast<BloomQuality>(cvars::Get().bloom_quality.Get());
  auto &entry = applied.try_emplace(owner, quality).first->second;
  if (entry == quality)
    return false;
  entry = quality;
  return true;
}

// The step is a constant over the target's logical dims, so a host scale of
// kx by ky spreads each tap over kx by ky host pixels. Off 16:9 that stretches
// the kernel by kx / ky, so the width is folded back to the height's scale.
void ScaleBlurTapStep(PPCRegister &w, PPCRegister &h, f64 grown) {
  f32 kx = 1.0f;
  f32 ky = 1.0f;
  gpu::Output::HostScale(kx, ky);
  const f64 aspect = static_cast<f64>(kx) / static_cast<f64>(ky);
  const f64 s = VisualRender::SceneRenderScale() * grown;
  if (s == 1.0 && aspect == 1.0)
    return;
  w.f64 = w.f64 * aspect / s;
  h.f64 /= s;
}

void ScaleTargetDims(PPCRegister &w, PPCRegister &h, f64 s) {
  if (s == 1.0)
    return;
  w.u32 = std::max(1u, static_cast<u32>(w.u32 * s));
  h.u32 = std::max(1u, static_cast<u32>(h.u32 * s));
}

} // namespace

f64 PosteffectManager::BloomTargetScale() {
  switch (static_cast<BloomQuality>(cvars::Get().bloom_quality.Get())) {
  case BloomQuality::Low:
    return 0.5;
  case BloomQuality::Medium:
    return 1.0;
  case BloomQuality::High:
    break;
  }
  return 2.0;
}

void PosteffectManager::UpdateBloomPool() {
  if (!BloomQualityChanged(address_))
    return;
  auto *self = Self<PosteffectManager_t>();
  if (!self)
    return;
  for (BloomPoolEntry_t &entry : self->bloomPool) {
    entry.width = 0;
    entry.height = 0;
  }
}

} // namespace bd::engine

// The composite blur scale c27.y, stored at 4(r11) just above. The composite
// squares it to size the circle of confusion it picks a blur LOD with, so the
// square root of the wanted intensity is what makes half the setting read as
// half the blur.
REX_MIDASM_HOOK(bdDOFStrengthScaleHook,
                (bd::engine::ShaderConstant_t *constant)) {
  const f64 strength = bd::cvars::Get().dof_strength.Get();
  if (strength >= 1.0)
    return;
  if (!constant)
    return;
  constant->y =
      static_cast<f32>(static_cast<f32>(constant->y) * std::sqrt(strength));
}
REX_MIDASM_AT(bdDOFStrengthScaleHook, kbdDOFStrengthScaleHook, after, r11);

REX_MIDASM_HOOK(bdGaussianBlurTapStepHook,
                (PPCRegister &f0, PPCRegister &f13, u32 blur)) {
  if (bd::engine::SsScatteringObject::IsBlur(blur))
    bd::engine::SsScatteringObject::PinBlurTapStep(f0.f64, f13.f64);
  else
    bd::engine::ScaleBlurTapStep(f0, f13, 1.0);
}
REX_MIDASM_AT(bdGaussianBlurTapStepHook, kbdGaussianBlurTapStepHook, before, f0,
              f13, r28);

REX_MIDASM_HOOK(bdBloomBlurTapStepHook, (PPCRegister &f0, PPCRegister &f13)) {
  bd::engine::ScaleBlurTapStep(
      f0, f13, bd::engine::PosteffectManager::BloomTargetScale());
}
REX_MIDASM_AT(bdBloomBlurTapStepHook, kbdBloomBlurTapStepHook, before, f0, f13);

REX_MIDASM_HOOK(bdBloomTargetSizeHook, (PPCRegister &r4, PPCRegister &r5)) {
  bd::engine::ScaleTargetDims(
      r4, r5, bd::engine::PosteffectManager::BloomTargetScale());
}
REX_MIDASM_AT(bdBloomTargetSizeHook, kbdBloomTargetSizeHook_1, after, r4, r5);
REX_MIDASM_AT(bdBloomTargetSizeHook, kbdBloomTargetSizeHook_2, after, r4, r5);

REX_MIDASM_HOOK(bdBloomPoolInvalidateHook, (u32 owner)) {
  bd::engine::PosteffectManager(owner).UpdateBloomPool();
}
REX_MIDASM_AT(bdBloomPoolInvalidateHook, kbdBloomPoolInvalidateHook, before,
              r31);

// The motion blur PS clamps its sample UV to [0.01, 0.99], an inset that hid
// under X360 TV overscan. Its UV is the quad's own position attribute, so the
// inset cannot be applied independently of coverage, so +/-0.98 (= 2*0.99-1)
// puts the visible edge exactly on the clamp bound. r5 is the vertex buffer.
REX_MIDASM_HOOK(bdMotionBlurQuadInsetHook,
                (bd::engine::MotionBlurVertex_t *vertices)) {
  if (!vertices)
    return;
  for (u32 i = 0; i < bd::engine::kMotionBlurQuadVertices; ++i) {
    bd::engine::MotionBlurVertex_t &v = vertices[i];
    v.x = static_cast<f32>(v.x) * 0.98f;
    v.y = static_cast<f32>(v.y) * 0.98f;
  }
}
REX_MIDASM_AT(bdMotionBlurQuadInsetHook, kbdMotionBlurQuadInsetHook, before,
              r5);

// BD's .pst files enable the NTSC filter on dg29_01, dg29_02 and dg29_07. This
// zeroes the random offset its PS bends scanlines by, which leaves the PS only
// its average of the four neighboring pixels.
REX_MIDASM_BRANCH(bdNtscFilterNoiseDisableHook, ()) {
  return !bd::cvars::Get().ntsc_filter.Get();
}
REX_MIDASM_AT(bdNtscFilterNoiseDisableHook, kbdNtscFilterNoiseDisableHook,
              before, kbdNtscFilterNoiseDisableHook_Target);
