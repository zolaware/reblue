/**
 * @file    engine/script/script.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#include "engine/script/script.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <iterator>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <rex/kernel/types/memory.h>
#include <rex/ppc/hook.h>
#include <rex/ppc/midasm.h>

#include "core/mem.h"
#include "engine/battle/ene_pty_task.h"
#include "engine/chara/npc_task.h"
#include "engine/game/game.h"
#include "engine/gmk/gimmick_task.h"
#include "engine/gmk/gimmicks.h"
#include "engine/graphics/frame_clock.h"
#include "engine/lua/lua_map.h"
#include "engine/lua/lua_runner.h"
#include "engine/lua/lua_script_op.h"
#include "engine/map/map_task.h"
#include "engine/script/ene_emit.h"
#include "engine/script/scene_file.h"
#include "engine/script/script_man_task.h"
#include "engine/script/stage_record.h"
#include "engine/state_layout.h"

// The engine's own refresh of an NPC from its entry, and the call that
// enables or disables one object of the collision world.
REX_IMPORT(__imp__bdScriptCharApplyEntry, CharApplyEntry, void(u32, u32));
REX_IMPORT(__imp__bdSkeletonSetAllBoneFlags, SetAllBoneFlags,
           void(u32, u32, u32, u32));

// The block the engine picks for an entry, past the hook that hides entries,
// and the move_character handler, which takes the script and the address of a
// word holding the record's address.
REX_IMPORT(__imp__bdScriptEvaluateConditions, EvaluateConditions,
           u32(u32, u32));
REX_IMPORT(__imp__bdScriptOpMoveCharacter, OpMoveCharacter, u32(u32, u32));

namespace bd::engine {

namespace {

constexpr u32 kScenePathCap = 0x40;

constexpr u32 kMaxEntryWalk = 0x4000;

constexpr f32 kDegreesToRadians = 0.017453292f;
constexpr f32 kRadiansToDegrees = 1.0f / kDegreesToRadians;

// The flag set bdSkeletonSetAllBoneFlags is given for a collision object, and
// the flag value that disables it.
constexpr u32 kBoneFlagSetCollision = 4;
constexpr u32 kBoneFlagDisabled = 1;
constexpr u32 kBoneFlagEnabled = 0;

struct LiveEntity {
  SceneEntry entry;
  SceneEntryType type = SceneEntryType::Spawn;
  u32 runtime = 0;
};

// An NPC or link entry whose object is gone or was not built from the entry
// does not resolve. An enemy entry resolves without its object being read.
std::optional<LiveEntity> Resolve(const Script &script, u32 id) {
  const SceneEntry entry = script.FindEntry(id);
  if (!entry)
    return std::nullopt;
  const LiveEntity live{entry, entry.Type(), entry.Runtime()};
  switch (live.type) {
  case SceneEntryType::Spawn:
    if (!NpcTask(live.runtime).BuiltFrom(entry.Address()))
      return std::nullopt;
    break;
  case SceneEntryType::Link:
    if (!GimmickTask(live.runtime))
      return std::nullopt;
    break;
  default:
    break;
  }
  return live;
}

// The refresh writes the entry's position back into an NPC, so the entry
// takes where the NPC stands.
void SyncPlacement(const NpcTask &npc, SceneEntry entry) {
  entry.SetPosition(npc.Position());
  entry.SetFacing(npc.Yaw());
}

void SetBoxDisabled(u32 box, bool disabled) {
  if (!mem::try_load<u32>(box))
    return;
  SetAllBoneFlags(bd::mem::global_load(addr::kCollisionWorld),
                  kBoneFlagSetCollision, box,
                  disabled ? kBoneFlagDisabled : kBoneFlagEnabled);
}

// The state and next state the camp warp leaves its Script in once the new map
// is loading.
constexpr u32 kStateWarped = 3;
constexpr u32 kStateIdle = 0;

struct ScaOp_t {
  /* 0x00 */ ScriptOpRecord_t header;
  /* 0x08 */ u8 _pad08[0x10 - 0x08];
  /* 0x10 */ be_u32 group;
};
static_assert(offsetof(ScaOp_t, group) == 0x10);

// One file the loader reads, as LoadBinary__ctor builds it.
struct LoadBinary_t {
  /* 0x00 */ u8 unk_0x00[0x10];
  /* 0x10 */ be_u32 flags;
  /* 0x14 */ be_u32 refCount;
  /* 0x18 */ be_u32 size;
  /* 0x1C */ char name[0x80];
  /* 0x9C */ u8 unk_0x9C[0xAC - 0x9C];
  /* 0xAC */ be_u32 data;
};
static_assert(offsetof(LoadBinary_t, flags) == 0x10);
static_assert(offsetof(LoadBinary_t, refCount) == 0x14);
static_assert(offsetof(LoadBinary_t, size) == 0x18);
static_assert(offsetof(LoadBinary_t, name) == 0x1C);
static_assert(offsetof(LoadBinary_t, data) == 0xAC);

// A load request, released through bdAsyncRequestRelease.
struct LH_Binary_t {
  /* 0x00 */ be_u32 vtable;
  /* 0x04 */ rex::kernel::be_ptr<LoadBinary_t> binary;
  /* 0x08 */ u8 unk_0x08[0x14 - 0x08];
};
static_assert(offsetof(LH_Binary_t, binary) == 0x04);
REX_STATIC_ASSERT_SIZE(LH_Binary_t, 0x14);

