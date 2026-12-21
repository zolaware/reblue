/**
 * @file    engine/script/scene_file.h
 * @brief   The stage scene the field loader relocated in place: its entries,
 *          the condition blocks under each, and the search points the it CSV
 *          placed. SceneImage is the same file as plain bytes, for growing it
 *          before the engine links it.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <array>
#include <cstddef>
#include <functional>
#include <initializer_list>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <rex/types.h>

#include "engine/chara/chara.h"
#include "engine/mirror.h"
#include "engine/object.h"

namespace bd::engine {

enum class SceneEntryType : u32 {
  Spawn = 0,
  Box = 1,
  Zone = 2,
  Enemy = 3,
  Link = 4,
  Entity = 5,
  Warp = 6,
};

inline constexpr std::array<EnumEntry, 6> kEntityTypeEntries{{
    EnumEntry::Of("npc", SceneEntryType::Spawn),
    EnumEntry::Of("box", SceneEntryType::Box),
    EnumEntry::Of("zone", SceneEntryType::Zone),
    EnumEntry::Of("enemy", SceneEntryType::Enemy),
    EnumEntry::Of("link", SceneEntryType::Link),
    EnumEntry::Of("warp", SceneEntryType::Warp),
}};

inline constexpr EnumSet kEntityTypeSet{"entity_type", kEntityTypeEntries};

enum class SceneOp : u32 {
  Label = 5000,
  ShowMessage = 5001,
  SetVariable = 5003,
  GiveItem = 5004,
  GiveGold = 5005,
  IfExtended = 5012,
  GotoLabel = 5013,
  ShopOpen = 5014,
  Battle = 5016,
  Wait = 5020,
  MapChange = 5021,
  EndScript = 5023,
  Choice = 5025,
  NPCAction = 5027,
  MoveCharacter = 5028,
  GiveMedal = 5034,
  IfOverflow = 5042,
  Gosub = 5044,
  CloseDialogue = 5045,
  MinigameStart = 5051,
  InitBegin = 5057,
  InitEnd = 5058,
  ShopInn = 5066,
  Transition2B = 5068,
  QuestPatch = 5084,
  GiveItemSpecial = 5086,
  DownloadMapChange = 5095,
  IfChest = 5096,
  SetVariableAlt = 5097,
  OpenBook = 5100,
};

struct ScriptOpRecord_t {
  static constexpr u32 kMaxBytes = 512;

  /* 0x00 */ be_u32 opcode;
  /* 0x04 */ be_u32 size;

  static constexpr u32 Bytes(size_t argCount) {
    return static_cast<u32>(sizeof(ScriptOpRecord_t) +
                            argCount * sizeof(be_u32));
  }
  static constexpr u32 ArgCount(u32 bytes) {
    return static_cast<u32>((bytes - sizeof(ScriptOpRecord_t)) /
                            sizeof(be_u32));
  }
  static constexpr u32 ArgOffset(size_t index) { return Bytes(index); }
};
static_assert(offsetof(ScriptOpRecord_t, opcode) == 0x0);
static_assert(offsetof(ScriptOpRecord_t, size) == 0x4);
REX_STATIC_ASSERT_SIZE(ScriptOpRecord_t, 0x8);

inline constexpr size_t kScriptOpHeaderWords =
    sizeof(ScriptOpRecord_t) / sizeof(u32);
inline constexpr size_t kScriptOpSizeWord =
    offsetof(ScriptOpRecord_t, size) / sizeof(u32);

// How the engine fires a block.
enum class SceneBlockType : u32 {
  WalkIn = 1,
  Confirm = 2,
  AutoRun = 3,
  // Fires when the entry named by the block's linkedEntryId is inside.
  LinkedEntry = 5,
};

// The search point CSV's ParamID, as bdScriptDataLoad stores it. HP and MP
// belong to HEAL and DAMG rows, the rest to PARA rows, and every ParamID it
// does not know reads as EXP.
enum class SearchPointParam : u32 {
  HP = 0,
  MP = 1,
  EXP = 2,
  SP = 3,
  Attack = 4,
  Defense = 5,
  MagicAttack = 6,
  MagicDefense = 7,
  Agility = 8,
  MaxHP = 9,
  MaxMP = 10,
};

