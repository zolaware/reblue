/**
 * @file    engine/visual_object.h
 * @brief   The engine's VisualObject, the model instance the loader and the
 *          bone update both work on.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <cstddef>

#include <rex/types.h>

namespace bd::engine {

// boneStack is the head of the bone matrix double buffer, which the engine
// takes by address.
struct VisualObject_t {
  /* 0x0000 */ u8 _pad0000[0x740];
  /* 0x0740 */ be_i32 renderPass;
  /* 0x0744 */ u8 _pad0744[0x74C - 0x744];
  /* 0x074C */ be_i32 boneCount;
  /* 0x0750 */ u8 _pad0750[0x954 - 0x750];
  /* 0x0954 */ be_f32 matrix[16];
  /* 0x0994 */ u8 _pad0994[0xA48 - 0x994];
  /* 0x0A48 */ u8 boneStack[0x20];
  /* 0x0A68 */ u8 _pad0A68[0xBB8 - 0xA68];
  /* 0x0BB8 */ be_i32 baseTechnique;
  /* 0x0BBC */ u8 _pad0BBC[0x1228 - 0xBBC];
};
static_assert(offsetof(VisualObject_t, renderPass) == 0x740);
static_assert(offsetof(VisualObject_t, boneCount) == 0x74C);
static_assert(offsetof(VisualObject_t, matrix) == 0x954);
static_assert(offsetof(VisualObject_t, boneStack) == 0xA48);
static_assert(offsetof(VisualObject_t, baseTechnique) == 0xBB8);
static_assert(sizeof(VisualObject_t) == 0x1228);

struct VisualUVAnimEntry_t {
  /* 0x00 */ u8 _pad00[0x1C];
  /* 0x1C */ be_f32 offsetU;
  /* 0x20 */ be_f32 offsetV;
  /* 0x24 */ u8 _pad24[0x98 - 0x24];
};
static_assert(offsetof(VisualUVAnimEntry_t, offsetU) == 0x1C);
static_assert(offsetof(VisualUVAnimEntry_t, offsetV) == 0x20);
static_assert(sizeof(VisualUVAnimEntry_t) == 0x98);

} // namespace bd::engine
