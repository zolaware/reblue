/**
 * @file    engine/save/play_record.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#include "engine/save/play_record.h"

#include <chrono>
#include <cstddef>

#include <rex/chrono.h>

namespace bd::engine {

namespace {

constexpr u32 kObtainedWords = 16;
constexpr u32 kZakoDefeatWords = 512;

struct PlayRecord_t {
  /* 0x000 */ be_u32 obtainedItems[kObtainedWords];
  /* 0x040 */ be_u32 zakoDefeats[kZakoDefeatWords];
  /* 0x840 */ u8 unk_0x840[0xA40 - 0x840];
  /* 0xA40 */ be_i64 startTime;
  /* 0xA48 */ be_i64 savedPlayTime;
  /* 0xA50 */ u8 unk_0xA50[0xA54 - 0xA50];
  /* 0xA54 */ be_u32 battlesWon;
  /* 0xA58 */ be_u32 surroundWins;
  /* 0xA5C */ u8 _padA5C[0xA60 - 0xA5C];
  /* 0xA60 */ be_u32 escapes;
  /* 0xA64 */ u8 _padA64[0xB48 - 0xA64];
};
static_assert(offsetof(PlayRecord_t, obtainedItems) == 0x000);
static_assert(offsetof(PlayRecord_t, zakoDefeats) == 0x040);
static_assert(offsetof(PlayRecord_t, startTime) == 0xA40);
static_assert(offsetof(PlayRecord_t, savedPlayTime) == 0xA48);
static_assert(offsetof(PlayRecord_t, battlesWon) == 0xA54);
static_assert(offsetof(PlayRecord_t, surroundWins) == 0xA58);
static_assert(offsetof(PlayRecord_t, escapes) == 0xA60);
REX_STATIC_ASSERT_SIZE(PlayRecord_t, 0xB48);

} // namespace

void PlayRecord::MarkItem(u32 id) {
  auto *self = Self<PlayRecord_t>();
  if (!self || id == 0 || id > kObtainedWords * 32)
    return;
  be_u32 &word = self->obtainedItems[(id - 1) / 32];
  word = static_cast<u32>(word) | (1u << ((id - 1) % 32));
}

void PlayRecord::SetZakoDefeats(u32 id, u32 count) {
  auto *self = Self<PlayRecord_t>();
  if (!self || id == 0 || id > kZakoDefeatWords)
    return;
  self->zakoDefeats[id - 1] = count;
}

u32 PlayRecord::BattlesWon() const {
  const auto *self = Self<PlayRecord_t>();
  return self ? static_cast<u32>(self->battlesWon) : 0;
}

u32 PlayRecord::Escapes() const {
  const auto *self = Self<PlayRecord_t>();
  return self ? static_cast<u32>(self->escapes) : 0;
}

u32 PlayRecord::SurroundWins() const {
  const auto *self = Self<PlayRecord_t>();
  return self ? static_cast<u32>(self->surroundWins) : 0;
}

u32 PlayRecord::PlayTime() const {
  const auto *self = Self<PlayRecord_t>();
  if (!self)
    return 0;
  const i64 now = std::chrono::duration_cast<std::chrono::seconds>(
                      rex::XSystemClock::now().time_since_epoch() +
                      rex::XSystemClock::GetUnixEpochDelta())
                      .count();
  const i64 seconds = static_cast<i64>(self->savedPlayTime) -
                      static_cast<i64>(self->startTime) + now;
  return seconds > 0 ? static_cast<u32>(seconds) : 0;
}

} // namespace bd::engine
