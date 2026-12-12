/**
 * @file    engine/script.h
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

class MapTask;
class SceneEntry;
class SceneFile;
class SearchPoint;
struct DefinedEntry;
struct SceneMovement;
struct SceneTeam;
enum class SceneEntryType : u32;

// Script area category, named for the stage-name prefix each one selects.
enum class AreaCategory : u32 {
  Gr = 0,
  Bg = 1,
  Bi = 2,
  Dg = 3,
  Wd = 4,
  Wc = 5,
  Eb = 6,
  Sp = 7,
  Bt = 8,
};

enum class StemResult : u8 { Ok, Malformed, Unsupported };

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

  // After the title unloaded. Clears the hidden, added and labeled entries,
  // the walks and the host text without touching game memory.
  static void ResetHostState();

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

  // The enemy teams the stage loaded from its etl file, in index order. Empty
  // before that load is done.
  std::vector<SceneTeam> Teams() const;

  // Replaces those teams with an etl file's bytes and has the engine link
  // them as it links a file it read. The engine reads the etl before the
  // scene, so this is how a team defined while the scene loads reaches it.
  // False before the etl load is done or when the memory could not be had.
  bool SetTeams(std::span<const u8> file);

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
  static std::string Name(u32 category, u32 combinedNum);

  // Empty until bdMapDataInit fills the stage table.
  static std::vector<std::string> Names(AreaCategory category);

  // What the game calls this stage on screen, e.g. "Ancient Hospital Ruins -
  // 1F". Empty when namelist_map has no row for it.
  std::string DisplayName() const;
  static std::string DisplayName(u32 category, u32 combinedNum);

  // Mirrors bdStageNameBuild: the stem from a category and a combinedNum,
  // empty for a category with no stem.
  static void BuildName(char *out, size_t cap, u32 cat, u32 num);

  // The inverse of BuildName for a field stem such as bg99_03 or bi01a02.
  // Unsupported names a cube, world, event or battle stage, which has a stem
  // but no field scene to load.
  static StemResult ParseName(std::string_view stem, AreaCategory &category,
                              u32 &combinedNum);

  // The stock bdScriptExecute, followed by the OnPreScriptOpRun bookkeeping
  // that follows every call of it. Valid only inside the bdScriptExecute
  // detour.
  static u32 ExecuteStock(u32 script, u32 mode);

  // The track number the scene header names as the area's own music, one
  // based, or zero for none.
  u32 AreaBGM() const;

  // Host text for the message windows. The lookup of a message record serves
  // these under reserved ids in place of a stage message, and a choice reads
  // its options from kChoiceGroupId, whose records follow each other. One set
  // is live at a time, from OpenText until CloseText or the next OpenText.
  static constexpr u32 kTextIdFirst = 195000;
  static constexpr u32 kTextMaxMessages = 16;
  static constexpr u32 kChoiceGroupId = 60000;
  static constexpr u32 kChoiceMaxOptions = 4;
  // The destination word of a transition2 that names kChoiceGroupId.
  static constexpr u32 kChoiceDestination = 0x10000 + kChoiceGroupId;

  struct Text {
    std::vector<std::u16string> messages; // message i has id kTextIdFirst + i
    std::vector<std::u16string> options;
    // The last message is the prompt of a choice. Its window then stays up
    // with its text while the options show, as a stock prompt's does.
    bool choiceFollows = false;
  };

  // What the message window can draw: ASCII and Latin-1. The characters that
  // start a control code are dropped, any other character becomes '?', and a
  // line break is kept when lines is set and becomes a space otherwise.
  // altered is set when a character was dropped or replaced.
  static std::u16string DrawableText(std::string_view utf8, bool lines,
                                     bool *altered = nullptr);

  // Text cut into windows. A window holds three rows of text under the plate,
  // counted by a conservative wrap width and by forced line breaks, and about
  // 140 characters. Empty when nothing is left to show.
  static std::vector<std::u16string> TextPages(std::string_view utf8,
                                               bool *altered = nullptr);

  // One choice option, cut to the 63 characters the menu copies.
  static std::u16string OptionText(std::string_view utf8,
                                   bool *altered = nullptr);

  // Puts text into engine memory. A line break in a message starts the next
  // of the three rows a message record carries. speaker names the plate of
  // every message, and the plate is blank when it is empty. With no speaker
  // the plate is the game's own name for speakerModel, the character number
  // the record carries, which the engine also uses to find the speaker. False
  // when the memory could not be had.
  static bool OpenText(const Text &text,
                       std::optional<std::string_view> speaker,
                       u32 speakerModel);
  static void CloseText();

  static u32 WriteMessageRecord(u32 id, std::u16string_view page);
};

} // namespace bd::engine