struct Script_t {
  /* 0x000 */ u8 _pad000[0x6C];
  /* 0x06C */ be_u32 category;
  /* 0x070 */ be_u32 combinedNum;
  /* 0x074 */ u8 _pad074[0x078 - 0x074];
  /* 0x078 */ be_u32 nextCategory;
  /* 0x07C */ be_u32 nextCombinedNum;
  /* 0x080 */ u8 unk_0x080[0x104 - 0x080];
  /* 0x104 */ be_u32 closeUp;
  /* 0x108 */ u8 unk_0x108[0x130 - 0x108];
  /* 0x130 */ be_u32 state;
  /* 0x134 */ be_u32 nextState;
  /* 0x138 */ be_u32 phase;
  /* 0x13C */ be_u32 playerHoldPending;
  /* 0x140 */ u8 _pad140[0x148 - 0x140];
  /* 0x148 */ be_u32 cleanedUp;
  /* 0x14C */ LH_Binary_t sceneLoad;
  /* 0x160 */ be_u32 scene;
  /* 0x164 */ char scenePath[kScenePathCap];
  /* 0x1A4 */ u8 _pad1A4[0x474 - (0x164 + kScenePathCap)];
  /* 0x474 */ be_u32 mapTask;
  /* 0x478 */ u8 _pad478[0x47C - 0x478];
  /* 0x47C */ be_u32 eneEmit;
  /* 0x480 */ be_u32 textBox;
  /* 0x484 */ u8 unk_0x484[0x4A0 - 0x484];
  /* 0x4A0 */ be_u32 block;
  /* 0x4A4 */ be_u32 blockStart;
  /* 0x4A8 */ be_u32 pc;
  /* 0x4AC */ be_u32 blockSize;
  /* 0x4B0 */ u8 _pad4B0[0x4C8 - 0x4B0];
  /* 0x4C8 */ be_u32 header;
  /* 0x4CC */ be_u32 entryCount;
  /* 0x4D0 */ be_u32 locals;
  /* 0x4D4 */ be_u32 entry;
  /* 0x4D8 */ u8 _pad4D8[0x6C8 - 0x4D8];
  /* 0x6C8 */ be_u32 searchPoints;
  /* 0x6CC */ be_u32 searchPointCount;
};
static_assert(offsetof(Script_t, category) == 0x06C);
static_assert(offsetof(Script_t, combinedNum) == 0x070);
static_assert(offsetof(Script_t, nextCategory) == 0x078);
static_assert(offsetof(Script_t, nextCombinedNum) == 0x07C);
static_assert(offsetof(Script_t, closeUp) == 0x104);
static_assert(offsetof(Script_t, state) == 0x130);
static_assert(offsetof(Script_t, nextState) == 0x134);
static_assert(offsetof(Script_t, phase) == 0x138);
static_assert(offsetof(Script_t, playerHoldPending) == 0x13C);
static_assert(offsetof(Script_t, cleanedUp) == 0x148);
static_assert(offsetof(Script_t, sceneLoad) == 0x14C);
static_assert(offsetof(Script_t, scene) == 0x160);
static_assert(offsetof(Script_t, scenePath) == 0x164);
static_assert(offsetof(Script_t, mapTask) == 0x474);
static_assert(offsetof(Script_t, eneEmit) == 0x47C);
static_assert(offsetof(Script_t, textBox) == 0x480);
static_assert(offsetof(Script_t, block) == 0x4A0);
static_assert(offsetof(Script_t, blockStart) == 0x4A4);
static_assert(offsetof(Script_t, pc) == 0x4A8);
static_assert(offsetof(Script_t, blockSize) == 0x4AC);
static_assert(offsetof(Script_t, header) == 0x4C8);
static_assert(offsetof(Script_t, entryCount) == 0x4CC);
static_assert(offsetof(Script_t, locals) == 0x4D0);
static_assert(offsetof(Script_t, entry) == 0x4D4);
static_assert(offsetof(Script_t, searchPoints) == 0x6C8);
static_assert(offsetof(Script_t, searchPointCount) == 0x6CC);

// The load step's copy of the scene file is on the engine's own heap and its
// unload frees it with the engine's free, so the replacement comes from that
// heap and the old one goes back to it.
void SwapSceneImage(u32 scriptAddress, u32 binarySlot) {
  const Script script(scriptAddress);
  const u32 buffer = script.Scene().Address();
  const u32 loadBinary =
      mem::try_field<u32>(binarySlot, offsetof(LH_Binary_t, binary));
  const u32 size =
      mem::try_field<u32>(loadBinary, offsetof(LoadBinary_t, size));
  if (!buffer || size < sizeof(SceneHeader_t))
    return;
  const u8 *bytes = mem::try_at<const u8>(buffer);
  if (!bytes || !mem::readable(buffer, size))
    return;

  LuaEntries::Get().Rewrite(
      script, std::span<const u8>(bytes, size),
      [scriptAddress, buffer](std::span<const u8> grown) {
        const u32 fresh = mem::TitleAlloc(static_cast<u32>(grown.size()));
        u8 *target = mem::try_at<u8>(fresh);
        if (!target ||
            !mem::readable(fresh, static_cast<u32>(grown.size()))) {
          mem::TitleFree(fresh);
          return false;
        }
        std::memcpy(target, grown.data(), grown.size());
        Script(scriptAddress).SetScene(fresh);
        mem::TitleFree(buffer);
        return true;
      });
}

// The move_character record: target type, move type, the point, the yaw to
// end on, and the flags the handler stores on the task.
enum class MoveTarget : u32 { Party = 0, Npc = 1 };
enum class MoveType : u32 { ToPoint = 0, AlongPath = 1, Motion = 2, Show = 3 };
constexpr u32 kMoveFlagProbeWalls = 4;

