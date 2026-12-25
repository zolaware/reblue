/**
 * @file    engine/graphics/plane_reflect_info.cpp
 * @brief   The size, visibility and first clear of a stage's plane reflection.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include <algorithm>
#include <cstddef>
#include <unordered_map>

#include <rex/memory/mapped_ptr.h>
#include <rex/ppc/context.h>
#include <rex/ppc/midasm.h>
#include <rex/types.h>

#include "core/cvar_table.h"
#include "core/settings.h"
#include "engine/graphics/frame_clock.h"
#include "engine/graphics/frame_interp.h"
#include "engine/graphics/visual_object.h"
#include "engine/graphics/visual_render.h"
#include "gpu/gpu.h"

namespace {

// Visual::PlaneReflectInfo, a water object's planar reflection. Only the fields
// read are named.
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

} // namespace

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

  const bd::ReflectionQuality quality = static_cast<bd::ReflectionQuality>(
      bd::cvars::Get().reflection_quality.Get());
  if (quality != bd::ReflectionQuality::Low) {
    constexpr u32 kMediumGrowth = 2;
    const u32 scene_w =
        static_cast<u32>(bd::gpu::kDesignCanvasWidth *
                         bd::engine::VisualRender::SceneRenderScale()) &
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
  bd::engine::VisualObject::ClearOnStageChange(forced, seen);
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
  static u32 seen = 0;
  const u32 epoch = bd::engine::VisualObject::StageEpoch();
  // Cuts are detected only while the camera interpolates.
  const bool reset = epoch != seen || !bd::engine::InterpolationActive() ||
                     bd::engine::FrameInterp::Get().CutThisTick();
  seen = epoch;
  if (bd::gpu::ReflectionVisibility::Hidden(
          renders ? u32(info->texture) : 0u, reset))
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
