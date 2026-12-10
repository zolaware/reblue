/**
 * @file    engine/chara.h
 * @brief   The character handles: the Chara base every combatant shares, and
 *          the Player and Enemy bodies over it.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#pragma once

#include <array>
#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <rex/bit.h>
#include <rex/types.h>

#include "engine/game_tables.h"
#include "engine/mirror.h"
#include "engine/object.h"
#include "engine/task.h"

namespace bd::engine {

// World units for a position, radians for a YXZ euler rotation with yaw in the
// middle slot.
using Vec3 = std::array<f32, 3>;

enum class SceneMoveMode : u32;
enum class SceneMoveArea : u32;

// Bits of the status word. Player__RecalcParams clears kKelolon once the
// matching resist reaches kResistImmune, and the field party walk clears
// kKnockedOut as it restores a downed member to 1 HP.
enum class CharaStatus : u32 {
  kSleep = 0x001,
  kDizzy = 0x002,
  kPanic = 0x004,
  kParalyze = 0x008,
  kStun = 0x010,
  kUnknown20 = 0x020,
  kPoison = 0x040,
  kKelolon = 0x080,
  kStink = 0x100,
  kPetrify = 0x200,
  kKnockedOut = 0x400,
};

} // namespace bd::engine

template <>
inline constexpr bool rex::is_flags_enum<bd::engine::CharaStatus> = true;

namespace bd::engine {

// A resistance at or above this value makes the matching status unappliable.
inline constexpr u32 kResistImmune = 100;

inline const char *ToString(CharaStatus bit) {
  switch (bit) {
  case CharaStatus::kSleep:
    return "sleep";
  case CharaStatus::kDizzy:
    return "dizzy";
  case CharaStatus::kPanic:
    return "panic";
  case CharaStatus::kParalyze:
    return "paralyze";
  case CharaStatus::kStun:
    return "stun";
  case CharaStatus::kUnknown20:
    return "unknown20";
  case CharaStatus::kPoison:
    return "poison";
  case CharaStatus::kKelolon:
    return "kelolon";
  case CharaStatus::kStink:
    return "stink";
  case CharaStatus::kPetrify:
    return "petrify";
  case CharaStatus::kKnockedOut:
    return "ko";
  }
  return "?";
}

// Every CharaStatus, in bit order, so a reader can name a whole flag word.
inline constexpr CharaStatus kCharaStatusBits[] = {
    CharaStatus::kSleep,    CharaStatus::kDizzy,      CharaStatus::kPanic,
    CharaStatus::kParalyze, CharaStatus::kStun,       CharaStatus::kUnknown20,
    CharaStatus::kPoison,   CharaStatus::kKelolon,    CharaStatus::kStink,
    CharaStatus::kPetrify,  CharaStatus::kKnockedOut,
};

// Index into the player's class records and bit index in its unlocked-class
// word. Player__RecalcParams walks 0..8 in this order.
enum class CharaClass : u32 {
  kWhiteMagic = 0,
  kBlackMagic = 1,
  kSupportMagic = 2,
  kBarrierMagic = 3,
  kSwordMaster = 4,
  kMonk = 5,
  kGuardian = 6,
  kAssassin = 7,
  kGeneralist = 8,
};

inline constexpr u32 kCharaClassCount = 9;

inline constexpr u32 kClassRankMax = 99;

enum class Side : u32 { kAlly = 0, kEnemy = 1 };

// The params of the abilities whose class table rows write the param as a
// keyword.
enum class Trance : u32 { kOne = 0, kAll = 1 };
enum class Dowble : u32 { kAttack = 0, kMagic = 1, kItem = 2 };
enum class Protection : u32 { kGuard = 0, kTotalGuard = 1 };
enum class Caution : u32 { kInitiative = 1, kSurprise = 2, kBack = 3 };
enum class Invalid : u32 {
  kRange = 0,
  kErase = 1,
  kCounter = 2,
  kReflect = 3,
  kElement = 4,
  kDanger = 5,
  kAvoid = 6,
  kAbsorb = 7,
};

inline constexpr std::array<EnumEntry, 2> kSideEntries{{
    EnumEntry::Of("ally", Side::kAlly),
    EnumEntry::Of("enemy", Side::kEnemy),
}};

inline constexpr std::array<EnumEntry, 9> kClassEntries{{
    EnumEntry::Of("white_magic", CharaClass::kWhiteMagic),
    EnumEntry::Of("black_magic", CharaClass::kBlackMagic),
    EnumEntry::Of("support_magic", CharaClass::kSupportMagic),
    EnumEntry::Of("barrier_magic", CharaClass::kBarrierMagic),
    EnumEntry::Of("sword_master", CharaClass::kSwordMaster),
    EnumEntry::Of("monk", CharaClass::kMonk),
    EnumEntry::Of("guardian", CharaClass::kGuardian),
    EnumEntry::Of("assassin", CharaClass::kAssassin),
    EnumEntry::Of("generalist", CharaClass::kGeneralist),
}};

inline constexpr std::array<EnumEntry, 2> kTranceEntries{{
    EnumEntry::Of("TRANCE_ONE", Trance::kOne),
    EnumEntry::Of("TRANCE_ALL", Trance::kAll),
}};

inline constexpr std::array<EnumEntry, 3> kDowbleEntries{{
    EnumEntry::Of("DOWBLE_ATTACK", Dowble::kAttack),
    EnumEntry::Of("DOWBLE_MAGIC", Dowble::kMagic),
    EnumEntry::Of("DOWBLE_ITEM", Dowble::kItem),
}};

inline constexpr std::array<EnumEntry, 2> kProtectionEntries{{
    EnumEntry::Of("guard", Protection::kGuard),
    EnumEntry::Of("total_guard", Protection::kTotalGuard),
}};

inline constexpr std::array<EnumEntry, 3> kCautionEntries{{
    EnumEntry::Of("INITIATIVE", Caution::kInitiative),
    EnumEntry::Of("SURPRISE", Caution::kSurprise),
    EnumEntry::Of("BACK", Caution::kBack),
}};

inline constexpr std::array<EnumEntry, 8> kInvalidEntries{{
    EnumEntry::Of("INVALID_RANGE", Invalid::kRange),
    EnumEntry::Of("INVALID_ERASE", Invalid::kErase),
    EnumEntry::Of("INVALID_COUNTER", Invalid::kCounter),
    EnumEntry::Of("INVALID_REFLECT", Invalid::kReflect),
    EnumEntry::Of("INVALID_ELEMENT", Invalid::kElement),
    EnumEntry::Of("INVALID_DANGER", Invalid::kDanger),
    EnumEntry::Of("INVALID_AVOID", Invalid::kAvoid),
    EnumEntry::Of("INVALID_ABSORB", Invalid::kAbsorb),
}};

// The keywords of the ability table the class loader reads, by code.
inline constexpr std::array<EnumEntry, 74> kAbilityEntries{{
    {"ADD_SKILL", 1},
    {"WHITE_MAGIC", 2},
    {"BLACK_MAGIC", 3},
    {"POWER_MAGIC", 4},
    {"BARRIER_MAGIC", 5},
    {"MAGIC_SWORD", 6},
    {"SWORD_SKILL", 7},
    {"MONK_SKILL", 8},
    {"ARMOR_SKILL", 9},
    {"ASSASSIN_SKILL", 10},
    {"ADD_ABILITY", 11},
    {"ADD_ACCESSORY", 12},
    {"LIGHTLY", 13},
    {"INTENCE_HP", 14},
    {"INTENCE_MP", 15},
    {"TRANCE", 16},
    {"AWAKE", 17},
    {"EXIST", 18},
    {"STATUS_REVISE", 19},
    {"ATTACK_OPTION", 20},
    {"ATTACK_ELEMENT", 21},
    {"DEFENCE_OPTION", 22},
    {"REDUCE_MP", 23},
    {"REDUCE_ENCHANT", 24},
    {"REDUCE_WAIT", 25},
    {"INTENCE_CHARGE", 26},
    {"INTENCE_ITEM", 27},
    {"CHARGE_ATTACK", 28},
    {"CHARGE_DEFENSE", 29},
    {"CHARGE_WIDE", 30},
    {"CHARGE_RAPID", 31},
    {"SNIPE_CRITICAL", 33},
    {"SUPER_CRITICAL", 34},
    {"CRITICAL", 35},
    {"REVENGE", 36},
    {"HP_ABSORB", 37},
    {"MP_ABSORB", 38},
    {"BOOSTER", 39},
    {"DOWBLE", 40},
    {"STEAL", 41},
    {"STEAL_GOOD", 42},
    {"INTENCE_SNIPE", 43},
    {"PROTECTION", 44},
    {"MP_GUARD", 45},
    {"MAGIC_ABSORB", 46},
    {"COUNTER", 47},
    {"COUNTER_MAGIC", 48},
    {"COUNTER_ABSORB", 49},
    {"PINCH_INVOKE", 50},
    {"FINAL_INVOKE", 51},
    {"CAPSIZE", 52},
    {"MUCH_EXPERIENCE", 53},
    {"MUCH_SHADOW_POINT", 54},
    {"MUCH_GOLD", 55},
    {"WHITE_GENERATE", 56},
    {"BLACK_GENERATE", 57},
    {"NEGOTIATE", 58},
    {"GOLD_GATHER", 59},
    {"TIME_STOP", 60},
    {"THROW_MINE", 61},
    {"FIELD_BARRIER", 62},
    {"SMASH_BARRIER", 63},
    {"CHO_HATU", 64},
    {"IKAKU", 65},
    {"FIELD_DEFENCE", 66},
    {"INVISIBLE", 67},
    {"SURPRISE", 68},
    {"CAUTION", 69},
    {"SECURITY", 70},
    {"AUTO_INVOKE", 72},
    {"MAGIC_EXTENSION", 74},
    {"BARRIER_ELEMENT", 75},
    {"BARRIER_KEEP", 76},
    {"INVALID", 77},
}};

inline constexpr EnumSet kSideSet{"side", kSideEntries};
inline constexpr EnumSet kClassSet{"class", kClassEntries};
inline constexpr EnumSet kTranceSet{
    "trance", kTranceEntries, false,
    "Keywords the class table writes as ability params"};
inline constexpr EnumSet kDowbleSet{
    "dowble", kDowbleEntries, false,
    "Keywords the class table writes as ability params"};
inline constexpr EnumSet kProtectionSet{
    "protection", kProtectionEntries, false,
    "Keywords the class table writes as ability params"};
inline constexpr EnumSet kCautionSet{
    "caution", kCautionEntries, false,
    "Keywords the class table writes as ability params"};
inline constexpr EnumSet kInvalidSet{
    "invalid", kInvalidEntries, false,
    "Keywords the class table writes as ability params"};

// An ability a mod adds to a class. code is the number the ability keyword
// table gives a keyword.
struct AbilityDefinition {
  ModRowKey row;
  std::optional<size_t> order;
  u32 classId = 0;
  u32 rank = 0;
  std::string name;
  std::string desc;
  u32 code = 0;
  u32 param = 0;
};

struct AbilityRefusal {
  std::string message;
  bool rankHeld = false;
};

inline constexpr u32 ClassBit(CharaClass c) {
  return 1u << static_cast<u32>(c);
}

inline const char *ToString(CharaClass c) {
  switch (c) {
  case CharaClass::kWhiteMagic:
    return "white-magic";
  case CharaClass::kBlackMagic:
    return "black-magic";
  case CharaClass::kSupportMagic:
    return "support-magic";
  case CharaClass::kBarrierMagic:
    return "barrier-magic";
  case CharaClass::kSwordMaster:
    return "sword-master";
  case CharaClass::kMonk:
    return "monk";
  case CharaClass::kGuardian:
    return "guardian";
  case CharaClass::kAssassin:
    return "assassin";
  case CharaClass::kGeneralist:
    return "generalist";
  }
  return "?";
}

// Index into the status resist array. The engine orders these by itself, and
// it is not the CharaStatus bit order.
enum class CharaResist : u32 {
  kSleep = 0,
  kKelolon = 1,
  kDizzy = 2,
  kPoison = 3,
  kParalyze = 4,
  kPanic = 5,
  kStink = 6,
  kPetrify = 7,
  kStun = 8,
  kInstantDeath = 9,
  kWeaken = 10,
};

inline constexpr u32 kCharaResistCount = 11;

// Index into the element defense array. Light and dark sit apart from this
// run, in their own fields.
enum class CharaElement : u32 {
  kGeneral = 0,
  kFire = 1,
  kWater = 2,
  kEarth = 3,
  kWind = 4,
};

inline constexpr u32 kCharaElementCount = 5;

inline constexpr u32 kCharaKindPlayer = 0;
inline constexpr u32 kCharaKindEnemy = 2;

// Slot ids run in steps of ten, so the engine's own pc number is slotId/10 and
// its zero-based table index (slotId/10)-1.
inline constexpr u32 kSlotIdStep = 10;

inline constexpr std::array<EnumEntry, 5> kCharaEntries{{
    EnumEntry::Of("shu", 1 * kSlotIdStep),
    EnumEntry::Of("jiro", 2 * kSlotIdStep),
    EnumEntry::Of("kluke", 3 * kSlotIdStep),
    EnumEntry::Of("marumaro", 4 * kSlotIdStep),
    EnumEntry::Of("zola", 5 * kSlotIdStep),
}};

inline constexpr EnumSet kCharaSet{"chara", kCharaEntries};

// Player__CalcBattleParams adds one of these to each derived stat, in this
// fixed order.
enum class PermanentBonus : u32 {
  kMaxHP = 0,
  kMaxMP = 1,
  kAttack = 2,
  kMagicAttack = 3,
  kDefense = 4,
  kMagicDefense = 5,
  kAgility = 6,
};

inline constexpr u32 kPermanentBonusCount = 7;

inline constexpr u32 kCharaSkillSlotCount = 30;

struct CharaSkillSlot_t {
  /* 0x00 */ be_u32 classIndex;
  /* 0x04 */ be_u32 rank;
};
static_assert(offsetof(CharaSkillSlot_t, rank) == 0x04);
static_assert(sizeof(CharaSkillSlot_t) == 0x08);