// The search point CSV's ParamTGT. Anything but LEAD and ALL reads as One,
// which has the party member picked from a list.
enum class SearchPointTarget : u32 {
  Leader = 0,
  All = 1,
  One = 2,
};

inline constexpr u32 kSceneConditionCount = 8;
inline constexpr u32 kSceneConditionVariable = 2;
inline constexpr u32 kSceneGlobalBase = 256;

struct SceneCondition {
  u32 type = 0;
  u32 operand = 0;
  u32 op = 0;
  u32 value = 0;
};

struct SceneInstruction {
  u32 opcode = 0;
  std::span<const be_u32> params;
};

// What an NPC does while idle, which the engine copies from the NPC's block to
// its task at every refresh.
enum class SceneMoveMode : u32 { Stand = 0, Wander = 1, Patrol = 2 };

// Where a wander picks its targets. A circle is centered on the entry position.
enum class SceneMoveArea : u32 { None = 0, Circle = 1, Waypoints = 2, Box = 3 };

struct SceneMovement {
  static constexpr u32 kSpeedStepMax = 6;
  static constexpr u32 kPauseLevelMax = 15;
  static constexpr f32 kSpeedBase = 1.0f;
  static constexpr f32 kSpeedPerStep = 0.5f;

  SceneMoveMode mode = SceneMoveMode::Stand;
  SceneMoveArea area = SceneMoveArea::None;
  f32 radius = 0;     // circle only
  u32 speedStep = 0;  // the speed is kSpeedBase + kSpeedPerStep * speedStep
  u32 pauseLevel = 0; // 0 pauses longest, 4 and above never pause

  // The block's spawnMode word.
  u32 SpawnMode() const;

  // flags with the speed step and pause level in place of the ones it had.
  u32 RenderFlags(u32 flags) const;
};

// The +0x2AC and +0x2B4 words are offsets in the file image and pointers once
// the engine has loaded it.
struct SceneHeader_t {
  /* 0x000 */ u8 version[4];
  /* 0x004 */ u8 _pad004[0x170 - 0x004];
  /* 0x170 */ char messagePath[0x100];
  /* 0x270 */ u8 _pad270[0x27C - 0x270];
  /* 0x27C */ be_f32 areaOrigin[4];
  /* 0x28C */ be_i32 areaBGM;
  /* 0x290 */ u8 _pad290[0x2A4 - 0x290];
  /* 0x2A4 */ be_u32 entryPoolSize;
  /* 0x2A8 */ be_u32 scriptSize;
  /* 0x2AC */ be_u32 entryPool;
  /* 0x2B0 */ be_u32 waypointSize;
  /* 0x2B4 */ be_u32 waypoints;
};
static_assert(offsetof(SceneHeader_t, version) == 0x000);
static_assert(offsetof(SceneHeader_t, messagePath) == 0x170);
static_assert(offsetof(SceneHeader_t, areaOrigin) == 0x27C);
static_assert(offsetof(SceneHeader_t, areaBGM) == 0x28C);
static_assert(offsetof(SceneHeader_t, entryPoolSize) == 0x2A4);
static_assert(offsetof(SceneHeader_t, scriptSize) == 0x2A8);
static_assert(offsetof(SceneHeader_t, entryPool) == 0x2AC);
static_assert(offsetof(SceneHeader_t, waypointSize) == 0x2B0);
static_assert(offsetof(SceneHeader_t, waypoints) == 0x2B4);
REX_STATIC_ASSERT_SIZE(SceneHeader_t, 0x2B8);

