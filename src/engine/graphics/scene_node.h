/**
 * @file    engine/graphics/scene_node.h
 * @brief   The world matrices the engine's scene nodes and draw records submit,
 *          served at the frame's alpha.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <cstddef>

#include <rex/types.h>

#include "engine/graphics/frame_interp.h"

namespace bd::engine {

// One deferred draw, replayed by bdDrawRecordListReplay.
struct DrawRecord_t {
  /* 0x000 */ u8 unk_0x000[0x10];
  /* 0x010 */ be_f32 worldMatrix[16];
  /* 0x050 */ u8 unk_0x050[0xFC - 0x50];
  /* 0x0FC */ be_u32 part;
  /* 0x100 */ u8 unk_0x100[0x110 - 0x100];
  /* 0x110 */ be_u32 visualObject;
  /* 0x114 */ u8 unk_0x114[0x118 - 0x114];
  /* 0x118 */ be_u16 range[3];
  /* 0x11E */ u8 unk_0x11E[0x120 - 0x11E];

  // One key for the same draw on every tick, in whichever draw record it sits.
  u64 Key() const {
    u64 h = 1469598103934665603ull;
    const auto mix = [&h](u32 v) { h = (h ^ v) * 1099511628211ull; };
    mix(visualObject);
    mix(part);
    for (const be_u16 &r : range)
      mix(r);
    return (1ull << 61) | (h >> 3);
  }
};
static_assert(offsetof(DrawRecord_t, worldMatrix) == 0x010);
static_assert(offsetof(DrawRecord_t, part) == 0x0FC);
static_assert(offsetof(DrawRecord_t, visualObject) == 0x110);
static_assert(offsetof(DrawRecord_t, range) == 0x118);
REX_STATIC_ASSERT_SIZE(DrawRecord_t, 0x120);

class SceneNode {
public:
  // The world matrix snapshots and the keys that name them, defined in
  // scene_node.cpp.
  struct HostState;

  // Points world at a blended copy of the matrix it names when one is due.
  // Takes the lock.
  static void ServeWorldMatrix(u32 &world);

  static void Prune(const FrameInterp::Lock &);

  // Before the title launches.
  static void AttachTitle();

  // After the title unloaded. Clears every snapshot without touching game
  // memory.
  static void DetachTitle();
};

} // namespace bd::engine