// Player__RecalcParams stores 9 into a pair it clears (0x823B2670).
inline constexpr u32 kSkillSlotEmptyClass = 9;

// Accessory slots. Player__RecalcParams makes four or five live, and a load
// clamps to the full seven.
inline constexpr u32 kCharaEquipCount = 7;

// The five u16 slots a stat block carries, in the order the final assignments
// at the tail of Player__CalcBattleParams read them.
inline constexpr u32 kCharaBlockStatCount = 5;

// The six derived stats Player__RecalcParams computes.
struct CharaStats {
  u32 attack;
  u32 defense;
  u32 hitRate;
  u32 magicAttack;
  u32 magicDefense;
  u32 agility;
};

// Reads only the Chara base, leaving an enemy and a party member
// interchangeable here.
class Chara : public Object {
public:
  // Both effect containers key on type, and extra is always zero for a passive
  // entry, which has no third word.
  struct EffectEntry {
    u32 type;
    u32 value;
    u32 extra;
  };

  // One skill a class grants, as the shipped class table records it. namePtr
  // is a wide string the engine hands straight to d2anime.
  struct ClassSkill {
    u32 rank;
    u32 effectType;
    u32 value;
    u32 namePtr;
  };

  Chara() = default;
  explicit Chara(u32 address) : Object(address) {}

