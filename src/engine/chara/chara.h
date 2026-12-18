/**
 * @file    engine/chara/chara.h
 * @brief   The character base every combatant shares, its model and battle
 *          params, and the Enemy body over it.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#pragma once

#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <vector>

#include <rex/bit.h>
#include <rex/kernel/types/memory.h>
#include <rex/types.h>

#include "engine/db/game_tables.h"
#include "engine/graphics/visual_object.h"
#include "engine/mirror.h"
#include "engine/object.h"

namespace bd::engine {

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
REX_STATIC_ASSERT_SIZE(CharaSkillSlot_t, 0x08);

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

  Chara() = default;
  explicit Chara(u32 address) : Object(address) {}

  // The Chara whose CharaBattleParams sits at paramsAddress.
  static Chara FromParams(u32 paramsAddress);
  u32 ParamsAddress() const;

  // The live Chara whose model sits at visualObject. Empty for a model no
  // Chara holds.
  static Chara FromVisualObject(u32 visualObject);

  // Before the title launches.
  static void AttachTitle();

  // After the title unloaded. Clears the tracked Charas without touching game
  // memory.
  static void DetachTitle();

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
  bool SetStatusFlags(u32 v);

  // Signed. At kResistImmune and above the matching status cannot be applied,
  // and below zero it is more likely. The second is zero for a status with no
  // resist.
  i32 StatusResist(CharaResist which) const;
  i32 StatusResist(CharaStatus status) const;
  bool SetStatusResist(CharaResist which, u32 v);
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
  bool SetParalyzeTurns(u32 v);
  bool SetStunTurns(u32 v);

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

class Enemy : public Chara {
public:
  Enemy() = default;
  explicit Enemy(u32 address) : Chara(address) {}
};

// Effect types are raw numbers, not an enum. The set comes from dev comments in
// the shipped data tables, so it is advisory and open-ended.
// engine/graphics/effect_names.h labels them. Type 11 is the one known
// contradiction. It is structural in Player__ApplyPassiveEffect,
// Player__RecalcParams adds its value to a non-active class's skill slot
// count, and the SkEf comment names a paralysis barrier. A barrier that widens
// the slot count fits all three, unconfirmed in-engine.

// An element of CharaBattleParams_t::passiveEffects, rebuilt from the equipped
// skills on every Player__RecalcParams.
struct CharaPassiveEffect_t {
  /* 0x00 */ be_u32 type;
  /* 0x04 */ be_u32 value;
};
REX_STATIC_ASSERT_SIZE(CharaPassiveEffect_t, 0x08);

// An element of CharaBattleParams_t::timedEffects. Chara_SetTimedEffect erases
// any entry of the same type before pushing a replacement, so type is a key.
// The third word is written from that function's third argument and its
// meaning is not yet confirmed, so it is not named a turn count.
struct CharaTimedEffect_t {
  /* 0x00 */ be_u32 type;
  /* 0x04 */ be_u32 value;
  /* 0x08 */ be_u32 extra;
};
REX_STATIC_ASSERT_SIZE(CharaTimedEffect_t, 0x0C);

