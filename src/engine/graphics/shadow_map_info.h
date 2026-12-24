/**
 * @file    engine/graphics/shadow_map_info.h
 * @brief   Visual::ShadowMapInfo, the shadow camera and map of the sun and the
 *          spot lights. The sun's map is held still while the camera moves,
 *          and a sharper near map is drawn around the player.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <cstddef>

#include <rex/types.h>

#include "engine/object.h"

namespace bd::engine {

// Visual::ShadowMapInfo. IDA's 0x1A0 is a lower bound. In the first entry,
// texture2 is the subsurface scattering texture the prepass resolves into.
struct ShadowMapInfo_t {
  /* 0x000 */ u8 _pad000[0x0C];
  /* 0x00C */ be_u32 texture;
  /* 0x010 */ be_u32 texture2;
  /* 0x014 */ be_f32 sunAngles[2];
  /* 0x01C */ u8 _pad01C[0x28 - 0x1C];
  // Where the sun branch centers the map: the camera's look-at point, pushed
  // along the camera's view.
  /* 0x028 */ be_f32 center[3];
  /* 0x034 */ u8 _pad034[0x44 - 0x34];
  // Row-vector, orthographic for the sun.
  /* 0x044 */ be_f32 view[16];
  /* 0x084 */ be_f32 projection[16];
  /* 0x0C4 */ u8 _pad0C4[0x128 - 0xC4];
  /* 0x128 */ u8 directional;
  /* 0x129 */ u8 _pad129[0x12C - 0x129];
  // Mode 2 with an object set aims the map at that object.
  /* 0x12C */ be_u32 focusMode;
  /* 0x130 */ be_u32 focusObject;
  /* 0x134 */ u8 _pad134[0x140 - 0x134];
  // ShadowCenterShiftK: the push from the look-at point is at most this times
  // 100 world units. It shrinks with a factor of the camera's angle and, below
  // 200 units, with the camera's distance from the look-at point. Its
  // direction takes x and z from the look-at point minus the eye, but y from
  // the look-at point's own height.
  /* 0x140 */ be_f32 centerShiftK;
  // ShadowEraseProjSize, ShadowEraseTargetBand and ShadowEraseCenterBand. A
  // caster smaller than the first on the map is left out when it is farther
  // than the two bands from the target and from the map's center. The bands are
  // squared distances on the map.
  /* 0x144 */ be_f32 eraseProjSize;
  /* 0x148 */ be_f32 eraseTargetBand;
  /* 0x14C */ be_f32 eraseCenterBand;
  /* 0x150 */ be_f32 eraseTarget[2];
  /* 0x158 */ u8 _pad158[0x1A0 - 0x158];
};
static_assert(offsetof(ShadowMapInfo_t, texture) == 0x0C);
static_assert(offsetof(ShadowMapInfo_t, texture2) == 0x10);
static_assert(offsetof(ShadowMapInfo_t, sunAngles) == 0x14);
static_assert(offsetof(ShadowMapInfo_t, center) == 0x28);
static_assert(offsetof(ShadowMapInfo_t, view) == 0x44);
static_assert(offsetof(ShadowMapInfo_t, projection) == 0x84);
static_assert(offsetof(ShadowMapInfo_t, directional) == 0x128);
static_assert(offsetof(ShadowMapInfo_t, focusMode) == 0x12C);
static_assert(offsetof(ShadowMapInfo_t, focusObject) == 0x130);
static_assert(offsetof(ShadowMapInfo_t, centerShiftK) == 0x140);
static_assert(offsetof(ShadowMapInfo_t, eraseProjSize) == 0x144);
static_assert(offsetof(ShadowMapInfo_t, eraseTargetBand) == 0x148);
static_assert(offsetof(ShadowMapInfo_t, eraseCenterBand) == 0x14C);
static_assert(offsetof(ShadowMapInfo_t, eraseTarget) == 0x150);
REX_STATIC_ASSERT_SIZE(ShadowMapInfo_t, 0x1A0);

class ShadowMapInfo : public Object {
public:
  ShadowMapInfo() = default;
  explicit ShadowMapInfo(u32 address) : Object(address) {}

  // The sun's, the first of the projector map infos.
  static ShadowMapInfo Sun();

  // Whether the last sun view built is the held one, which the frame
  // interpolation leaves alone.
  static bool Stabilized();

  // Once at startup. Follows the shadow settings and the stage loads.
  static void Init();

  // Before the title launches.
  static void AttachTitle();

  // After the title unloaded. Resets the near map and the held views without
  // touching game memory.
  static void DetachTitle();

  // The hooks' state, defined in shadow_map_info.cpp.
  struct HostState;
};

} // namespace bd::engine
