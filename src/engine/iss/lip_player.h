/**
 * @file    engine/iss/lip_player.h
 * @brief   The engine's LipPlayer, which turns a voice clip's level track into
 *          mouth shapes for event scenes.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <cstddef>

#include <rex/kernel/types/memory.h>
#include <rex/types.h>

namespace bd::engine {

struct LipRecord_t {
  /* 0x00 */ u8 unk_0x00[0x04];
  /* 0x04 */ be_i32 viseme;
  /* 0x08 */ be_i32 level;
  /* 0x0C */ u8 unk_0x0C[0x04];
};
static_assert(offsetof(LipRecord_t, viseme) == 0x04);
static_assert(offsetof(LipRecord_t, level) == 0x08);
REX_STATIC_ASSERT_SIZE(LipRecord_t, 0x10);

struct LipClip_t {
  /* 0x00 */ rex::kernel::be_ptr<LipRecord_t> records;
  /* 0x04 */ u8 unk_0x04[0x44 - 0x04];
  /* 0x44 */ be_u32 recordCount;
};
static_assert(offsetof(LipClip_t, recordCount) == 0x44);
REX_STATIC_ASSERT_SIZE(LipClip_t, 0x48);

// The object a LipPlayer drives. Its class has no name in the binary yet.
struct LipOwner_t {
  /* 0x000 */ u8 unk_0x000[0x83C];
  /* 0x83C */ be_f32 blend;
};
static_assert(offsetof(LipOwner_t, blend) == 0x83C);
REX_STATIC_ASSERT_SIZE(LipOwner_t, 0x840);

struct LipPlayer_t {
  /* 0x00 */ be_u32 state;
  /* 0x04 */ rex::kernel::be_ptr<LipClip_t> clip;
  /* 0x08 */ be_f32 cursor;
  /* 0x0C */ u8 unk_0x0C[0x30 - 0x0C];
  /* 0x30 */ u8 viseme;
  /* 0x31 */ u8 prevViseme;
  /* 0x32 */ u8 unk_0x32[0x34 - 0x32];
  /* 0x34 */ be_f32 amp;
  /* 0x38 */ u8 unk_0x38[0x50 - 0x38];
  /* 0x50 */ rex::kernel::be_ptr<LipOwner_t> owner;

  // The engine steps amp through a 5 dB staircase of the level track. This
  // swaps that gain for one continuous in level and blended between the two
  // records the cursor sits between.
  void SmoothAmp();
};
static_assert(offsetof(LipPlayer_t, cursor) == 0x08);
static_assert(offsetof(LipPlayer_t, viseme) == 0x30);
static_assert(offsetof(LipPlayer_t, prevViseme) == 0x31);
static_assert(offsetof(LipPlayer_t, amp) == 0x34);
static_assert(offsetof(LipPlayer_t, owner) == 0x50);
REX_STATIC_ASSERT_SIZE(LipPlayer_t, 0x54);

} // namespace bd::engine