struct MoveCharacterRecord_t {
  /* 0x00 */ ScriptOpRecord_t header;
  /* 0x08 */ be_u32 targetType;
  /* 0x0C */ be_u32 moveType;
  /* 0x10 */ be_f32 x;
  /* 0x14 */ be_f32 y;
  /* 0x18 */ be_f32 z;
  /* 0x1C */ be_f32 yaw;
  /* 0x20 */ be_u32 param;
  /* 0x24 */ be_u32 entry;
  /* 0x28 */ be_u32 flags;
  /* 0x2C */ be_u32 callbackVar;
};
REX_STATIC_ASSERT_SIZE(MoveCharacterRecord_t, 0x30);
static_assert(offsetof(MoveCharacterRecord_t, targetType) == 0x08);
static_assert(offsetof(MoveCharacterRecord_t, x) == 0x10);
static_assert(offsetof(MoveCharacterRecord_t, yaw) == 0x1C);
static_assert(offsetof(MoveCharacterRecord_t, entry) == 0x24);
static_assert(offsetof(MoveCharacterRecord_t, flags) == 0x28);

struct MoveCharacterCall_t {
  MoveCharacterRecord_t record;
  be_u32 recordAddress;
};

// The steady step of a walk at speed 1.0 is 1.46 units a tick, and 0.88 for
// the models the engine slows to 0.6.
constexpr f32 kWalkSlowestUnitsPerTick = 0.85f;
constexpr f32 kWalkSlowestSpeed = 1.0f;

constexpr u32 kCallAlignment = 16;

// A walk WalkEntry was asked for.
struct Walk {
  Vec3 target{};
  std::optional<f32> yaw; // radians
  bool issued = false;
  u64 deadline = 0; // tick count
};

void SettleWalk(NpcTask npc, SceneEntry entry) {
  SyncPlacement(npc, entry);
  npc.EndWalk();
}

// Engine thread only.
struct HostState {
  // Entry ids hidden through Lua, by script task, each with the visible word a
  // chest had when it was hidden.
  std::unordered_map<u64, std::unordered_map<u32, u32>> hidden;

  // By script task: the ones whose load step is done, the TitleAlloc block of
  // each entry AddNPC added, and the ids of those whose NPC is not placed yet.
  std::unordered_set<u64> loaded;
  std::unordered_map<u64, std::vector<u32>> added;
  std::unordered_map<u64, std::unordered_set<u32>> pending;

  // The walks WalkEntry was asked for, by script task and entry id.
  std::unordered_map<u64, std::unordered_map<u32, Walk>> walks;

  u32 moveCharacterCall = 0;

  bool Hidden(u64 script, u32 id) const {
    const auto it = hidden.find(script);
    return it != hidden.end() && it->second.contains(id);
  }

  void Unhide(u64 script, u32 id) { hidden[script].erase(id); }

  bool Pending(u64 script, u32 id) const {
    const auto it = pending.find(script);
    return it != pending.end() && it->second.contains(id);
  }

  // After bdScriptResourceFree, which has walked the entries for the last
  // time.
  void FreeAdded(const Script &script) {
    const u64 uid = script.UID();
    if (!uid)
      return;
    loaded.erase(uid);
    pending.erase(uid);
    const auto it = added.find(uid);
    if (it == added.end())
      return;
    for (const u32 record : it->second)
      mem::TitleFree(record);
    added.erase(it);
  }

  u32 MoveCharacterCall() {
    if (!moveCharacterCall)
      moveCharacterCall = mem::SystemAlloc(
          static_cast<u32>(sizeof(MoveCharacterCall_t)), kCallAlignment);
    return moveCharacterCall;
  }

  // Ends the entry's walk, settling the NPC when the walk was under way.
  void DropWalk(u64 script, u32 id, const NpcTask &npc, SceneEntry entry) {
    const auto it = walks.find(script);
    if (it == walks.end())
      return;
    const auto walk = it->second.find(id);
    if (walk == it->second.end())
      return;
    if (walk->second.issued)
      SettleWalk(npc, entry);
    it->second.erase(walk);
  }
};

std::optional<HostState> g_host;

bool IssueWalk(Script &script, u32 id, const NpcTask &npc, Walk &walk) {
  const Vec3 from = npc.Position();
  const f32 dx = walk.target[0] - from[0];
  const f32 dz = walk.target[2] - from[2];
  const f32 yaw = walk.yaw ? *walk.yaw : std::atan2(dx, dz);
  if (!script.MoveCharacter(id, walk.target, yaw))
    return false;
  const f32 speed = std::max(npc.WalkSpeed(), kWalkSlowestSpeed);
  const f32 expected =
      std::sqrt(dx * dx + dz * dz) / (kWalkSlowestUnitsPerTick * speed);
  walk.issued = true;
  walk.deadline =
      TickCount() +
      std::max(Script::kWalkTimeoutFloorTicks,
               static_cast<u64>(expected * Script::kWalkTimeoutSlack));
  return true;
}

EntryResult Took(bool done) {
  return done ? EntryResult::kDone : EntryResult::kGone;
}

} // namespace

u32 Script::AreaBGM() const {
  const auto *self = Self<Script_t>();
  return self ? SceneFile(static_cast<u32>(self->header)).AreaBGM() : 0;
}

u32 ScaOp::Group() const {
  const auto *self = Self<ScaOp_t>();
  return self ? static_cast<u32>(self->group) : 0;
}

u32 Script::Category() const {
  const auto *self = Self<Script_t>();
  return self ? static_cast<u32>(self->category) : 0;
}

u32 Script::CombinedNum() const {
  const auto *self = Self<Script_t>();
  return self ? static_cast<u32>(self->combinedNum) : 0;
}

u32 Script::Area() const { return CombinedNum() / 100u; }

u32 Script::Sub() const { return CombinedNum() % 100u; }

u32 Script::CloseUp() const {
  const auto *self = Self<Script_t>();
  return self ? static_cast<u32>(self->closeUp) : 0;
}