  // The Chara whose CharaBattleParams sits at paramsAddress.
  static Chara FromParams(u32 paramsAddress);
  u32 ParamsAddress() const;

  // The live Chara whose model sits at visualObject. Empty for a model no
  // Chara holds.
  static Chara FromVisualObject(u32 visualObject);

  // Mirrors Chara_FindClassSkill: the class entry with this id, then the skill
  // at this rank inside it. Empty when either misses.
  static std::optional<ClassSkill> FindClassSkill(CharaClass c, u32 rank);

  // The nine rows of the class table, keyed by class id, and the eighteen
  // abilities of each in table order: fifteen learned by rank, then three
  // every member of the class has. Both are empty until the engine has built
  // the table.
  static const MirrorCollection &ClassTable();
  static const MirrorCollection &AbilityTable();

  // The number the engine's keyword table gives an ability code, zero for a
  // keyword it does not list, and the keyword of a number, empty for none.
  static u32 AbilityCode(std::string_view keyword);
  static std::string AbilityKeyword(u32 code);

  // The fields db.ability:Add takes.
  static std::span<const LuaField> AbilityFields();
  static std::span<const LuaStruct> Structs();

  // Engine thread. Fills an unused rank row of the class with the ability and
  // returns nothing, or the reason it refused. The row is written at once
  // when the class table is built and at the next Player__RecalcParams
  // otherwise. A member already at the rank has the ability from that
  // recompute on. The pair a member equips it in is saved with the game by
  // its key.
  static std::optional<AbilityRefusal>
  AddAbility(std::string_view owner, const AbilityDefinition &definition);

