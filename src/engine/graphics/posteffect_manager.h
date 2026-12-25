/**
 * @file    engine/graphics/posteffect_manager.h
 * @brief   mcl::posteffect_manager, which draws the post filters and holds the
 *          bloom targets.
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

class PosteffectManager : public Object {
public:
  PosteffectManager() = default;
  explicit PosteffectManager(u32 address) : Object(address) {}

  static f64 BloomTargetScale();

  // Zeroes the size of each bloom pool entry after a Bloom Quality change,
  // which makes Render create the targets again. Render thread.
  void UpdateBloomPool();
};

} // namespace bd::engine