u32 Script::TextBox() const {
  const auto *self = Self<Script_t>();
  return self ? static_cast<u32>(self->textBox) : 0;
}

ScaOp Script::CurrentOp() const {
  const auto *self = Self<Script_t>();
  return ScaOp(self ? static_cast<u32>(self->pc) : 0);
}

bool Script::Busy() const {
  const auto *self = Self<Script_t>();
  return self && static_cast<u32>(self->state) != 0;
}

std::optional<u32> Script::LocalVar(u32 index) const {
  const auto *self = Self<Script_t>();
  if (!self || index >= kLocalVarCount || !self->locals)
    return std::nullopt;
  const auto *word = mem::try_at<const be_u32>(
      static_cast<u32>(self->locals) + index * sizeof(be_u32));
  if (!word)
    return std::nullopt;
  return static_cast<u32>(*word);
}

bool Script::SetLocalVar(u32 index, u32 value) {
  const auto *self = Self<Script_t>();
  if (!self || index >= kLocalVarCount || !self->locals)
    return false;
  return mem::try_store<u32>(
      static_cast<u32>(self->locals) + index * sizeof(be_u32), value);
}

bool Script::SetNextStage(u32 category, u32 combinedNum) {
  auto *self = Self<Script_t>();
  if (!self)
    return false;
  self->nextCategory = category;
  self->nextCombinedNum = combinedNum;
  return true;
}

bool Script::EnterWarpedState() {
  auto *self = Self<Script_t>();
  if (!self)
    return false;
  self->state = kStateWarped;
  self->nextState = kStateIdle;
  return true;
}

u32 Script::EntryId() const {
  const auto *self = Self<Script_t>();
  return self ? SceneEntry(static_cast<u32>(self->entry)).Id() : 0;
}

u32 Script::Entry() const {
  const auto *self = Self<Script_t>();
  return self ? static_cast<u32>(self->entry) : 0;
}

u32 Script::Block() const {
  const auto *self = Self<Script_t>();
  return self ? static_cast<u32>(self->block) : 0;
}

u32 Script::BlockCodeStart() const {
  return SceneBlock(Block()).CodeStart();
}

u32 Script::BlockCodeSize() const {
  return SceneBlock(Block()).CodeSize();
}

u32 Script::BlockStart() const {
  const auto *self = Self<Script_t>();
  return self ? static_cast<u32>(self->blockStart) : 0;
}

u32 Script::BlockSize() const {
  const auto *self = Self<Script_t>();
  return self ? static_cast<u32>(self->blockSize) : 0;
}

bool Script::SetProgram(u32 start, u32 size, u32 currentOp) {
  auto *self = Self<Script_t>();
  if (!self)
    return false;
  self->blockStart = start;
  self->blockSize = size;
  self->pc = currentOp;
  return true;
}

bool Script::ClearPhase() {
  auto *self = Self<Script_t>();
  if (!self)
    return false;
  self->phase = 0u;
  return true;
}

engine::SceneFile Script::Scene() const {
  const auto *self = Self<Script_t>();
  return engine::SceneFile(self ? static_cast<u32>(self->scene) : 0);
}

SceneEntry Script::FindEntry(u32 id) const {
  SceneEntry entry = Scene().FirstEntry();
  for (u32 n = 0; entry && n < kMaxEntryWalk; ++n, entry = entry.Next())
    if (entry.Id() == id)
      return entry;
  return SceneEntry();
}

std::vector<u32> Script::EntryIds() const {
  std::vector<u32> ids;
  SceneEntry entry = Scene().FirstEntry();
  for (u32 n = 0; entry && n < kMaxEntryWalk; ++n, entry = entry.Next())
    ids.push_back(entry.Id());
  return ids;
}

std::optional<SceneEntryType> Script::EntryType(u32 id) const {
  const auto live = Resolve(*this, id);
  if (!live)
    return std::nullopt;
  return live->type;
}

std::optional<bool> Script::EntryVisible(u32 id) const {
  const auto live = Resolve(*this, id);
  if (!live)
    return std::nullopt;
  if (g_host->Hidden(UID(), id) || g_host->Pending(UID(), id))
    return false;
  switch (live->type) {
  case SceneEntryType::Spawn:
    return NpcTask(live->runtime).Visible();
  case SceneEntryType::Link:
    return (GimmickTask(live->runtime).Flags() & kTaskFlagHidden) == 0;
  default:
    return true;
  }
}

std::optional<Vec3> Script::EntryPosition(u32 id) const {
  const auto live = Resolve(*this, id);
  if (!live)
    return std::nullopt;
  if (g_host->Pending(UID(), id))
    return live->entry.Position();
  switch (live->type) {
  case SceneEntryType::Spawn:
    return NpcTask(live->runtime).Position();
  case SceneEntryType::Link:
    if (const auto part = GimmickTask(live->runtime).Position())
      return part;
    return live->entry.Position();
  default:
    return live->entry.Position();
  }
}

std::optional<f32> Script::EntryFacing(u32 id) const {
  const auto live = Resolve(*this, id);
  if (!live)
    return std::nullopt;
  if (g_host->Pending(UID(), id))
    return live->entry.Facing() * kRadiansToDegrees;
  switch (live->type) {
  case SceneEntryType::Spawn:
    return NpcTask(live->runtime).Yaw() * kRadiansToDegrees;
  case SceneEntryType::Link:
    if (const auto yaw = GimmickTask(live->runtime).Yaw())
      return *yaw * kRadiansToDegrees;
    return live->entry.Facing() * kRadiansToDegrees;
  case SceneEntryType::Box:
  case SceneEntryType::Warp:
    return live->entry.Facing() * kRadiansToDegrees;
  case SceneEntryType::Zone:
    return live->entry.Facing();
  default:
    return std::nullopt;
  }
}

