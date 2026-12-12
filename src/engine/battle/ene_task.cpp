/**
 * @file    engine/battle/ene_task.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#include "engine/battle/ene_task.h"

#include <cstddef>

#include "core/memory_helpers.h"

namespace bd::engine {

namespace addr {
inline constexpr u32 kEneTaskSecondVftable = 0x82070554;
} // namespace addr

namespace {

constexpr u32 kSecondVftableBeforeChara = 8;

struct EneTask_t {
  /* 0x0000 */ u8 _pad0000[0x70];
  /* 0x0070 */ u8 chara[0x1B30];
  /* 0x1BA0 */ u8 _pad1BA0[0x04];
  /* 0x1BA4 */ be_i32 typeId; // em number, or 10000 + bs number for a boss
  // An enemy carries two chain links, and they thread two different lists off
  // the same EnePtyTask. spawnNext belongs to the spawn list at group+0xF8,
  // which the field build and teardown own. nextInGroup belongs to the list at
  // group+0xFC, which is the one the engine's own battle walks read, so
  // anything reachable from the battle manager takes nextInGroup.
  /* 0x1BA8 */ be_u32 spawnNext;
  /* 0x1BAC */ be_u32 nextInGroup;
  /* 0x1BB0 */ u8 _pad1BB0[0x278];
};
static_assert(offsetof(EneTask_t, chara) == 0x0070);
static_assert(offsetof(EneTask_t, typeId) == 0x1BA4);
static_assert(offsetof(EneTask_t, spawnNext) == 0x1BA8);
static_assert(offsetof(EneTask_t, nextInGroup) == 0x1BAC);
REX_STATIC_ASSERT_SIZE(EneTask_t, 0x1E28);

} // namespace

EneTask EneTask::FromChara(const engine::Chara &chara) {
  if (!chara || bd::mem::try_load<u32>(chara.Address() -
                                       kSecondVftableBeforeChara) !=
                    addr::kEneTaskSecondVftable)
    return EneTask();
  return EneTask(chara.Address() - offsetof(EneTask_t, chara));
}

List<EneTask> EneTask::GroupFrom(u32 head) {
  return List<EneTask>(head, offsetof(EneTask_t, nextInGroup));
}

i32 EneTask::TypeId() const {
  const auto *self = Self<EneTask_t>();
  return self ? static_cast<i32>(self->typeId) : 0;
}

u32 EneTask::NextInGroup() const {
  const auto *self = Self<EneTask_t>();
  return self ? static_cast<u32>(self->nextInGroup) : 0;
}

Enemy EneTask::Chara() const {
  return Address() ? Enemy(Address() + offsetof(EneTask_t, chara)) : Enemy();
}

} // namespace bd::engine