struct SceneEntry_t {
  /* 0x00 */ be_u32 id;
  /* 0x04 */ char name[0x1C - 0x04];
  /* 0x1C */ be_u32 runtimeRef;
  /* 0x20 */ be_i32 refId;
  /* 0x24 */ be_u32 type;
  /* 0x28 */ be_f32 x;
  /* 0x2C */ be_f32 y;
  /* 0x30 */ be_f32 z;
  /* 0x34 */ be_f32 facing;
  /* 0x38 */ be_f32 extent[3];
  // A Box's yaw (bdFieldAreaLoadStep converts it to radians in place) or a
  // Zone's radius (left as stored).
  /* 0x44 */ be_f32 radius;
  /* 0x48 */ u8 _pad048[0x64 - 0x48];
  /* 0x64 */ be_i32 blockCount;
  /* 0x68 */ be_u32 blocks;
  /* 0x6C */ be_u32 next;
};
static_assert(offsetof(SceneEntry_t, id) == 0x00);
static_assert(offsetof(SceneEntry_t, name) == 0x04);
static_assert(offsetof(SceneEntry_t, runtimeRef) == 0x1C);
static_assert(offsetof(SceneEntry_t, refId) == 0x20);
static_assert(offsetof(SceneEntry_t, type) == 0x24);
static_assert(offsetof(SceneEntry_t, x) == 0x28);
static_assert(offsetof(SceneEntry_t, y) == 0x2C);
static_assert(offsetof(SceneEntry_t, z) == 0x30);
static_assert(offsetof(SceneEntry_t, facing) == 0x34);
static_assert(offsetof(SceneEntry_t, extent) == 0x38);
static_assert(offsetof(SceneEntry_t, radius) == 0x44);
static_assert(offsetof(SceneEntry_t, blockCount) == 0x64);
static_assert(offsetof(SceneEntry_t, blocks) == 0x68);
static_assert(offsetof(SceneEntry_t, next) == 0x6C);
REX_STATIC_ASSERT_SIZE(SceneEntry_t, 0x70);

struct SceneCondition_t {
  /* 0x00 */ be_u32 type;
  /* 0x04 */ be_u32 operand;
  /* 0x08 */ be_u32 op;
  /* 0x0C */ be_u32 value;
};
static_assert(offsetof(SceneCondition_t, type) == 0x00);
static_assert(offsetof(SceneCondition_t, operand) == 0x04);
static_assert(offsetof(SceneCondition_t, op) == 0x08);
static_assert(offsetof(SceneCondition_t, value) == 0x0C);
REX_STATIC_ASSERT_SIZE(SceneCondition_t, 0x10);