std::optional<u32> Script::EntryModel(u32 id) const {
  const auto live = Resolve(*this, id);
  if (!live || live->type != SceneEntryType::Spawn)
    return std::nullopt;
  return NpcTask(live->runtime).Model();
}

std::optional<f32> Script::EntryRadius(u32 id) const {
  const auto live = Resolve(*this, id);
  if (!live || live->type != SceneEntryType::Zone)
    return std::nullopt;
  return live->entry.Radius();
}

std::optional<SceneMovement> Script::EntryMovement(u32 id) const {
  const auto live = Resolve(*this, id);
  if (!live || live->type != SceneEntryType::Spawn)
    return std::nullopt;
  const NpcTask npc(live->runtime);
  SceneMovement movement;
  if (g_host->Hidden(UID(), id) || !npc.Visible() ||
      npc.MoveMode() == SceneMoveMode::Stand)
    return movement;
  if (npc.MoveMode() != SceneMoveMode::Wander ||
      npc.MoveArea() != SceneMoveArea::Circle)
    return std::nullopt;
  movement.mode = SceneMoveMode::Wander;
  movement.area = SceneMoveArea::Circle;
  movement.radius = live->entry.Radius();
  const f32 step = std::round((npc.WalkSpeed() - SceneMovement::kSpeedBase) /
                              SceneMovement::kSpeedPerStep);
  movement.speedStep = static_cast<u32>(
      std::clamp(step, 0.0f, static_cast<f32>(SceneMovement::kSpeedStepMax)));
  movement.pauseLevel = npc.PauseLevel();
  return movement;
}

EntryResult Script::HideEntry(u32 id) {
  auto live = Resolve(*this, id);
  if (!live)
    return EntryResult::kGone;
  if (g_host->Hidden(UID(), id))
    return EntryResult::kUnchanged;
  switch (live->type) {
  case SceneEntryType::Spawn:
    if (g_host->Pending(UID(), id)) {
      g_host->hidden[UID()].emplace(id, 0);
      return EntryResult::kDone;
    }
    SyncPlacement(NpcTask(live->runtime), live->entry);
    g_host->hidden[UID()].emplace(id, 0);
    CharApplyEntry(Address(), live->entry.Address());
    return EntryResult::kDone;
  case SceneEntryType::Box:
    g_host->hidden[UID()].emplace(id, 0);
    SetBoxDisabled(live->runtime, true);
    return EntryResult::kDone;
  case SceneEntryType::Zone:
    g_host->hidden[UID()].emplace(id, 0);
    return EntryResult::kDone;
  case SceneEntryType::Link: {
    GimmickTask chest(live->runtime);
    g_host->hidden[UID()].emplace(id, chest.Visible());
    chest.SetFlag(kTaskFlagHidden, true);
    return EntryResult::kDone;
  }
  default:
    return EntryResult::kWrongType;
  }
}

EntryResult Script::ShowEntry(u32 id) {
  auto live = Resolve(*this, id);
  if (!live)
    return EntryResult::kGone;
  const bool hidden = g_host->Hidden(UID(), id);
  if (live->type == SceneEntryType::Spawn && g_host->Pending(UID(), id)) {
    if (!hidden)
      return EntryResult::kUnchanged;
    g_host->Unhide(UID(), id);
    return EntryResult::kDone;
  }
  if (live->type == SceneEntryType::Spawn) {
    NpcTask npc(live->runtime);
    if (!hidden && npc.Visible())
      return EntryResult::kUnchanged;
    if (hidden)
      g_host->Unhide(UID(), id);
    SyncPlacement(npc, live->entry);
    npc.SetFlag(kTaskFlagHidden, false);
    CharApplyEntry(Address(), live->entry.Address());
    return Took(npc.Shown());
  }
  if (!hidden)
    return EntryResult::kUnchanged;
  switch (live->type) {
  case SceneEntryType::Box:
    g_host->Unhide(UID(), id);
    SetBoxDisabled(live->runtime, false);
    return EntryResult::kDone;
  case SceneEntryType::Zone:
    g_host->Unhide(UID(), id);
    return EntryResult::kDone;
  case SceneEntryType::Link: {
    GimmickTask chest(live->runtime);
    const u32 restore = g_host->hidden[UID()][id];
    g_host->Unhide(UID(), id);
    chest.SetFlag(kTaskFlagHidden, false);
    if (chest.Visible() != restore)
      chest.SetVisible(restore);
    return EntryResult::kDone;
  }
  default:
    return EntryResult::kWrongType;
  }
}

EntryResult Script::MoveEntry(u32 id, const Vec3 &position) {
  auto live = Resolve(*this, id);
  if (!live)
    return EntryResult::kGone;
  switch (live->type) {
  case SceneEntryType::Spawn: {
    if (g_host->Pending(UID(), id))
      return Took(live->entry.SetPosition(position));
    NpcTask npc(live->runtime);
    if (npc.Carried())
      return EntryResult::kCarried;
    live->entry.SetPosition(position);
    return Took(npc.Teleport(position, !g_host->Hidden(UID(), id)));
  }
  case SceneEntryType::Link: {
    GimmickTask chest(live->runtime);
    if (!chest.HasInstance())
      return EntryResult::kNoModel;
    live->entry.SetPosition(position);
    return Took(chest.SetPosition(position));
  }
  case SceneEntryType::Box:
  case SceneEntryType::Zone:
  case SceneEntryType::Warp:
    return Took(live->entry.SetPosition(position));
  default:
    return EntryResult::kWrongType;
  }
}

