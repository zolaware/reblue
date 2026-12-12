/**
 * @file    engine/graphics/light_system.h
 * @brief   The engine's light system: the fixed light table, its changed list
 *          and the snapshot the render thread reads.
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

inline constexpr u32 kLightMaxEntries = 300;
inline constexpr u32 kLightValueFloats = 8;

struct LightEntry_t {
  /* 0x00 */ be_u32 flags;
  /* 0x04 */ u8 unk_0x04[0x14 - 0x04];
  /* 0x14 */ be_f32 pos[3];
  /* 0x20 */ u8 unk_0x20[0x2C - 0x20];
  /* 0x2C */ be_f32 color[3];
  /* 0x38 */ u8 unk_0x38[0x40 - 0x38];
  /* 0x40 */ be_f32 luminance;
  /* 0x44 */ u8 unk_0x44[0x48 - 0x44];
  /* 0x48 */ be_f32 intensity;

  // pos, color, luminance and intensity, the values an effect light steps.
  void Values(float out[kLightValueFloats]) const;
  void SetValues(const float in[kLightValueFloats]);
};
static_assert(offsetof(LightEntry_t, pos) == 0x14);
static_assert(offsetof(LightEntry_t, color) == 0x2C);
static_assert(offsetof(LightEntry_t, luminance) == 0x40);
static_assert(offsetof(LightEntry_t, intensity) == 0x48);
REX_STATIC_ASSERT_SIZE(LightEntry_t, 0x4C);

// The light table, its changed list and the counts of both. The snapshot half
// is the copy bdLightListUpdateSnapshot takes at the start of each frame.
struct LightHalf_t {
  /* 0x0000 */ LightEntry_t entries[kLightMaxEntries];
  /* 0x5910 */ be_u32 count;
  /* 0x5914 */ be_u32 changed[kLightMaxEntries];
  /* 0x5DC4 */ be_u32 changedCount;
};
static_assert(offsetof(LightHalf_t, count) == 0x5910);
static_assert(offsetof(LightHalf_t, changed) == 0x5914);
static_assert(offsetof(LightHalf_t, changedCount) == 0x5DC4);
REX_STATIC_ASSERT_SIZE(LightHalf_t, 0x5DC8);

// shadowIndex is a thread double buffer: the game thread reads and writes slot
// 0 and the render thread slot 1.
struct LightSystem_t {
  /* 0x0000 */ u8 unk_0x0000[0x08];
  /* 0x0008 */ LightHalf_t live;
  /* 0x5DD0 */ LightHalf_t snapshot;
  /* 0xBB98 */ u8 unk_0xBB98[0xBB9C - 0xBB98];
  /* 0xBB9C */ be_i32 shadowIndex[2];
};
static_assert(offsetof(LightSystem_t, live) == 0x08);
static_assert(offsetof(LightSystem_t, snapshot) == 0x5DD0);
static_assert(offsetof(LightSystem_t, shadowIndex) == 0xBB9C);
REX_STATIC_ASSERT_SIZE(LightSystem_t, 0xBBA4);

class LightSystem {
public:
  // The effect light histories, defined in light_system.cpp.
  struct HostState;

  // Clears the changed flag of every light on the changed list and empties
  // the list, once per tick. The snapshot hook keeps the list for the frames
  // between ticks.
  static void ClearChangedList();

  // Before the title launches.
  static void AttachTitle();

  // After the title unloaded. Clears every history without touching game
  // memory.
  static void DetachTitle();
};

} // namespace bd::engine
