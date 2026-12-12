/**
 * @file    engine/chara/npc_task.h
 * @brief   The field NPC task, built from a scene entry of type Spawn, and the
 *          NPC manager that heads its list.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#pragma once

#include <cstddef>

#include <rex/types.h>

#include "engine/chara/chara.h"
#include "engine/object.h"
#include "engine/task.h"

namespace bd::engine {

class Script;
enum class SceneMoveMode : u32;
enum class SceneMoveArea : u32;

// TemplateChara<Npc>. The NpcTask position and rotation setters take this
// object, and the engine reaches them through its vtable.
struct TemplateCharaNpc_t {
  /* 0x0000 */ be_u32 vtable;
  /* 0x0004 */ u8 unk_0x0004[0x04];
  /* 0x0008 */ Chara_t chara;
};
static_assert(offsetof(TemplateCharaNpc_t, chara) == 0x0008);
REX_STATIC_ASSERT_SIZE(TemplateCharaNpc_t, 0x1AF8);

struct NpcTask_t {
  /* 0x0000 */ Task_t base;
  /* 0x0068 */ TemplateCharaNpc_t body;
  /* 0x1B60 */ u8 unk_0x1B60[0x1B68 - 0x1B60];
  /* 0x1B68 */ be_u32 entry;
  /* 0x1B6C */ u8 _pad1B6C[0x1B74 - 0x1B6C];
  /* 0x1B74 */ be_u32 model;
  /* 0x1B78 */ be_u32 moveMode;
  /* 0x1B7C */ be_u32 moveArea;
  /* 0x1B80 */ be_u32 routeCount;
  /* 0x1B84 */ u8 unk_0x1B84[0x1B88 - 0x1B84];
  /* 0x1B88 */ be_u32 npcManNext;
  /* 0x1B8C */ u8 unk_0x1B8C[0x1BA0 - 0x1B8C];
  /* 0x1BA0 */ be_u32 idleTargetHeld;
  /* 0x1BA4 */ u8 _pad1BA4[0x1BAC - 0x1BA4];
  /* 0x1BAC */ be_u32 state;
  /* 0x1BB0 */ be_u32 savedState;
  /* 0x1BB4 */ u8 _pad1BB4[0x1BCC - 0x1BB4];
  /* 0x1BCC */ be_f32 idleCenter[3];
  /* 0x1BD8 */ u8 unk_0x1BD8[0x1BE8 - 0x1BD8];
  /* 0x1BE8 */ be_u32 renderFlags;
  /* 0x1BEC */ u8 unk_0x1BEC[0x1BF0 - 0x1BEC];
  /* 0x1BF0 */ be_u32 pauseLevel;
  /* 0x1BF4 */ u8 unk_0x1BF4[0x1C28 - 0x1BF4];
  /* 0x1C28 */ be_u32 carrier;
  /* 0x1C2C */ u8 unk_0x1C2C[0x1C38 - 0x1C2C];
};
static_assert(offsetof(NpcTask_t, body) == 0x0068);
static_assert(offsetof(NpcTask_t, entry) == 0x1B68);
static_assert(offsetof(NpcTask_t, model) == 0x1B74);
static_assert(offsetof(NpcTask_t, moveMode) == 0x1B78);
static_assert(offsetof(NpcTask_t, moveArea) == 0x1B7C);
static_assert(offsetof(NpcTask_t, routeCount) == 0x1B80);
static_assert(offsetof(NpcTask_t, npcManNext) == 0x1B88);
static_assert(offsetof(NpcTask_t, idleTargetHeld) == 0x1BA0);
static_assert(offsetof(NpcTask_t, state) == 0x1BAC);
static_assert(offsetof(NpcTask_t, savedState) == 0x1BB0);
static_assert(offsetof(NpcTask_t, idleCenter) == 0x1BCC);
static_assert(offsetof(NpcTask_t, renderFlags) == 0x1BE8);
static_assert(offsetof(NpcTask_t, pauseLevel) == 0x1BF0);
static_assert(offsetof(NpcTask_t, carrier) == 0x1C28);
REX_STATIC_ASSERT_SIZE(NpcTask_t, 0x1C38);

struct NpcManTask_t {
  /* 0x00 */ u8 _pad00[0x70];
  /* 0x70 */ be_u32 firstNpc;
};
static_assert(offsetof(NpcManTask_t, firstNpc) == 0x70);

// A field NPC, built from a scene entry of type Spawn. Every method refuses
// and reads a fallback once the task is gone.
class NpcTask : public Task {
public:
  NpcTask() = default;
  explicit NpcTask(u32 address) : Task(address) {}

  engine::Chara Chara() const;

  // Whether the task was built from the entry at this address.
  bool BuiltFrom(u32 entry) const;

  // The scene entry the task was built from.
  u32 Entry() const;

  // Drawn and updated: the engine's own rule, flag bit kTaskFlagHidden clear
  // and the shown word nonzero.
  bool Visible() const;
  bool Shown() const;

  // Another object carries this one, and the position setter forwards to it.
  bool Carried() const;

  Vec3 Position() const;
  f32 Yaw() const;

  // The way bdScriptOpTeleportChar places an NPC: position, then the walk
  // state cleared. resetState also puts the state word where the teleport
  // does, which a hidden NPC keeps clear of.
  bool Teleport(const Vec3 &position, bool resetState);
  bool SetYaw(f32 radians);

  // Drawn, on its own feet and of a model the idle and walk states serve, so
  // a wander or a walk can be given to it.
  bool Steerable() const;

  // Stands for a conversation the way show_message leaves the NPC it runs on.
  // The end of the script puts the idle state back.
  bool HoldForTalk();

  // A move_character walk is under way, by the test the engine's own wait
  // uses. Turning is its last step, the turn to the yaw the walk was given.
  bool Walking() const;
  bool Turning() const;
  bool SetWalkYaw(f32 radians);

  // The speed scale the last refresh took from the block, 1.0 to 4.0.
  f32 WalkSpeed() const;

  u32 Model() const;
  SceneMoveMode MoveMode() const;
  SceneMoveArea MoveArea() const;
  u32 PauseLevel() const;

  // Stops a walk where the NPC stands and gives it back to its idle
  // behavior, which takes that spot as its center.
  bool EndWalk();

  // Builds the NPC task the field load step builds for an NPC entry, under
  // the NPC manager and with its update held. The engine frees it with the
  // map. Empty when there is no NPC manager or no memory.
  static NpcTask Create(u32 entry, u32 entryId, u32 model);

  // Its Init has returned nonzero, which for an NPC means its model is loaded.
  bool Initialized() const;

  // The names Lua gave the NPCs of a Script, which Draw prints over their
  // heads, freed with its scene.
  static void ClearLabels(const Script &script);

  // Before the title launches.
  static void AttachTitle();

  // After the title unloaded. Resets the constructor argument block and the
  // labels without touching game memory.
  static void DetachTitle();
};

} // namespace bd::engine
