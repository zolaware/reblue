/**
 * @file    engine/npc_task.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#include "engine/npc_task.h"

#include <cstddef>

#include <rex/ppc/hook.h>

#include "core/guest_global.h"
#include "core/memory_helpers.h"
#include "engine/scene_file.h"

// The position and rotation setters of the NpcTask, which take its body and
// the three floats.
REX_IMPORT(__imp__NpcTask__SetPosition, NpcTaskSetPosition,
           void(u32, f64, f64, f64));
REX_IMPORT(__imp__NpcTask__SetRotation, NpcTaskSetRotation,
           void(u32, f64, f64, f64));

// The NpcTask constructor the field load step runs for each NPC entry. The
// last two arguments each point to two words, the entry and its id, then the
// source kind and the model.
REX_IMPORT(__imp__NpcTask__ctor, ConstructNpcTask,
           u32(u32, u32, u32, u32));

namespace bd::engine {

namespace addr {
REX_GUEST_GLOBAL(be_u32, kNpcManTask, 0x82DC9970); // g_pNpcManTask
} // namespace addr

namespace {

constexpr u32 kNpcModelSpecial = 60900;

// The behavior the NpcTask update runs each tick.
enum class NpcState : u32 {
  Talk = 0,
  Idle = 1,
  Scripted = 2,
  SpecialModel = 3,
  Carried = 4,
  Paired = 5,
  Motion = 6,
};

enum class NpcWalkMode : u32 {
  None = 0,
  ToPoint = 1,
  AlongPath = 2,
  Turn = 3,
  Gone = 5,
};

// The two word pairs the constructor reads.
struct NpcTaskSource_t {
  /* 0x00 */ be_u32 entry;
  /* 0x04 */ be_u32 entryId;
  /* 0x08 */ be_u32 kind;
  /* 0x0C */ be_u32 model;
};
REX_STATIC_ASSERT_SIZE(NpcTaskSource_t, 0x10);

// The source kind the load step gives an NPC built from a scene entry.
constexpr u32 kNpcSourceSceneEntry = 1;
constexpr u32 kNpcSourceAlignment = 16;

NpcState StateOf(const NpcTask_t &npc) {
  return static_cast<NpcState>(static_cast<u32>(npc.state));
}

NpcWalkMode WalkModeOf(const NpcTask_t &npc) {
  return static_cast<NpcWalkMode>(static_cast<u32>(npc.body.chara.walkMode));
}

u32 g_npcSource = 0;

} // namespace

engine::Chara NpcTask::Chara() const {
  constexpr u32 bodyChara =
      static_cast<u32>(offsetof(NpcTask_t, body) +
                       offsetof(TemplateCharaNpc_t, chara));
  return engine::Chara(Address() ? Address() + bodyChara : 0);
}

bool NpcTask::BuiltFrom(u32 entry) const {
  const auto *self = Self<NpcTask_t>();
  return self && entry && static_cast<u32>(self->entry) == entry;
}

u32 NpcTask::Entry() const {
  const auto *self = Self<NpcTask_t>();
  return self ? static_cast<u32>(self->entry) : 0;
}

bool NpcTask::Shown() const {
  const auto *self = Self<NpcTask_t>();
  return self && static_cast<u32>(self->body.chara.shown) != 0;
}

bool NpcTask::Visible() const {
  return Address() && (Flags() & kTaskFlagHidden) == 0 && Shown();
}

bool NpcTask::Carried() const {
  const auto *self = Self<NpcTask_t>();
  return self && static_cast<u32>(self->carrier) != 0;
}

Vec3 NpcTask::Position() const { return Chara().Position(); }

f32 NpcTask::Yaw() const { return Chara().Rotation()[1]; }

bool NpcTask::Teleport(const Vec3 &position, bool resetState) {
  auto *self = Self<NpcTask_t>();
  if (!self || Carried())
    return false;
  NpcTaskSetPosition(Address() + static_cast<u32>(offsetof(NpcTask_t, body)),
                     position[0], position[1], position[2]);
  if (resetState && StateOf(*self) != NpcState::Carried)
    self->state = static_cast<u32>(
        static_cast<u32>(self->model) == kNpcModelSpecial
            ? NpcState::SpecialModel
            : NpcState::Scripted);
  self->body.chara.walkMode = 0u;
  self->body.chara.walkProgress = 0u;
  self->body.chara.walkPhase = 0u;
  self->body.chara.walkActive = 0u;
  return true;
}

bool NpcTask::Steerable() const {
  const auto *self = Self<NpcTask_t>();
  if (!self || !Visible() || Carried() ||
      static_cast<u32>(self->model) == kNpcModelSpecial)
    return false;
  const NpcState state = StateOf(*self);
  return state != NpcState::Carried && state != NpcState::SpecialModel &&
         state != NpcState::Paired;
}

bool NpcTask::HoldForTalk() {
  auto *self = Self<NpcTask_t>();
  if (!self || static_cast<u32>(self->model) == kNpcModelSpecial)
    return false;
  const NpcState state = StateOf(*self);
  if (state != NpcState::Idle && state != NpcState::Scripted)
    return false;
  self->state = static_cast<u32>(NpcState::Talk);
  return true;
}