EntryResult Script::FaceEntry(u32 id, f32 degrees) {
  auto live = Resolve(*this, id);
  if (!live)
    return EntryResult::kGone;
  const f32 radians = degrees * kDegreesToRadians;
  switch (live->type) {
  case SceneEntryType::Spawn: {
    if (g_host->Pending(UID(), id))
      return Took(live->entry.SetFacing(radians));
    NpcTask npc(live->runtime);
    if (npc.Carried())
      return EntryResult::kCarried;
    live->entry.SetFacing(radians);
    return Took(npc.SetYaw(radians));
  }
  case SceneEntryType::Link: {
    GimmickTask chest(live->runtime);
    if (!chest.HasInstance())
      return EntryResult::kNoModel;
    live->entry.SetFacing(radians);
    return Took(chest.SetYaw(radians));
  }
  default:
    return EntryResult::kWrongType;
  }
}

EntryResult Script::MovementEntry(u32 id, const SceneMovement &movement) {
  auto live = Resolve(*this, id);
  if (!live)
    return EntryResult::kGone;
  if (live->type != SceneEntryType::Spawn)
    return EntryResult::kWrongType;
  if (g_host->Hidden(UID(), id))
    return EntryResult::kHidden;
  if (g_host->Pending(UID(), id))
    return EntryResult::kSpawning;
  NpcTask npc(live->runtime);
  if (!npc.Steerable())
    return EntryResult::kNotSteerable;
  SceneBlock block(EvaluateConditions(Address(), live->entry.Address()));
  if (!block)
    return EntryResult::kGone;
  g_host->DropWalk(UID(), id, npc, live->entry);
  if (movement.mode != SceneMoveMode::Stand) {
    block.SetRenderFlags(movement.RenderFlags(block.RenderFlags()));
    block.SetInteractionRadius(movement.radius);
  }
  block.SetSpawnMode(movement.SpawnMode());
  SyncPlacement(npc, live->entry);
  CharApplyEntry(Address(), live->entry.Address());
  if (Busy() && EntryId() == id)
    npc.HoldForTalk();
  return EntryResult::kDone;
}

std::optional<bool> Script::EntryWandering(u32 id) const {
  const auto live = Resolve(*this, id);
  if (!live)
    return std::nullopt;
  if (live->type != SceneEntryType::Spawn || g_host->Hidden(UID(), id))
    return false;
  return NpcTask(live->runtime).MoveMode() == SceneMoveMode::Wander;
}

bool Script::MoveCharacter(u32 entryId, const Vec3 &target, f32 yaw) {
  auto *self = Self<Script_t>();
  const u32 call = g_host->MoveCharacterCall();
  auto *words = mem::try_at<MoveCharacterCall_t>(call);
  if (!self || !words)
    return false;
  mem::Zero(call, static_cast<u32>(sizeof(MoveCharacterCall_t)));
  MoveCharacterRecord_t &record = words->record;
  record.header.opcode = static_cast<u32>(SceneOp::MoveCharacter);
  record.header.size = static_cast<u32>(sizeof(MoveCharacterRecord_t));
  record.targetType = static_cast<u32>(MoveTarget::Npc);
  record.moveType = static_cast<u32>(MoveType::ToPoint);
  record.x = target[0];
  record.y = target[1];
  record.z = target[2];
  record.yaw = yaw;
  record.entry = entryId;
  record.flags = kMoveFlagProbeWalls;
  words->recordAddress = call;

  // The handler asks for the player to be held as a conversation holds it,
  // which only the end of a script undoes.
  const u32 hold = static_cast<u32>(self->playerHoldPending);
  OpMoveCharacter(Address(),
                  call + static_cast<u32>(sizeof(MoveCharacterRecord_t)));
  self->playerHoldPending = hold;
  return NpcTask(FindEntry(entryId).Runtime()).Walking();
}

EntryResult Script::WalkEntry(u32 id, const Vec3 &target,
                              std::optional<f32> facing) {
  const auto live = Resolve(*this, id);
  if (!live)
    return EntryResult::kGone;
  if (live->type != SceneEntryType::Spawn)
    return EntryResult::kWrongType;
  if (g_host->Hidden(UID(), id))
    return EntryResult::kHidden;
  if (g_host->Pending(UID(), id))
    return EntryResult::kSpawning;
  const NpcTask npc(live->runtime);
  if (!npc.Steerable())
    return EntryResult::kNotSteerable;
  Walk walk;
  walk.target = target;
  if (facing)
    walk.yaw = *facing * kDegreesToRadians;
  if (!Busy() && !IssueWalk(*this, id, npc, walk))
    return EntryResult::kGone;
  g_host->walks[UID()][id] = walk;
  return EntryResult::kDone;
}

bool Script::EntryWalking(u32 id) const {
  const auto it = g_host->walks.find(UID());
  return it != g_host->walks.end() && it->second.contains(id);
}

void Script::PollWalks() {
  if (g_host->walks.empty())
    return;
  Script script = Game::Get().ScriptManTask().Script();
  const auto it = g_host->walks.find(script.UID());
  if (it == g_host->walks.end()) {
    g_host->walks.clear();
    return;
  }
  const bool busy = script.Busy();
  const u64 tick = TickCount();
  for (auto walk = it->second.begin(); walk != it->second.end();) {
    const auto live = Resolve(script, walk->first);
    bool done = !live || live->type != SceneEntryType::Spawn;
    if (!done) {
      NpcTask npc(live->runtime);
      Walk &state = walk->second;
      if (!state.issued) {
        done = !busy && !(npc.Steerable() &&
                          IssueWalk(script, walk->first, npc, state));
      } else if (busy || !npc.Walking() || tick >= state.deadline) {
        SettleWalk(npc, live->entry);
        done = true;
      } else if (!state.yaw && npc.Turning()) {
        npc.SetWalkYaw(npc.Yaw());
      }
    }
    walk = done ? it->second.erase(walk) : std::next(walk);
  }
  if (it->second.empty())
    g_host->walks.erase(it);
}