// What battle math reads and equipment feeds: the resistances,
// the derived stats, live HP/MP and the status word. Player__RecalcParams
// takes its address as its second argument, and bdEventFindEntry searches
// the effect vector at its tail.
struct CharaBattleParams_t {
  /* 0x00 */ u8 _pad00[0x20];
  /* 0x20 */ i8 statusResist[kCharaResistCount]; // by CharaResist
  /* 0x2B */ u8 _pad2B[0x01];
  /* 0x2C */ be_u16 elementDefense[kCharaElementCount]; // by CharaElement
  /* 0x36 */ u8 _pad36[0x02];
  /* 0x38 */ be_u32 attack;
  /* 0x3C */ be_u32 defense;
  /* 0x40 */ be_u32 hitRate;
  /* 0x44 */ u8 _pad44[0x04];
  /* 0x48 */ be_u32 magicAttack;
  /* 0x4C */ be_u32 magicDefense;
  /* 0x50 */ u8 _pad50[0x04];
  /* 0x54 */ be_u32 agility;
  /* 0x58 */ u8 _pad58[0x07];
  /* 0x5F */ u8 slowResist;
  /* 0x60 */ u8 stopResist;
  /* 0x61 */ u8 _pad61[0x01];
  /* 0x62 */ be_u16 lightDefense;
  /* 0x64 */ be_u16 darkDefense;
  /* 0x66 */ u8 _pad66[0x06];
  /* 0x6C */ be_u32 curHP;
  /* 0x70 */ be_u32 curMP;
  /* 0x74 */ u8 _pad74[0x10];
  /* 0x84 */ be_u32 paralyzeTurns;
  /* 0x88 */ be_u32 stunTurns;
  /* 0x8C */ u8 _pad8C[0x0C];
  /* 0x98 */ be_u32 statusFlags; // CharaStatus bits
  /* 0x9C */ u8 _pad9C[0x14];
  /* 0xB0 */ be_u32 maxHP;
  /* 0xB4 */ be_u32 maxMP;
  /* 0xB8 */ u8 _padB8[0x18];
  /* 0xD0 */ rex::kernel::GuestStdVector<
      CharaTimedEffect_t, rex::kernel::GuestStdVectorLayout::kWithAllocator>
      timedEffects;
  /* 0xE0 */ rex::kernel::GuestStdVector<
      CharaPassiveEffect_t, rex::kernel::GuestStdVectorLayout::kWithAllocator>
      passiveEffects;

  std::vector<Chara::EffectEntry> PassiveEffects() const;
  std::vector<Chara::EffectEntry> TimedEffects() const;
};
REX_STATIC_ASSERT_SIZE(CharaBattleParams_t, 0xF0);
static_assert(offsetof(CharaBattleParams_t, statusResist) == 0x20);
static_assert(offsetof(CharaBattleParams_t, elementDefense) == 0x2C);
static_assert(offsetof(CharaBattleParams_t, attack) == 0x38);
static_assert(offsetof(CharaBattleParams_t, agility) == 0x54);
static_assert(offsetof(CharaBattleParams_t, curHP) == 0x6C);
static_assert(offsetof(CharaBattleParams_t, curMP) == 0x70);
static_assert(offsetof(CharaBattleParams_t, statusFlags) == 0x98);
static_assert(offsetof(CharaBattleParams_t, maxHP) == 0xB0);
static_assert(offsetof(CharaBattleParams_t, maxMP) == 0xB4);
static_assert(offsetof(CharaBattleParams_t, paralyzeTurns) == 0x84);
static_assert(offsetof(CharaBattleParams_t, stunTurns) == 0x88);
static_assert(offsetof(CharaBattleParams_t, timedEffects) == 0xD0);
static_assert(offsetof(CharaBattleParams_t, passiveEffects) == 0xE0);

// The block at Chara+0x1AF0 and each of the nine records in
// PlayerChara_t::classes are the same type: Chara_CopyStatBlock copies one
// onto the other field for field. The player body spends on level and exp the
// two words a class record spends on rank and sp.
struct CharaStatBlock_t {
  /* 0x000 */ be_u16 stats[kCharaBlockStatCount];
  /* 0x00A */ u8 _pad00A[0x06];
  /* 0x010 */ be_u32 rank; // level, on the player body
  /* 0x014 */ be_u32 sp;   // exp, on the player body
  /* 0x018 */ be_u32 extraBonus;
  /* 0x01C */ be_u16 stats2[kCharaBlockStatCount];
  /* 0x026 */ u8 _pad026[0x02];
  /* 0x028 */ be_u32 equipment[kCharaEquipCount];
  /* 0x044 */ be_u32 equipCount;
  /* 0x048 */ u8 _pad048[0x1C];
  /* 0x064 */ CharaSkillSlot_t slots[kCharaSkillSlotCount];
  /* 0x154 */ be_u32 slotCount;
  /* 0x158 */ u8 resistBonus[kCharaResistCount];
  /* 0x163 */ u8 _pad163[0x05];
};
REX_STATIC_ASSERT_SIZE(CharaStatBlock_t, 0x168);
static_assert(offsetof(CharaStatBlock_t, rank) == 0x010);
static_assert(offsetof(CharaStatBlock_t, sp) == 0x014);
static_assert(offsetof(CharaStatBlock_t, equipment) == 0x028);
static_assert(offsetof(CharaStatBlock_t, equipCount) == 0x044);
static_assert(offsetof(CharaStatBlock_t, slots) == 0x064);
static_assert(offsetof(CharaStatBlock_t, slotCount) == 0x154);
static_assert(offsetof(CharaStatBlock_t, resistBonus) == 0x158);