  // Subscribes to PreModUnloaded, once.
  static void Init();

  // After the title unloaded. Clears the added abilities, the skill grants
  // and the tracked Charas without touching game memory.
  static void ResetHostState();

  // Puts back every row an owner filled.
  static void RemoveAbilitiesOf(std::string_view owner);
  // Removes the ADD_SKILL abilities of the mod that grant a technique that
  // no longer exists, logging each.
  static void RemoveAbilitiesGranting(std::string_view owner, u32 skill);

  // The row of the ability a class has at a rank, empty for none.
  static MirrorRecord Ability(u32 classId, u32 rank);
  static MirrorRecord Ability(const ModRowKey &row);

  static const ModRowKey *AddedAbilityAt(u32 classId, u32 rank);
  static std::optional<std::pair<u32, u32>>
  AddedAbilityPlace(const ModRowKey &row);
  static const ModRowKey *AbilityRow(const MirrorRecord &record);
  static std::optional<u32> AbilityClass(const MirrorRecord &record);

  // The lowest param above zero that no ability of the class holds with the
  // code, in the class table and among the rows mods added. The row the
  // owner already added at the rank does not count.
  static u32 FreeParam(std::string_view owner, u32 classId, u32 rank,
                       u32 code);

  u32 Kind() const;
  bool IsEnemy() const;
  u32 SlotId() const;    // 10/20/30/40/50, and 110 upward for added slots
  u32 SlotIndex() const; // (SlotId/kSlotIdStep)-1, or 0 below one full step
  u32 PartyOrder() const;