void Script::ClearWalks(const Script &script) {
  if (script.UID())
    g_host->walks.erase(script.UID());
}

void Script::AttachTitle() { g_host.emplace(); }

void Script::DetachTitle() { g_host.reset(); }

bool Script::HoldEntryForTalk(u32 id) {
  const auto live = Resolve(*this, id);
  if (!live || live->type != SceneEntryType::Spawn)
    return false;
  NpcTask npc(live->runtime);
  g_host->DropWalk(UID(), id, npc, live->entry);
  return npc.HoldForTalk();
}

bool Script::EntryHidden(const Script &script, u32 entry) {
  if (g_host->hidden.empty() && g_host->pending.empty())
    return false;
  const u32 id = mem::try_load<u32>(entry);
  return g_host->Hidden(script.UID(), id) || g_host->Pending(script.UID(), id);
}

void Script::ClearHidden(const Script &script) {
  if (script.UID())
    g_host->hidden.erase(script.UID());
}

bool Script::AddNPC(const DefinedEntry &e) {
  auto *self = Self<Script_t>();
  const engine::ScriptManTask root = Game::Get().ScriptManTask();
  if (!self || e.definition.kind != EntryKind::Npc || e.id == 0 ||
      e.definition.model == 0 || !g_host->loaded.contains(UID()) ||
      root.Script().UID() != UID() || root.SceneState() != kSceneStateIdle ||
      static_cast<u32>(self->cleanedUp) != 0 || FindEntry(e.id))
    return false;

  SceneFile scene = Scene();
  SceneEntry tail;
  u32 walked = 0;
  for (SceneEntry at = scene.FirstEntry(); at && walked < kMaxEntryWalk;
       ++walked, at = at.Next())
    tail = at;
  if (!scene || walked >= kMaxEntryWalk)
    return false;

  constexpr u32 kBytes = SceneImage::kLinkedNPCBytes;
  const u32 record = mem::TitleAlloc(kBytes);
  const std::vector<u8> bytes = SceneImage::WriteLinkedNPC(e, record);
  u8 *target = mem::try_at<u8>(record);
  if (!target || !mem::readable(record, kBytes) ||
      bytes.size() != kBytes) {
    mem::TitleFree(record);
    return false;
  }
  std::memcpy(target, bytes.data(), bytes.size());

  const NpcTask npc = NpcTask::Create(record, e.id, e.definition.model);
  if (!npc) {
    mem::TitleFree(record);
    return false;
  }
  SceneEntry(record).SetRuntime(npc.Address());
  if (tail)
    tail.SetNext(record);
  else
    scene.SetFirstEntry(record);
  self->entryCount = static_cast<u32>(self->entryCount) + 1;
  g_host->added[UID()].push_back(record);
  g_host->pending[UID()].insert(e.id);
  return true;
}

void Script::PollAdded() {
  if (g_host->pending.empty())
    return;
  const Script script = Game::Get().ScriptManTask().Script();
  const auto it = g_host->pending.find(script.UID());
  if (it == g_host->pending.end())
    return;
  std::unordered_set<u32> &pending = it->second;
  for (auto id = pending.begin(); id != pending.end();) {
    const SceneEntry entry = script.FindEntry(*id);
    const NpcTask npc(entry.Runtime());
    if (!entry || !npc.BuiltFrom(entry.Address())) {
      id = pending.erase(id);
      continue;
    }
    if (!npc.Initialized()) {
      ++id;
      continue;
    }
    id = pending.erase(id);
    CharApplyEntry(script.Address(), entry.Address());
  }
  if (pending.empty())
    g_host->pending.erase(it);
}

bool Script::EntryPending(const Script &script, u32 entry) {
  if (g_host->pending.empty())
    return false;
  return g_host->Pending(script.UID(), mem::try_load<u32>(entry));
}

void Script::MarkLoaded(const Script &script) {
  if (script.UID())
    g_host->loaded.insert(script.UID());
}

void Script::ReapplyHidden() const {
  const auto it = g_host->hidden.find(UID());
  if (it == g_host->hidden.end())
    return;
  for (const auto &entry : it->second) {
    const auto live = Resolve(*this, entry.first);
    if (live && live->type == SceneEntryType::Link)
      GimmickTask(live->runtime).SetFlag(kTaskFlagHidden, true);
  }
}

engine::MapTask Script::Map() const {
  const auto *self = Self<Script_t>();
  return engine::MapTask(self ? static_cast<u32>(self->mapTask) : 0);
}

bool Script::SetScene(u32 address) {
  auto *self = Self<Script_t>();
  if (!self)
    return false;
  self->scene = address;
  return true;
}

engine::EneEmit Script::EneEmit() const {
  const auto *self = Self<Script_t>();
  return engine::EneEmit(self ? static_cast<u32>(self->eneEmit) : 0);
}

bool Script::EnemyReady(u32 id) const {
  const SceneEntry entry = FindEntry(id);
  if (!entry || entry.Type() != SceneEntryType::Enemy)
    return false;
  const auto *party = mem::try_at<const EnePtyTask_t>(entry.Runtime());
  return party && static_cast<u32>(party->firstEnemy) != 0;
}

std::string Script::ScenePath() const {
  const auto *self = Self<Script_t>();
  if (!self)
    return {};
  size_t len = 0;
  while (len < kScenePathCap && self->scenePath[len])
    ++len;
  return std::string(self->scenePath, len);
}

std::string Script::SceneStem() const {
  std::string path = ScenePath();
  const size_t slash = path.find_last_of("\\/");
  if (slash != std::string::npos)
    path.erase(0, slash + 1);
  const size_t dot = path.rfind('.');
  if (dot != std::string::npos)
    path.erase(dot);
  return path;
}

