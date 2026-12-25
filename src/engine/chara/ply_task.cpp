/**
 * @file    engine/chara/ply_task.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#include "engine/chara/ply_task.h"

#include <cstddef>

#include <rex/ppc/context.h>
#include <rex/ppc/hook.h>
#include <rex/ppc/midasm.h>

#include "engine/cutscene/cutscene_pause.h"
#include "engine/graphics/frame_clock.h"
#include "engine/graphics/visual_object.h"

namespace bd::engine {

namespace {

constexpr u32 kFlagVisible = 0x1;
constexpr u32 kFlagHidden = 0x4;

// The value of blinkArm that makes PlyTask__Draw skip the body and clear it.
constexpr u32 kBlinkSkipDraw = 1;

struct PlyTask_t {
  /* 0x0000 */ u8 _pad0000[0x70];
  /* 0x0070 */ u8 chara[0x2828];
  /* 0x2898 */ be_u32 nextRoster;
  /* 0x289C */ be_u32 nextParty;
  /* 0x28A0 */ u8 _pad28A0[0x04];
  /* 0x28A4 */ be_u32 uniqueId;
  /* 0x28A8 */ u8 _pad28A8[0x18];
  /* 0x28C0 */ be_u32 blinkArm;
};
static_assert(offsetof(PlyTask_t, chara) == 0x0070);
static_assert(offsetof(PlyTask_t, nextRoster) == 0x2898);
static_assert(offsetof(PlyTask_t, nextParty) == 0x289C);
static_assert(offsetof(PlyTask_t, uniqueId) == 0x28A4);
static_assert(offsetof(PlyTask_t, blinkArm) == 0x28C0);

// The last tick a party member was blinked out for.
struct {
  u32 task = 0;
  u64 tick = ~0ull;
} g_blink;

} // namespace

PlyTask PlyTask::FromChara(const engine::Chara &chara) {
  return chara ? PlyTask(chara.Address() - offsetof(PlyTask_t, chara))
               : PlyTask();
}

List<PlyTask> PlyTask::PartyFrom(u32 head) {
  return List<PlyTask>(head, offsetof(PlyTask_t, nextParty));
}

List<PlyTask> PlyTask::RosterFrom(u32 head) {
  return List<PlyTask>(head, offsetof(PlyTask_t, nextRoster));
}

Player PlyTask::Chara() const {
  return Address() ? Player(Address() + offsetof(PlyTask_t, chara)) : Player();
}

u32 PlyTask::UniqueId() const {
  const auto *self = Self<PlyTask_t>();
  return self ? static_cast<u32>(self->uniqueId) : 0;
}

bool PlyTask::IsVisible() const { return (Flags() & kFlagVisible) != 0; }

bool PlyTask::IsHidden() const { return (Flags() & kFlagHidden) != 0; }

u32 PlyTask::BlinkArm() const {
  const auto *self = Self<PlyTask_t>();
  return self ? static_cast<u32>(self->blinkArm) : 0;
}

bool PlyTask::SetBlinkArm(u32 v) {
  auto *self = Self<PlyTask_t>();
  if (!self)
    return false;
  self->blinkArm = v;
  return true;
}

bool PlyTask::HoldBlink() {
  const u32 arm = BlinkArm();
  if (arm == kBlinkSkipDraw) {
    g_blink = {Address(), TickCount()};
    return true;
  }
  if (arm != 0 || g_blink.task != Address() || g_blink.tick != TickCount() ||
      CutscenePause::Get().Frozen())
    return false;
  return SetBlinkArm(kBlinkSkipDraw);
}

} // namespace bd::engine

// Every draw takes a party member's green and blue back towards white by 0.1,
// after the red flash of damage or in a dark room, whose lighting sets the
// color again on every tick.
REX_MIDASM_BRANCH(bdPlayerAmbientRampGateHook, ()) {
  return !bd::engine::TickDue();
}
REX_MIDASM_AT(bdPlayerAmbientRampGateHook, kbdPlayerAmbientRampGateHook, before,
              kbdPlayerAmbientRampGateHook_Target);

REX_DETOUR(PlyTask__Draw, void, (u32 task)) {
  using bd::engine::VisualObject;
  if (!bd::engine::InterpolationActive()) {
    original(task);
    return;
  }
  if (bd::engine::PlyTask(task).HoldBlink())
    VisualObject::KeepPoses(task);
  VisualObject::SetDrawer(task);
  original(task);
  VisualObject::SetDrawer(0);
}