struct SceneBlock_t {
  /* 0x00 */ be_i32 chapterMin;
  /* 0x04 */ be_i32 chapterMax;
  /* 0x08 */ SceneCondition_t conditions[kSceneConditionCount];
  /* 0x88 */ u8 _pad088[0x90 - 0x88];
  /* 0x90 */ be_u32 autoRunFlags;
  /* 0x94 */ be_u32 encounterMode;
  /* 0x98 */ be_f32 encounterRange;
  /* 0x9C */ be_u32 autoSetVarFlag;
  /* 0xA0 */ be_i32 autoSetVarIndex;
  /* 0xA4 */ be_u32 unk_0xA4;
  /* 0xA8 */ u8 _padA8[0xC4 - 0xA8];
  /* 0xC4 */ be_u32 linkedEntryId;
  /* 0xC8 */ be_u32 spawnFlags;
  /* 0xCC */ be_f32 spawnAngle;
  /* 0xD0 */ be_f32 spawnScale;
  /* 0xD4 */ be_u32 renderFlags;
  /* 0xD8 */ be_i32 behaviorMode;
  /* 0xDC */ be_f32 interactionRadius;
  /* 0xE0 */ be_u32 blockType;
  /* 0xE4 */ be_u32 typeData;
  /* 0xE8 */ be_u32 spawnMode;
  /* 0xEC */ be_u32 bytecodeSize;
  /* 0xF0 */ be_u32 paramSize;
  /* 0xF4 */ be_u32 bytecode;
  /* 0xF8 */ be_u32 params;
  /* 0xFC */ be_u32 next;
};
static_assert(offsetof(SceneBlock_t, chapterMin) == 0x00);
static_assert(offsetof(SceneBlock_t, chapterMax) == 0x04);
static_assert(offsetof(SceneBlock_t, conditions) == 0x08);
static_assert(offsetof(SceneBlock_t, autoRunFlags) == 0x90);
static_assert(offsetof(SceneBlock_t, encounterMode) == 0x94);
static_assert(offsetof(SceneBlock_t, encounterRange) == 0x98);
static_assert(offsetof(SceneBlock_t, autoSetVarFlag) == 0x9C);
static_assert(offsetof(SceneBlock_t, autoSetVarIndex) == 0xA0);
static_assert(offsetof(SceneBlock_t, unk_0xA4) == 0xA4);
static_assert(offsetof(SceneBlock_t, linkedEntryId) == 0xC4);
static_assert(offsetof(SceneBlock_t, spawnFlags) == 0xC8);
static_assert(offsetof(SceneBlock_t, spawnAngle) == 0xCC);
static_assert(offsetof(SceneBlock_t, spawnScale) == 0xD0);
static_assert(offsetof(SceneBlock_t, renderFlags) == 0xD4);
static_assert(offsetof(SceneBlock_t, behaviorMode) == 0xD8);
static_assert(offsetof(SceneBlock_t, interactionRadius) == 0xDC);
static_assert(offsetof(SceneBlock_t, blockType) == 0xE0);
static_assert(offsetof(SceneBlock_t, typeData) == 0xE4);
static_assert(offsetof(SceneBlock_t, spawnMode) == 0xE8);
static_assert(offsetof(SceneBlock_t, bytecodeSize) == 0xEC);
static_assert(offsetof(SceneBlock_t, paramSize) == 0xF0);
static_assert(offsetof(SceneBlock_t, bytecode) == 0xF4);
static_assert(offsetof(SceneBlock_t, params) == 0xF8);
static_assert(offsetof(SceneBlock_t, next) == 0xFC);
REX_STATIC_ASSERT_SIZE(SceneBlock_t, 0x100);

inline constexpr size_t kSearchPointNameUnits = 0x40;

struct SearchPoint_t {
  /* 0x000 */ be_u32 index; // counts the rows bdScriptDataLoad keeps, from 0
  /* 0x004 */ u8 _pad004[0x04];
  /* 0x008 */ be_f32 x;
  /* 0x00C */ be_f32 y;
  /* 0x010 */ be_f32 z;
  /* 0x014 */ be_f32 yaw; // radians
  /* 0x018 */ be_f32 size[3];
  /* 0x024 */ be_i32 itemColumn;
  /* 0x028 */ be_u16 dispName[kSearchPointNameUnits];
  /* 0x0A8 */ be_i32 flag;
  /* 0x0AC */ be_u32 kind;
  /* 0x0B0 */ be_u32 param;
  /* 0x0B4 */ be_i32 paramNum;
  /* 0x0B8 */ be_u32 paramTarget;
  /* 0x0BC */ u8 _pad0BC[0x114 - 0xBC];
};
static_assert(offsetof(SearchPoint_t, index) == 0x000);
static_assert(offsetof(SearchPoint_t, x) == 0x008);
static_assert(offsetof(SearchPoint_t, y) == 0x00C);
static_assert(offsetof(SearchPoint_t, z) == 0x010);
static_assert(offsetof(SearchPoint_t, yaw) == 0x014);
static_assert(offsetof(SearchPoint_t, size) == 0x018);
static_assert(offsetof(SearchPoint_t, itemColumn) == 0x024);
static_assert(offsetof(SearchPoint_t, dispName) == 0x028);
static_assert(offsetof(SearchPoint_t, flag) == 0x0A8);
static_assert(offsetof(SearchPoint_t, kind) == 0x0AC);
static_assert(offsetof(SearchPoint_t, param) == 0x0B0);
static_assert(offsetof(SearchPoint_t, paramNum) == 0x0B4);
static_assert(offsetof(SearchPoint_t, paramTarget) == 0x0B8);
REX_STATIC_ASSERT_SIZE(SearchPoint_t, 0x114);

class SceneBlock : public Object {
public:
  SceneBlock() = default;
  explicit SceneBlock(u32 address) : Object(address) {}

