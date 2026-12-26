/**
 * @file    engine/battle/ene_task.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#include "engine/battle/ene_task.h"

#include <cstddef>

#include <rex/ppc/hook.h>

#include "core/mem.h"
#include "engine/graphics/beam_step.h"
#include "engine/graphics/frame_clock.h"
#include "engine/graphics/tick_step.h"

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
  /* 0x1BB0 */ u8 unk_0x1BB0[0x184];
  /* 0x1D34 */ be_f32 beamPhase; // pulses the red of the search beam
  /* 0x1D38 */ u8 unk_0x1D38[0x0C];
  /* 0x1D44 */ be_f32 beamStart[3];
  /* 0x1D50 */ be_f32 beamEnd[3];
  /* 0x1D5C */ u8 unk_0x1D5C[0x62];
  /* 0x1DBE */ u8 hasSearchBeam;
  /* 0x1DBF */ u8 unk_0x1DBF[0x49];
  /* 0x1E08 */ be_u32 hiddenByScript;
  /* 0x1E0C */ u8 unk_0x1E0C[0x1C];
};
static_assert(offsetof(EneTask_t, chara) == 0x0070);
static_assert(offsetof(EneTask_t, typeId) == 0x1BA4);
static_assert(offsetof(EneTask_t, spawnNext) == 0x1BA8);
static_assert(offsetof(EneTask_t, nextInGroup) == 0x1BAC);
static_assert(offsetof(EneTask_t, beamPhase) == 0x1D34);
static_assert(offsetof(EneTask_t, beamStart) == 0x1D44);
static_assert(offsetof(EneTask_t, beamEnd) == 0x1D50);
static_assert(offsetof(EneTask_t, hasSearchBeam) == 0x1DBE);
static_assert(offsetof(EneTask_t, hiddenByScript) == 0x1E08);
REX_STATIC_ASSERT_SIZE(EneTask_t, 0x1E28);

// The search beams of the patrol robots, by EneTask address.
TickSteps<7> g_searchBeams;

// A patrol robot walks about 3 units a tick.
constexpr f32 kBeamMaxMove = 6.0f;
constexpr f32 kBeamMaxStretch = 5.0f;

GuestFloats<7> SearchBeamFields(EneTask_t &enemy) {
  return {&enemy.beamStart[0], &enemy.beamStart[1], &enemy.beamStart[2],
          &enemy.beamEnd[0],   &enemy.beamEnd[1],   &enemy.beamEnd[2],
          &enemy.beamPhase};
}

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

// Update finds the player and places the alarm's enemy with these points, so
// they are blended for the draw alone. A robot that a script hides is left out,
// so its beam starts at its new place.
REX_DETOUR(EneTask__Draw, void, (u32 task)) {
  auto *enemy = bd::engine::InterpolationActive()
                    ? bd::mem::at<bd::engine::EneTask_t>(task)
                    : nullptr;
  if (!enemy || !enemy->hasSearchBeam || enemy->hiddenByScript) {
    original(task);
    return;
  }
  const auto fields = bd::engine::SearchBeamFields(*enemy);
  auto &step = bd::engine::g_searchBeams.At(task);
  if (step.Sample(bd::engine::LoadFloats(fields)))
    bd::engine::SnapBeamJump(step, bd::engine::kBeamMaxMove,
                             bd::engine::kBeamMaxStretch);
  const bd::engine::DrawLoan<7> loan(fields, step);
  original(task);
}
