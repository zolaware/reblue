/**
 * @file    engine/sound/sfx.h
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 * @license     BSD 3-Clause - see LICENSE
 */

#pragma once

#include <cstddef>
#include <string>
#include <string_view>

#include <rex/types.h>

namespace bd::engine {

struct SoundListRecord_t {
  /* 0x00 */ char cue[0x40];
  /* 0x40 */ char cueBank[0x40];
  /* 0x80 */ char waveBank[0x40];
  /* 0xC0 */ be_u32 streaming;
  /* 0xC4 */ be_i32 reverb;
  /* 0xC8 */ u8 unk_0xC8;
  /* 0xC9 */ u8 _padC9[3];
};
static_assert(offsetof(SoundListRecord_t, cueBank) == 0x40);
static_assert(offsetof(SoundListRecord_t, streaming) == 0xC0);
static_assert(offsetof(SoundListRecord_t, unk_0xC8) == 0xC8);
REX_STATIC_ASSERT_SIZE(SoundListRecord_t, 0xCC);

class SoundEffect {
public:
  static constexpr u32 kOpen = 0;
  static constexpr u32 kCancel = 1;
  static constexpr u32 kDisabled = 2;
  static constexpr u32 kCursor = 3;
  static constexpr u32 kToggle = 4;

  static constexpr u32 kNoCue = ~0u;
  static constexpr size_t kCueChars = 64;

  static void Play(u32 id);

  static u32 CueId(std::string_view cue);
  static bool PlayCueId(u32 id);
  static std::string CueBank(u32 id);
  static u32 RepeatWindow();
};

} // namespace bd::engine