bool NpcTask::Walking() const {
  const auto *self = Self<NpcTask_t>();
  if (!self)
    return false;
  const NpcWalkMode mode = WalkModeOf(*self);
  return mode == NpcWalkMode::ToPoint || mode == NpcWalkMode::AlongPath ||
         mode == NpcWalkMode::Turn;
}

bool NpcTask::Turning() const {
  const auto *self = Self<NpcTask_t>();
  return self && WalkModeOf(*self) == NpcWalkMode::Turn;
}

bool NpcTask::SetWalkYaw(f32 radians) {
  auto *self = Self<NpcTask_t>();
  if (!self)
    return false;
  self->body.chara.walkYaw = radians;
  return true;
}

f32 NpcTask::WalkSpeed() const {
  const auto *self = Self<NpcTask_t>();
  return self ? static_cast<f32>(self->body.chara.walkSpeed) : 0.0f;
}

u32 NpcTask::Model() const {
  const auto *self = Self<NpcTask_t>();
  return self ? static_cast<u32>(self->model) : 0;
}

SceneMoveMode NpcTask::MoveMode() const {
  const auto *self = Self<NpcTask_t>();
  if (!self)
    return SceneMoveMode::Stand;
  switch (static_cast<u32>(self->moveMode)) {
  case static_cast<u32>(SceneMoveMode::Wander):
    return SceneMoveMode::Wander;
  case static_cast<u32>(SceneMoveMode::Patrol):
    return SceneMoveMode::Patrol;
  default:
    return SceneMoveMode::Stand;
  }
}

SceneMoveArea NpcTask::MoveArea() const {
  const auto *self = Self<NpcTask_t>();
  if (!self)
    return SceneMoveArea::None;
  switch (static_cast<u32>(self->moveArea)) {
  case static_cast<u32>(SceneMoveArea::Circle):
    return SceneMoveArea::Circle;
  case static_cast<u32>(SceneMoveArea::Waypoints):
    return SceneMoveArea::Waypoints;
  case static_cast<u32>(SceneMoveArea::Box):
    return SceneMoveArea::Box;
  default:
    return SceneMoveArea::None;
  }
}

u32 NpcTask::PauseLevel() const {
  const auto *self = Self<NpcTask_t>();
  return self ? static_cast<u32>(self->pauseLevel) : 0;
}

bool NpcTask::EndWalk() {
  auto *self = Self<NpcTask_t>();
  if (!self)
    return false;
  self->body.chara.walkMode = 0u;
  self->body.chara.walkProgress = 0u;
  self->body.chara.walkPhase = 0u;
  self->body.chara.walkActive = 0u;
  const NpcState state = StateOf(*self);
  if (state == NpcState::Scripted)
    self->state = static_cast<u32>(NpcState::Idle);
  else if (state == NpcState::Motion &&
           static_cast<u32>(self->savedState) ==
               static_cast<u32>(NpcState::Scripted))
    self->savedState = static_cast<u32>(NpcState::Idle);
  const Vec3 at = Position();
  self->idleCenter[0] = at[0];
  self->idleCenter[1] = at[1];
  self->idleCenter[2] = at[2];
  self->idleTargetHeld = 0u;
  return true;
}

bool NpcTask::SetYaw(f32 radians) {
  if (!Address() || Carried())
    return false;
  NpcTaskSetRotation(Address() + static_cast<u32>(offsetof(NpcTask_t, body)),
                     0.0, radians, 0.0);
  return true;
}

NpcTask NpcTask::Create(u32 entry, u32 entryId, u32 model) {
  const u32 manager = mem::global_load(addr::kNpcManTask);
  auto *list = mem::try_at<NpcManTask_t>(manager);
  if (!g_npcSource)
    g_npcSource = mem::SystemAlloc(
        static_cast<u32>(sizeof(NpcTaskSource_t)), kNpcSourceAlignment);
  auto *words = mem::try_at<NpcTaskSource_t>(g_npcSource);
  if (!list || !words)
    return NpcTask();
  const u32 task = mem::TitleAlloc(static_cast<u32>(sizeof(NpcTask_t)));
  if (!mem::try_at<NpcTask_t>(task)) {
    mem::TitleFree(task);
    return NpcTask();
  }
  words->entry = entry;
  words->entryId = entryId;
  words->kind = kNpcSourceSceneEntry;
  words->model = model;
  ConstructNpcTask(
      task, manager,
      g_npcSource + static_cast<u32>(offsetof(NpcTaskSource_t, entry)),
      g_npcSource + static_cast<u32>(offsetof(NpcTaskSource_t, kind)));

  // As the load step does: the head of the manager's NPC list, which
  // bdScriptEntityCleanup walks to kill the task, and the update held until
  // bdScriptCharApplyEntry places it.
  auto *self = mem::at<NpcTask_t>(task);
  self->npcManNext = static_cast<u32>(list->firstNpc);
  list->firstNpc = task;
  NpcTask npc(task);
  npc.SetFlag(kTaskFlagSuspended, true);
  return npc;
}

bool NpcTask::Initialized() const {
  return Address() && (Flags() & kTaskFlagInitialized) != 0;
}

void NpcTask::ResetHostState() { g_npcSource = 0; }

} // namespace bd::engine
