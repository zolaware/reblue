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

struct ShaderConstant_t {
  be_f32 x;
  be_f32 y;
  be_f32 z;
  be_f32 w;
};
REX_STATIC_ASSERT_SIZE(ShaderConstant_t, 0x10);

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
  // The scene view's render rate, 1 when it is unset.
  static f32 SceneRenderScale();
  bool SetRenderRate(f32 v);
  bool SetFSAA(bool on);
  // Whether the sun shadow pass draws its render list.
  bool DrawsShadowList() const;

  // The HUD anchor tracks, defined in visual_render.cpp.
  struct HostState;

  static void PruneAnchors(const FrameInterp::Lock &);

  // Every HUD anchor starts over at its live point. Takes the lock.
  static void DropAnchors();

  // Once at startup. Hands the renderer the engine state it reads.
  static void Init();

  // Before the title launches.
  static void AttachTitle();

  // After the title unloaded. Clears the HUD anchor tracks without touching
  // game memory.
  static void DetachTitle();
};

} // namespace bd::engine