  i32 ChapterMin() const;
  i32 ChapterMax() const;
  SceneCondition Condition(u32 index) const;
  SceneBlockType Type() const;
  u32 TypeData() const;
  SceneBlock Next() const;

  // The address and byte size of the block's script.
  u32 CodeStart() const;
  u32 CodeSize() const;

  // The idle movement fields of an NPC block. The setters are false when the
  // block is gone.
  u32 RenderFlags() const;
  bool SetRenderFlags(u32 flags);
  SceneMoveMode MoveMode() const;
  bool SetSpawnMode(u32 spawnMode);
  bool SetInteractionRadius(f32 radius);

  void ForEachInstruction(
      const std::function<void(const SceneInstruction &)> &fn) const;

  // As ForEachInstruction, with the address of each record counted from
  // CodeStart() by whole argument words.
  void ForEachRecord(
      const std::function<void(u32 at, const SceneInstruction &)> &fn) const;
};

class SceneEntry : public Object {
public:
  SceneEntry() = default;
  explicit SceneEntry(u32 address) : Object(address) {}

  u32 Id() const;
  SceneEntryType Type() const;
  Vec3 Position() const;
  bool SetPosition(const Vec3 &position);

  // Radians. The load pass turns the file's degrees into radians.
  f32 Facing() const;
  bool SetFacing(f32 radians);

  // Half sizes, y being the height.
  Vec3 Extent() const;
  // A Box's turn about the vertical axis, in radians once the stage is loaded.
  f32 Yaw() const;
  // A Zone's sphere radius.
  f32 Radius() const;

  // The runtime object the load pass built for the entry, zero while there is
  // none. Its class depends on Type().
  u32 Runtime() const;
  bool SetRuntime(u32 task);

  u32 BlockCount() const;
  SceneBlock FirstBlock() const;
  SceneEntry Next() const;
  bool SetNext(u32 entry);
};

class SceneFile : public Object {
public:
  SceneFile() = default;
  explicit SceneFile(u32 address) : Object(address) {}

  SceneEntry FirstEntry() const;
  bool SetFirstEntry(u32 entry);

  // The track number the header names as the area's own music, one based, or
  // zero for none.
  u32 AreaBGM() const;
};

class SearchPoint : public Object {
public:
  SearchPoint() = default;
  explicit SearchPoint(u32 address) : Object(address) {}

  u32 Index() const;
  std::string DisplayName() const;

  Vec3 Position() const;
  f32 Yaw() const;
  Vec3 Size() const;
  bool SetPosition(const Vec3 &position);
  bool SetYaw(f32 radians);
  bool SetSize(const Vec3 &size);

  i32 Flag() const;
  u32 Kind() const;
  // An Item row's item id, held in the word Param() reads for other kinds.
  u32 Item() const;
  SearchPointParam Param() const;
  i32 ParamNum() const;
  SearchPointTarget ParamTarget() const;
};

// A stage scene file as plain bytes: parsed by the rules the engine's link
// pass follows, grown by whole entries, and written back in the canonical
// layout.
inline constexpr u32 kSceneAllChapters = 0xFFFFFFFF;

// Stock blocks store 9998 or 9999 as a range with no upper end.
inline constexpr i32 kSceneOpenChapterMax = 9998;

// A block passes its chapter test while the chapter minus one is in from..to.
struct SceneChapters {
  i32 from = 0;
  i32 to = 0;
};

struct SceneImageBlock {
  u32 chapterMin = kSceneAllChapters;
  u32 chapterMax = 0;
  std::array<SceneCondition, kSceneConditionCount> conditions{};
  u32 encounterMode = 0; // enemy only
  u32 spawnFlags = 0;    // enemy only
  f32 spawnScale = 0;    // enemy only
  u32 renderFlags = 0;
  u32 behaviorMode = 0;
  f32 interactionRadius = 0;
  u32 blockType = 0;
  u32 typeData = 0;
  u32 spawnMode = 0;
  std::vector<u32> bytecode;