std::string Script::SceneFolder() const {
  const std::string path = ScenePath();
  const size_t file = path.find_last_of("\\/");
  if (file == std::string::npos || file == 0)
    return {};
  const size_t parent = path.find_last_of("\\/", file - 1);
  if (parent == std::string::npos)
    return {};
  return path.substr(parent + 1, file - parent - 1);
}

u32 Script::SearchPointCount() const {
  const auto *self = Self<Script_t>();
  return self ? static_cast<u32>(self->searchPointCount) : 0;
}

engine::SearchPoint Script::SearchPointAt(u32 index) const {
  const auto *self = Self<Script_t>();
  if (!self || index >= static_cast<u32>(self->searchPointCount))
    return engine::SearchPoint();
  const u32 first = static_cast<u32>(self->searchPoints);
  if (!first)
    return engine::SearchPoint();
  return engine::SearchPoint(
      first + index * static_cast<u32>(sizeof(engine::SearchPoint_t)));
}

std::string Script::Name() const {
  if (!Address())
    return {};
  return StageRecord::Name(Category(), CombinedNum());
}

std::string Script::DisplayName() const {
  return Address() ? StageRecord::Find(Category(), CombinedNum()).DisplayName()
                   : std::string{};
}

} // namespace bd::engine

// The top of the dispatch loop, with the instruction record in r8 and the
// script task in r31. Every pass of a block and every later frame of an
// instruction that takes time comes through here.
REX_MIDASM_HOOK(bdScriptOpDispatchHook,
                (u32 script, u32 record)) {
  bd::engine::OnScriptOpDispatch(script, record);
}
REX_MIDASM_AT(bdScriptOpDispatchHook, kbdScriptOpDispatchHook, before, r31, r8);

REX_DETOUR(bdScriptExecute, u32, (u32 script, u32 mode)) {
  u32 result = 0;
  if (bd::engine::LuaRunner::Get().Execute(bd::engine::Script(script), mode,
                                           result))
    return result;
  result = original(script, mode);
  bd::engine::AfterScriptExecute();
  return result;
}

namespace bd::engine {

u32 Script::ExecuteStock(u32 script, u32 mode) {
  const u32 result = bdScriptExecute_rex_detour::original(script, mode);
  AfterScriptExecute();
  return result;
}

} // namespace bd::engine

// A block ending while Lua still has instructions to run must not tear the
// dialog down. The one call of this is inside bdScriptExecute, and what
// follows it there is safe to repeat.
REX_EXTERN(__imp__bdScriptPostExecute);
REX_HOOK_RAW(bdScriptPostExecute) {
  if (bd::engine::LuaRunner::Get().HoldsTeardown(
          bd::engine::Script(ctx.r3.u32))) {
    ctx.r3.u64 = 0;
    return;
  }
  __imp__bdScriptPostExecute(ctx, base);
}

// Where the scene buffer is freed, for the unload and for a Script destroyed
// without one such as a return to the title. A stage that is still on the same
// address afterward would otherwise keep entities and functions that belong to
// the buffer that is gone.
REX_DETOUR(bdScriptResourceFree, u32, (u32 script)) {
  const bd::engine::Script task(script);
  bd::engine::LuaEntries::Get().OnSceneFreed(task);
  bd::engine::Script::ClearHidden(task);
  bd::engine::Script::ClearWalks(task);
  bd::engine::NpcTask::ClearLabels(task);
  const u32 result = original(script);
  bd::engine::g_host->FreeAdded(task);
  return result;
}

// bdScriptEntityUpdateAll applies every NPC entry at the end of a
// conversation, which would place an NPC AddNPC added before its model is
// loaded.
REX_EXTERN(__imp__bdScriptCharApplyEntry);
REX_HOOK_RAW(bdScriptCharApplyEntry) {
  if (bd::engine::Script::EntryPending(bd::engine::Script(ctx.r3.u32),
                                       ctx.r4.u32))
    return;
  __imp__bdScriptCharApplyEntry(ctx, base);
}

REX_MIDASM_HOOK(bdSceneImageSwapHook,
                (u32 script, u32 binarySlot)) {
  bd::engine::SwapSceneImage(script, binarySlot);
}
REX_MIDASM_AT(bdSceneImageSwapHook, kbdSceneImageSwapHook, before, r23, r31);

// Takes every entry Lua hid out of each search and refresh by reporting no
// block for it, which the callers read as an inactive entry. One branch while
// nothing is hidden.
REX_EXTERN(__imp__bdScriptEvaluateConditions);
REX_HOOK_RAW(bdScriptEvaluateConditions) {
  if (bd::engine::Script::EntryHidden(bd::engine::Script(ctx.r3.u32),
                                      ctx.r4.u32)) {
    ctx.r3.u64 = 0;
    return;
  }
  __imp__bdScriptEvaluateConditions(ctx, base);
}

// The refresh and the global show and hide both rewrite bit kTaskFlagHidden on
// every link task, so a hidden chest takes it back after either.
REX_EXTERN(__imp__bdScriptEntityUpdateAll);
REX_HOOK_RAW(bdScriptEntityUpdateAll) {
  const u32 script = ctx.r3.u32;
  __imp__bdScriptEntityUpdateAll(ctx, base);
  bd::engine::Script(script).ReapplyHidden();
}

REX_EXTERN(__imp__ScriptManTask__SetFieldSuspended);
REX_HOOK_RAW(ScriptManTask__SetFieldSuspended) {
  const bd::engine::ScriptManTask root(ctx.r3.u32);
  __imp__ScriptManTask__SetFieldSuspended(ctx, base);
  root.Script().ReapplyHidden();
}
