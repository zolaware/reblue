/**
 * @file    engine/script/script.h
 * @brief   The stage script the ScriptManTask is running: its area identity,
 *          the names built from it, and the scene and search points loaded
 *          under it.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#pragma once

#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <rex/types.h>

#include "engine/task.h"

namespace bd::engine {

class EneEmit;
class MapTask;
class SceneEntry;
class SceneFile;
class SearchPoint;
struct DefinedEntry;
struct SceneMovement;
enum class SceneEntryType : u32;

enum class EntryResult : u8 {
  kDone,
  kUnchanged,
  kGone,
  kWrongType,
  kCarried,
  kNoModel,
  kHidden,
  kSpawning,
  kNotSteerable,
};

// One SCA opcode record, as the script VM is about to run it.
class ScaOp : public Object {
public:
  ScaOp() = default;
  explicit ScaOp(u32 address) : Object(address) {}

  // The engine builds a sequence id as group * 1000 + number, reading a
  // group of 0 as 1.
  u32 Group() const;
};

class Script : public Task {
public:
  Script() = default;
  explicit Script(u32 address) : Task(address) {}

  u32 Category() const;    // area kind, selects the stage-name prefix
  u32 CombinedNum() const; // area * 100 + sub
  u32 Area() const;
  u32 Sub() const;

  // The FreeDfsTask that shows whoever is talking, zero when none is up, and
  // the ScriptWindow of the text.
  u32 CloseUp() const;
  u32 TextBox() const;

  ScaOp CurrentOp() const;

  bool Busy() const;

  // The scene's local variable array, indexed below kLocalVarCount. Empty
  // when the scene has no array or the index is out of range.
  static constexpr u32 kLocalVarCount = 256;
  std::optional<u32> LocalVar(u32 index) const;
  bool SetLocalVar(u32 index, u32 value);

  // The stage the Script moves to next, which the map change and the camp
  // warp both record ahead of the load.
  bool SetNextStage(u32 category, u32 combinedNum);

  // The state the camp warp leaves the Script in once the load is queued.
  bool EnterWarpedState();

  // The id of the entry whose script is running, zero when none is.
  u32 EntryId() const;

  // The running entry's record, zero when no interaction is running.
  u32 Entry() const;

  // The block record the running entry selected, and the bytecode that record
  // owns.
  u32 Block() const;
  u32 BlockCodeStart() const;
  u32 BlockCodeSize() const;

  // The span of bytecode the dispatcher is walking: where it starts, how long
  // it is, and the current op (CurrentOp) within it.
  u32 BlockStart() const;
  u32 BlockSize() const;
  bool SetProgram(u32 start, u32 size, u32 currentOp);

  // The state word a multi frame instruction keeps between frames.
  bool ClearPhase();

  engine::SceneFile Scene() const;

  // The entry of the loaded scene with this id, empty when the scene has none.
  SceneEntry FindEntry(u32 id) const;
  std::vector<u32> EntryIds() const;

  // Live control of one entry by id, from any frame while the stage is up.
  // Each call finds the entry and checks its runtime object again, so an id
  // the scene lost, or an object the engine freed, is refused. Enemy entries
  // are read and never touched.

  // The entry's type, empty when the entry cannot be controlled right now.
  std::optional<SceneEntryType> EntryType(u32 id) const;
  std::optional<bool> EntryVisible(u32 id) const;
  std::optional<Vec3> EntryPosition(u32 id) const;

  std::optional<f32> EntryFacing(u32 id) const;
  std::optional<u32> EntryModel(u32 id) const;
  std::optional<f32> EntryRadius(u32 id) const;
  std::optional<SceneMovement> EntryMovement(u32 id) const;

  // True only when something changed.
  EntryResult HideEntry(u32 id);
  EntryResult ShowEntry(u32 id);
  EntryResult MoveEntry(u32 id, const Vec3 &position);
  EntryResult FaceEntry(u32 id, f32 degrees);

  // Gives an NPC entry's active block the movement and refreshes the NPC from
  // it, with the entry moved to where the NPC stands. A Stand movement only
  // clears the block's mode. It ends a walk WalkEntry started. False for an
  // NPC that is hidden, carried or not steerable.
  EntryResult MovementEntry(u32 id, const SceneMovement &movement);

  // Whether the NPC entry wanders. Empty when the entry does
  // not resolve.
  std::optional<bool> EntryWandering(u32 id) const;

  // The move_character opcode on an NPC entry, run outside a script: a walk
  // to the point with the wall probe on, ending in a turn to yaw in radians.
  bool MoveCharacter(u32 entryId, const Vec3 &target, f32 yaw);

  // Walks an NPC entry to the point and, when facing is given, turns it to
  // that many degrees there. A call made while a script runs starts when the
  // script ends. A second call replaces the first. PollWalks ends the walk on
  // arrival, when a script starts and after kWalkTimeoutFloorTicks or
  // kWalkTimeoutSlack times the expected walk time, whichever is longer.
  static constexpr u64 kWalkTimeoutFloorTicks = 150;
  static constexpr f32 kWalkTimeoutSlack = 3.0f;
  EntryResult WalkEntry(u32 id, const Vec3 &target,
                        std::optional<f32> facing);
  bool EntryWalking(u32 id) const;

  // Engine thread only, from the bdMainGameStep detour after the step.
  static void PollWalks();
  static void ClearWalks(const Script &script);

  // Before the title launches.
  static void AttachTitle();

  // After the title unloaded. Clears the hidden and added entries and the
  // walks without touching game memory.
  static void DetachTitle();

  // Stops the NPC entry for the conversation that is starting on it, ending
  // a walk WalkEntry started.
  bool HoldEntryForTalk(u32 id);

  // The ids hidden through HideEntry are kept host side per Script. The
  // engine's condition evaluator reports no block for them, which takes them
  // out of every search and refresh. An entry AddNPC added reads
  // hidden until its NPC is placed.
  static bool EntryHidden(const Script &script, u32 entry);
  static void ClearHidden(const Script &script);

  // Adds an NPC entry to the scene of the map that is up, as the load step
  // adds one: the entry after the last one and its NPC task, which PollAdded
  // places once its model is loaded. The entry and its NPC go with the map.
  // False when this is not the current map or its load is not done, a map
  // change is under way, the id is taken, the model is zero or the memory
  // could not be had.
  bool AddNPC(const DefinedEntry &e);

  // Engine thread only, from the bdMainGameStep detour after the step.
  static void PollAdded();

  // Whether the entry at this address waits for PollAdded to place its NPC.
  static bool EntryPending(const Script &script, u32 entry);

  // From the bdFieldAreaLoadStep detour, once the step reports the load done.
  static void MarkLoaded(const Script &script);

  // Sets the hidden bit again on every hidden link task, which the engine's
  // own show and refresh passes clear.
  void ReapplyHidden() const;

  // The field map task this stage loaded, empty before the load and after the
  // unload.
  engine::MapTask Map() const;

  // Replaces the scene image the load step copied. The caller frees the old
  // one.
  bool SetScene(u32 address);

  // The task that holds the stage's enemy teams.
  engine::EneEmit EneEmit() const;

  // Whether the entry is an enemy whose party the engine built with at least
  // one enemy in it, which the battle opcode takes for granted.
  bool EnemyReady(u32 id) const;

  std::string ScenePath() const;

  // The file name of the scene without its folder or extension, such as
  // "sc01_0099_03", and the folder it sits in under script, such as "town".
  // Both are empty before the load names the scene, and the folder is empty
  // for a scene directly under script.
  std::string SceneStem() const;
  std::string SceneFolder() const;

  u32 SearchPointCount() const;
  engine::SearchPoint SearchPointAt(u32 index) const;

  // Built the way bdStageNameBuild does, e.g. "bg03_01". Empty when the
  // category has no known prefix.
  std::string Name() const;

  // What the game calls this stage on screen, e.g. "Ancient Hospital Ruins -
  // 1F". Empty when namelist_map has no row for it.
  std::string DisplayName() const;

  // The track number the scene header names as the area's own music, one
  // based, or zero for none.
  u32 AreaBGM() const;

  // The stock bdScriptExecute, followed by the OnPreScriptOpRun bookkeeping
  // that follows every call of it. Valid only inside the bdScriptExecute
  // detour.
  static u32 ExecuteStock(u32 script, u32 mode);
};

} // namespace bd::engine