  // Each record of the bytecode with its byte offset, stopping at the first
  // record whose size is out of range.
  void ForEachRecord(
      const std::function<void(u32 at, const SceneInstruction &)> &fn) const;
};

struct SceneImageEntry {
  u32 id = 0;
  std::string name;
  SceneEntryType type = SceneEntryType::Spawn;
  f32 x = 0;
  f32 y = 0;
  f32 z = 0;
  f32 facing = 0; // degrees
  f32 radius = 0;
};

enum class EntryKind : u32 { Npc, Link, Zone, Enemy };

struct EntryDefinition {
  EntryKind kind = EntryKind::Npc;
  f32 x = 0;
  f32 y = 0;
  f32 z = 0;
  f32 facing = 0; // degrees
  f32 radius = 0; // zone only
  u32 team = 0;   // enemy only, the index of its team
  u32 model = 0;  // NPC only, NNN * 100 + MM for chNNN_MM
  std::string name; // NPC only, the speaker name on the message plate
  SceneMovement movement; // NPC only, what it does while idle
};

struct DefinedEntry {
  u32 id = 0;
  EntryDefinition definition;
  u32 local = 0; // the reserved local variable of a link or zone
  std::string owner; // folder of the mod that defined it
  bool removed = false; // stays listed so ids and locals are never reused
  bool stock = false;   // a stock entry whose script a mod replaced
  bool runtime = false; // added to the map after its load

  // The image entry of the definition, named "<label> <id>".
  SceneImageEntry ImageEntry(SceneEntryType type, const char *label) const;
  SceneImageEntry NPCEntry() const;
  SceneImageBlock NPCBlock() const;
  // A block of the type that runs while the reserved local is zero.
  SceneImageBlock SetVariableBlock(SceneBlockType type) const;
};

class SceneImage {
public:
  static constexpr u32 kNoOperand = 0;

  static void AppendRecord(std::vector<u32> &code, SceneOp opcode,
                           std::initializer_list<u32> args);

  // Whether the engine's version check lets the image load at all.
  static bool SupportedVersion(std::span<const u8> image);

  // Empty for a version the engine refuses and for any offset or count that
  // falls outside the image.
  static std::optional<SceneImage> Parse(std::span<const u8> image);

  SceneImage(SceneImage &&) noexcept;
  SceneImage &operator=(SceneImage &&) noexcept;
  ~SceneImage();

  // Whether writing the parsed image back reproduces image byte for byte.
  bool RoundTrips(std::span<const u8> image) const;

  // Appends an entry and its blocks. Returns the entry id, or zero when the
  // id is zero or already present or a count is out of range.
  u32 AddEntry(const SceneImageEntry &entry,
               std::span<const SceneImageBlock> blocks);

  size_t EntryCount() const;

  // Every entry in file order. The name is the stored bytes up to the first
  // zero.
  std::vector<SceneImageEntry> Entries() const;
  std::optional<SceneImageEntry> Entry(u32 id) const;

  std::vector<SceneImageBlock> Blocks(u32 id) const;

  // Drops the entry and its blocks. Nothing else is renumbered, so a waypoint
  // or another entry that names the id keeps naming it. False when no entry
  // has the id.
  bool RemoveEntry(u32 id);
  bool SetPosition(u32 id, f32 x, f32 y, f32 z);
  bool SetFacing(u32 id, f32 degrees);

  // The model of an NPC entry, which the engine takes from the first of its
  // blocks that has one. Empty when the entry is gone or no block has one.
  std::optional<u32> Model(u32 id) const;

  // Gives every block of the entry that has a model the new one. False when
  // the entry is gone or no block has a model.
  bool SetModel(u32 id, u32 model);
  bool SetRadius(u32 id, f32 radius);

  // The range of the first block of the entry that has a chapter test.
  std::optional<SceneChapters> Chapters(u32 id) const;

  // Sets every block with a chapter test, keeping its 9998 or 9999 open end.
  bool SetChapters(u32 id, SceneChapters chapters);

  // Replaces the bytecode of every block of the entry that has any, leaving
  // the conditions, the render data and the stage auto run blocks as they
  // are. Returns how many blocks it replaced.
  size_t ReplaceScripts(u32 id, std::span<const u32> code);

