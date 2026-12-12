/**
 * @file    engine/graphics/visual_render.h
 * @brief   Visual::Render, which owns the screen dimensions every render
 *          target derives from, the brightness and screen position mirrors,
 *          and the scene render scale.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#pragma once

#include <cstddef>

#include <rex/types.h>

#include "engine/graphics/frame_interp.h"
#include "engine/object.h"

namespace bd::engine {

// Visual::PlaneReflectInfo, a water object's planar reflection record. Only the
// fields read are named.
struct PlaneReflectInfo_t {
  u8 _pad00[0x0C];
  be_u32 texture;
  u8 _pad10[0xA4 - 0x10];
  be_f32 scale;
  be_i32 width;
  be_i32 height;
  u8 _padB0[0x114 - 0xB0];
  be_f32 lastScale;
};
static_assert(offsetof(PlaneReflectInfo_t, texture) == 0x0C);
static_assert(offsetof(PlaneReflectInfo_t, scale) == 0xA4);
static_assert(offsetof(PlaneReflectInfo_t, width) == 0xA8);
static_assert(offsetof(PlaneReflectInfo_t, height) == 0xAC);
static_assert(offsetof(PlaneReflectInfo_t, lastScale) == 0x114);
REX_STATIC_ASSERT_SIZE(PlaneReflectInfo_t, 0x118);

// Visual::ShadowMapInfo. IDA's 0x1A0 is a lower bound. Only the fields read are
// named. In the first entry, texture2 is the subsurface scattering texture the
// prepass resolves into.
struct ShadowMapInfo_t {
  u8 _pad00[0x0C];
  be_u32 texture;
  be_u32 texture2;
};
static_assert(offsetof(ShadowMapInfo_t, texture) == 0x0C);
static_assert(offsetof(ShadowMapInfo_t, texture2) == 0x10);

class VisualRender : public Object {
public:
  VisualRender() = default;
  explicit VisualRender(u32 address) : Object(address) {}

  static VisualRender Get();

  static constexpr u32 kBrightnessChannels = 3;

  f32 ScreenW() const;
  bool SetBrightness(u32 channel, f32 v);
  bool SetScreenPosX(f32 v);
  bool SetScreenPosY(f32 v);
  bool SetSafeRate(f32 v);
  f32 RenderRate() const;
  bool SetRenderRate(f32 v);
  bool SetFSAA(bool on);

  // The HUD anchor tracks, defined in visual_render.cpp.
  struct HostState;

  static void PruneAnchors(const FrameInterp::Lock &);

  // Before the title launches.
  static void AttachTitle();

  // After the title unloaded. Clears the HUD anchor tracks without touching
  // game memory.
  static void DetachTitle();
};

} // namespace bd::engine
