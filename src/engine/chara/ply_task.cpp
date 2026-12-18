/**
 * @file    engine/chara/ply_task.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#include "engine/chara/ply_task.h"

#include <cstddef>
#include <optional>
#include <unordered_map>

#include <rex/ppc/context.h>
#include <rex/ppc/hook.h>
#include <rex/ppc/midasm.h>

#include "engine/graphics/frame_clock.h"

namespace bd::engine {

namespace {

constexpr f32 kBlinkAlpha = 0.5f;
constexpr u64 kBlinkWindowTicks = 2;
constexpr f32 kAmbientStep = 0.1f;

struct BlinkState {
  u64 tick = 0;
  f32 alpha = 1.0f;
  u32 dirty = 0;
  bool held = false;
};

constexpr u32 kFlagVisible = 0x1;
constexpr u32 kFlagHidden = 0x4;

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

} // namespace

struct PlyTask::HostState {
  std::unordered_map<u32, BlinkState> blinkWindow;
};

namespace {

std::optional<PlyTask::HostState> g_host;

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

void PlyTask::HoldBlinkAlpha() {
  Player chara = Chara();
  if (!chara)
    return;
  const u32 task = Address();
  const u32 arm = BlinkArm();
  if (arm == 1) {
    SetBlinkArm(0u);
    g_host->blinkWindow[task].tick = TickCount();
  }
  if (arm > 1)
    return;
  auto it = g_host->blinkWindow.find(task);
  if (it == g_host->blinkWindow.end() || it->second.held)
    return;
  const f32 cur = chara.Alpha();
  if (cur > kBlinkAlpha) {
    it->second.alpha = cur;
    it->second.dirty = chara.AlphaDirty();
    it->second.held = true;
    chara.SetAlpha(kBlinkAlpha);
    chara.SetAlphaDirty(1u);
  }
}

void PlyTask::RampAmbient() {
  Player chara = Chara();
  if (!chara)
    return;
  const f32 green = chara.Ambient(1);
  if (green >= 1.0f)
    return;
  const f32 next = green + kAmbientStep * f32(FrameDelta() / kTickSeconds);
  if (next >= 1.0f) {
    chara.SetAmbient(0, 1.0f);
    chara.SetAmbient(1, 1.0f);
    chara.SetAmbient(2, 1.0f);
  } else {
    chara.SetAmbient(1, next);
    chara.SetAmbient(2, next);
  }
}

void PlyTask::FlushBlinkWindow() {
  const u64 tick = TickCount();
  auto &window = g_host->blinkWindow;
  for (auto it = window.begin(); it != window.end();) {
    if (it->second.held) {
      if (auto chara = PlyTask(it->first).Chara()) {
        chara.SetAlpha(it->second.alpha);
        chara.SetAlphaDirty(it->second.dirty);
      }
      it->second.held = false;
    }
    if (tick - it->second.tick > kBlinkWindowTicks)
      it = window.erase(it);
    else
      ++it;
  }
}

void PlyTask::AttachTitle() { g_host.emplace(); }

void PlyTask::DetachTitle() { g_host.reset(); }

} // namespace bd::engine

REX_MIDASM_BRANCH(bdPlayerAmbientRampGateHook, (u32 plyTask)) {
  if (!bd::engine::InterpolationActive())
    return false;
  bd::engine::PlyTask(plyTask).RampAmbient();
  return true;
}
REX_MIDASM_AT(bdPlayerAmbientRampGateHook, kbdPlayerAmbientRampGateHook, before,
              kbdPlayerAmbientRampGateHook_Target, r31);

REX_DETOUR(PlyTask__Draw, void, (u32 task)) {
  bd::engine::PlyTask(bd::engine::InterpolationActive() ? task : 0)
      .HoldBlinkAlpha();
  original(task);
}