  u32 HP() const;
  u32 MaxHP() const;
  u32 MP() const;
  u32 MaxMP() const;
  bool IsAlive() const;

  // Mirror the in-engine writes with their clamps. False when the object does
  // not resolve or the store fails.
  bool SetHP(u32 v);
  bool SetMP(u32 v);

  CharaStats Stats() const;
  u32 StatusFlags() const;
  bool HasStatus(CharaStatus bit) const;

  // Signed. At kResistImmune and above the matching status cannot be applied,
  // and below zero it is more likely. The second is zero for a status with no
  // resist.
  i32 StatusResist(CharaResist which) const;
  i32 StatusResist(CharaStatus status) const;
  u32 ElementDefense(CharaElement which) const;

  // The signed resist the damage formula reads for one bit of an effect's
  // element mask: 0 none, 1 fire, 2 water, 3 wind, 4 earth, 5 Light, 6 Dark.
  // Zero for a bit past those.
  i32 ElementResist(u32 elementBit) const;

  // Derived from the equipped skills, cleared and rebuilt by every
  // Player__RecalcParams.
  std::vector<EffectEntry> PassiveEffects() const;

  // The state list, mutated during play: type is the state code and extra
  // the time left. Chara_SetTimedEffect replaces any entry of the same
  // type.
  std::vector<EffectEntry> TimedEffects() const;

  // Counted down by PlyTask__TickStatusEffects while the matching status bit is
  // set.
  u32 ParalyzeTurns() const;
  u32 StunTurns() const;

