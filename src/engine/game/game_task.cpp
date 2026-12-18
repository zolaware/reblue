/**
 * @file    engine/game/game_task.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#include "engine/game/game_task.h"

#include <cstddef>

#include <rex/ppc/hook.h>

#include "engine/chara/chara.h"
#include "engine/lua/lua_mods.h"

namespace bd::engine {

namespace {

struct GameTask_t {
  /* 0x00 */ u8 _pad00[0x6C];
  /* 0x6C */ be_u32 unlockedSlots; // bit i unlocks slot (i + 1) * kSlotIdStep
  /* 0x70 */ be_u32 mapCategory;
  /* 0x74 */ be_u32 mapCombinedNum;
  /* 0x78 */ be_u32 mapSpawn;
  /* 0x7C */ u8 unk_0x7C[0x8C - 0x7C];
  /* 0x8C */ be_u32 shutdownFlag;
};
static_assert(offsetof(GameTask_t, unlockedSlots) == 0x6C);
static_assert(offsetof(GameTask_t, mapCategory) == 0x70);
static_assert(offsetof(GameTask_t, mapCombinedNum) == 0x74);
static_assert(offsetof(GameTask_t, mapSpawn) == 0x78);
static_assert(offsetof(GameTask_t, shutdownFlag) == 0x8C);

} // namespace

u32 GameTask::UnlockedSlots() const {
  const auto *self = Self<GameTask_t>();
  return self ? static_cast<u32>(self->unlockedSlots) : 0;
}

u32 GameTask::MapCategory() const {
  const auto *self = Self<GameTask_t>();
  return self ? static_cast<u32>(self->mapCategory) : 0;
}

u32 GameTask::MapCombinedNum() const {
  const auto *self = Self<GameTask_t>();
  return self ? static_cast<u32>(self->mapCombinedNum) : 0;
}

u32 GameTask::ShutdownFlag() const {
  const auto *self = Self<GameTask_t>();
  return self ? static_cast<u32>(self->shutdownFlag) : 0;
}

bool GameTask::IsSlotUnlocked(u32 slotId) const {
  if (slotId < kSlotIdStep)
    return false;
  const u32 bit = slotId / kSlotIdStep - 1;
  return bit < 32 && (UnlockedSlots() & (1u << bit)) != 0;
}

} // namespace bd::engine

REX_DETOUR(bdGameTaskConstruct, u32, (u32 task, u32 params)) {
  const u32 result = original(task, params);
  bd::engine::LuaMods::Get().OpenSaveSession();
  return result;
}