// The model every Chara embeds. A standalone is_view_toon_object is a CharaVO
// with no Chara around it.
struct CharaVO_t {
  /* 0x0000 */ VisualObject_t base;
  /* 0x1228 */ u8 unk_0x1228[0x1594 - 0x1228];
  // Set for a model with a mirror material. CharaVO__BindConstantsAndTexture
  // then binds the mirror component at +0x1344, and that bind writes PS
  // c50..c52 too.
  /* 0x1594 */ be_u32 mirror;
  /* 0x1598 */ u8 unk_0x1598[0x159C - 0x1598];
};
static_assert(offsetof(CharaVO_t, base) == 0x0000);
static_assert(offsetof(CharaVO_t, mirror) == 0x1594);
REX_STATIC_ASSERT_SIZE(CharaVO_t, 0x159C);

// The vtable'd character object Chara__ctor builds, shared by party members,
// enemies and NPCs: charaVO carries the model and world transform, params the
// combat state. Everything past it belongs to whichever body extends this base.
struct Chara_t {
  /* 0x0000 */ be_u32 vtable;
  /* 0x0004 */ u8 unk_0x0004[0x04];
  /* 0x0008 */ CharaVO_t charaVO;
  /* 0x15A4 */ u8 unk_0x15A4[0x15D8 - 0x15A4]; // ChrPresetAnim
  /* 0x15D8 */ be_f32 position[3];
  /* 0x15E4 */ be_f32 rotation[3];
  /* 0x15F0 */ u8 _pad15F0[0xCC];
  // Position in the marching order, and the camp formation grid's only storage:
  // the Rank screen derives row from partyOrder / activeCount and column from
  // 4 - partyOrder % activeCount. Never renumber it flat.
  /* 0x16BC */ be_u32 partyOrder;
  /* 0x16C0 */ u8 _pad16C0[0x3C];
  /* 0x16FC */ CharaBattleParams_t params;
  /* 0x17EC */ u8 _pad17EC[0x34];
  /* 0x1820 */ be_u32 kind; // Chara__ctor's first argument
  /* 0x1824 */ be_u32
      slotId; // 10/20/30/40/50, the engine spells pc%02d from slotId/10
  /* 0x1828 */ be_u32 shown;
  /* 0x182C */ u8 unk_0x182C[0x1948 - 0x182C];
  /* 0x1948 */ be_f32 walkYaw;
  /* 0x194C */ be_u32 walkMode;
  /* 0x1950 */ be_u32 walkProgress;
  /* 0x1954 */ u8 unk_0x1954[0x195C - 0x1954];
  /* 0x195C */ be_u32 walkPhase;
  /* 0x1960 */ be_u32 walkActive;
  /* 0x1964 */ u8 unk_0x1964[0x1970 - 0x1964];
  /* 0x1970 */ be_f32 walkSpeed;
  /* 0x1974 */ u8 unk_0x1974[0x1AF0 - 0x1974];
};
REX_STATIC_ASSERT_SIZE(Chara_t, 0x1AF0);
static_assert(offsetof(Chara_t, charaVO) == 0x0008);
static_assert(offsetof(Chara_t, position) == 0x15D8);
static_assert(offsetof(Chara_t, rotation) == 0x15E4);
static_assert(offsetof(Chara_t, partyOrder) == 0x16BC);
static_assert(offsetof(Chara_t, params) == 0x16FC);
static_assert(offsetof(Chara_t, kind) == 0x1820);
static_assert(offsetof(Chara_t, slotId) == 0x1824);
static_assert(offsetof(Chara_t, shown) == 0x1828);
static_assert(offsetof(Chara_t, walkYaw) == 0x1948);
static_assert(offsetof(Chara_t, walkMode) == 0x194C);
static_assert(offsetof(Chara_t, walkProgress) == 0x1950);
static_assert(offsetof(Chara_t, walkPhase) == 0x195C);
static_assert(offsetof(Chara_t, walkActive) == 0x1960);
static_assert(offsetof(Chara_t, walkSpeed) == 0x1970);

} // namespace bd::engine