  Vec3 Position() const;
  Vec3 Rotation() const;

  // Channel 0..2.
  f32 Ambient(u32 channel) const;
  bool SetAmbient(u32 channel, f32 v);
  f32 Alpha() const;
  bool SetAlpha(f32 v);
  u32 AlphaDirty() const;
  bool SetAlphaDirty(u32 v);
};

inline constexpr EnumSet kAbilityCodeSet{
    "ability", kAbilityEntries, false,
    "Keywords the class table writes as ability kinds"};

enum class SkillGrantResult : u8 { kGranted, kNoMember, kUndefined, kNotInTable };

class Player : public Chara {
public:
  // One entry of a class record's equipped skill list: which class supplied
  // the skill, and its rank within that class.
  struct SkillSlot {
    u32 classIndex;
    u32 rank;
  };

  Player() = default;
  explicit Player(u32 address) : Chara(address) {}

  // The name the game tables list for the slot's character, the "pcNN" row.
  std::optional<std::string> DisplayName() const;

  // The level and the class rank at which the status screen shows "-" in place
  // of the next figure.
  static u32 MaxLevel();
  static u32 MaxClassRank();

  u32 Level() const;
  u32 Exp() const;
  u32 EquipCount() const;
  u32 Equipment(u32 slot) const;
  u32 UnlockedClasses() const; // ClassBit(CharaClass) per unlocked job
  bool IsClassUnlocked(CharaClass c) const;
  u32 ClassRank(CharaClass c) const;
  u32 ClassSP(CharaClass c) const;

  // The EXP total the next level needs and the SP total the class's next rank
  // needs. Empty at the cap.
  std::optional<u32> NextLevelExp() const;
  std::optional<u32> NextRankSP(CharaClass c) const;

  // The stat block every class record is raised against, index below
  // kCharaBlockStatCount.
  u32 BaseStat(u32 i) const;
  u32 ClassStat(CharaClass c, u32 i) const;

  // Equipped skills. ClassSlotCount is the stored count, which passive effects
  // can raise past kCharaSkillSlotCount, so clamp before indexing.
  u32 ClassSlotCount(CharaClass c) const;
  SkillSlot ClassSlot(CharaClass c, u32 i) const;
  bool SetClassSlot(CharaClass list, u32 index, SkillSlot slot);

  // Clear, and the engine clamps or drops the class contribution entirely.
  u32 ClassGate() const;

  // Empty when the stored word does not name one of the nine jobs.
  std::optional<CharaClass> ActiveClass() const;

  u32 PermanentBonus(engine::PermanentBonus which) const;

  // Petrified members are skipped by the camp leader cycle and by the field
  // party walk when it picks a replacement leader.
  bool CanLead() const;

  // Engine thread. Grants a technique the way an ADD_SKILL ability does: the
  // id goes on the usable list and its pair among the passive effects, which
  // is where the battle command list reads it. The grant is kept by slot id
  // and applied again after every Player__RecalcParams. The grant is saved
  // with the game under the owner's mod id.
  SkillGrantResult AddSkill(u32 skill, std::string_view owner);

  struct SkillGrant {
    u32 skill = 0;
    std::string owner;
  };
  static std::map<u32, std::vector<SkillGrant>> SkillGrants();
  static void SetSkillGrants(std::map<u32, std::vector<SkillGrant>> grants);
  bool RemoveSkill(u32 skill);

  // Subscribes to PreModUnloaded, once.
  static void Init();

  // Forgets every grant an owner made. The lists drop them at each member's
  // next Player__RecalcParams.
  static void RemoveSkillsOf(std::string_view owner);

  // Engine thread. Player__RecalcParams the way the engine's own callers reach
  // it: the added abilities are written first and the granted techniques
  // applied after.
  void Recalc();
};

class Enemy : public Chara {
public:
  Enemy() = default;
  explicit Enemy(u32 address) : Chara(address) {}
};

// A field NPC, built from a scene entry of type Spawn. Its Chara sits at +0x70.
// Every method refuses and reads a fallback once the task is gone.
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
};

} // namespace bd::engine