  // Appends the entry a mod defined with its blocks. False when AddEntry
  // refuses it.
  bool AddNPC(const DefinedEntry &e);
  bool AddLink(const DefinedEntry &e);
  bool AddZone(const DefinedEntry &e);
  bool AddEnemy(const DefinedEntry &e);

  std::vector<u8> Write() const;

  // One NPC entry as the load step leaves an entry once it has linked it:
  // the entry, its block and the block's bytecode, laid out from base with
  // absolute addresses and the facing in radians. No next entry and no
  // runtime object.
  static constexpr u32 kLinkedNPCCodeBytes = 0x10;
  static constexpr u32 kLinkedNPCBytes =
      static_cast<u32>(sizeof(SceneEntry_t) + sizeof(SceneBlock_t)) +
      kLinkedNPCCodeBytes;
  static std::vector<u8> WriteLinkedNPC(const DefinedEntry &e, u32 base);

private:
  struct Layout;
  explicit SceneImage(std::unique_ptr<Layout> layout);

  std::unique_ptr<Layout> layout_;
};

// The etl file beside a scene: a header, one record per team, then the
// members. Every offset counts from the start of the file, except
// nextMember, which counts from the first member record. The engine turns
// all of them into addresses once it has loaded the file.
struct TeamFileHeader_t {
  /* 0x00 */ be_u32 teamCount;
  /* 0x04 */ be_u32 firstTeam;
  /* 0x08 */ be_u32 _pad08[2];
};
static_assert(offsetof(TeamFileHeader_t, firstTeam) == 0x04);
REX_STATIC_ASSERT_SIZE(TeamFileHeader_t, 0x10);

struct TeamRecord_t {
  /* 0x00 */ be_u32 firstMember;
  /* 0x04 */ be_u32 nextTeam;
  /* 0x08 */ be_u32 weight;
  /* 0x0C */ be_u32 _pad0C;
};
static_assert(offsetof(TeamRecord_t, nextTeam) == 0x04);
static_assert(offsetof(TeamRecord_t, weight) == 0x08);
REX_STATIC_ASSERT_SIZE(TeamRecord_t, 0x10);

struct TeamMemberRecord_t {
  /* 0x00 */ be_u32 enemy;
  /* 0x04 */ be_u32 unknown04;
  /* 0x08 */ be_u32 _pad08;
  /* 0x0C */ be_u32 slot;
  /* 0x10 */ be_u32 nextMember;
  /* 0x14 */ be_u32 _pad14[3];
};
static_assert(offsetof(TeamMemberRecord_t, unknown04) == 0x04);
static_assert(offsetof(TeamMemberRecord_t, slot) == 0x0C);
static_assert(offsetof(TeamMemberRecord_t, nextMember) == 0x10);
REX_STATIC_ASSERT_SIZE(TeamMemberRecord_t, 0x20);

// enemy is the id db gives the row, so a boss is its number plus
// kEnemyBossIdBase. slot is the place in the battle formation.
struct SceneTeamEnemy {
  u32 enemy = 0;
  u32 slot = 0;
  u32 unknown04 = 1;
};

struct SceneTeam {
  u32 weight = 0;
  std::vector<SceneTeamEnemy> enemies;
};

// A stage's enemy teams. An enemy entry names its team by index, counted
// from zero, so teams are added only at the end.
class TeamImage {
public:
  // The most enemies a stock team holds, one per formation slot.
  static constexpr size_t kMaxEnemies = 8;

  TeamImage() = default;
  explicit TeamImage(std::vector<SceneTeam> teams);

  // Adds a team of these enemies in formation slots 0 upward, with the
  // weight of a stock team. Returns its index.
  u32 AddTeam(std::span<const u32> enemies);

  size_t TeamCount() const { return teams_.size(); }

  // The file form, as the engine reads it before it links the offsets.
  std::vector<u8> Write() const;

private:
  std::vector<SceneTeam> teams_;
};

} // namespace bd::engine
