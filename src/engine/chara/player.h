/**
 * @file    engine/chara/player.h
 * @brief   The party member body over the Chara base, and the class table
 *          its classes and abilities come from.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#pragma once

#include <cstddef>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <rex/types.h>

#include "engine/chara/chara.h"
#include "engine/db/game_tables.h"
#include "engine/mirror.h"

namespace bd::engine {

enum class SkillGrantResult : u8 { kGranted, kNoMember, kUndefined, kNotInTable };

class Player : public Chara {
public:
  // One entry of a class record's equipped skill list: which class supplied
  // the skill, and its rank within that class.
  struct SkillSlot {
    u32 classIndex;
    u32 rank;
  };

  // One skill a class grants, as the shipped class table records it. namePtr
  // is a wide string the engine hands straight to d2anime.
  struct ClassSkill {
    u32 rank;
    u32 effectType;
    u32 value;
    u32 namePtr;
  };

  Player() = default;
  explicit Player(u32 address) : Chara(address) {}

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

  // Engine thread. Writes every added ability the class table lacks, and
  // removes the ones it refuses.
  static void WriteAddedAbilities();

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
  bool SetUnlockedClasses(u32 mask);
  bool IsClassUnlocked(CharaClass c) const;
  u32 ClassRank(CharaClass c) const;
  u32 ClassSP(CharaClass c) const;
  bool SetClassSP(CharaClass c, u32 v);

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
  bool SetPermanentBonus(engine::PermanentBonus which, u32 v);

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

  // Before the title launches.
  static void AttachTitle();

  // After the title unloaded. Clears the added abilities and the skill grants
  // without touching game memory.
  static void DetachTitle();

  // Removes every grant an owner made. The lists lose them at each member's
  // next Player__RecalcParams.
  static void RemoveSkillsOf(std::string_view owner);

  // Engine thread. Player__RecalcParams the way the engine's own callers reach
  // it: the added abilities are written first and the granted techniques
  // applied after.
  void Recalc();
};

// One of the nine job records in PlayerChara_t::classes.
using CharaClassRecord_t = CharaStatBlock_t;
REX_STATIC_ASSERT_SIZE(CharaClassRecord_t, 0x168);
static_assert(offsetof(CharaClassRecord_t, rank) == 0x10);
static_assert(offsetof(CharaClassRecord_t, sp) == 0x14);

// The head of the table g_pCharaBaseStatTable points at.
struct CharaBaseStatTable_t {
  /* 0x00 */ be_u32 maxLevel;
};
static_assert(offsetof(CharaBaseStatTable_t, maxLevel) == 0x00);

// Chara extended for a party member.
struct PlayerChara_t {
  /* 0x0000 */ Chara_t base;
  /* 0x1AF0 */ be_u16 baseStats[kCharaBlockStatCount];
  /* 0x1AFA */ u8 _pad1AFA[0x06];
  /* 0x1B00 */ be_u32 level;
  /* 0x1B04 */ be_u32 exp;
  /* 0x1B08 */ u8 _pad1B08[0x10];
  /* 0x1B18 */ be_u32
      equipment[kCharaEquipCount]; // item ids, equipCount of them live
  /* 0x1B34 */ be_u32
      equipCount; // Player__RecalcParams sets 4 or 5, load clamps to 7
  /* 0x1B38 */ be_u32 unlockedClasses;    // ClassBit(CharaClass)
  /* 0x1B3C */ be_u32 classGate;          // gates the class recompute
  /* 0x1B40 */ be_u32 activeClass;        // CharaClass
  /* 0x1B44 */ be_u32 activeClassLatched; // copy Player__RecalcParams stamps
  /* 0x1B48 */ u8 _pad1B48[0x10];
  /* 0x1B58 */ CharaClassRecord_t classes[kCharaClassCount];
  /* 0x2800 */ be_u32 permanentBonus[kPermanentBonusCount];
  /* 0x281C */ u8 _pad281C[0x0C];
};
REX_STATIC_ASSERT_SIZE(PlayerChara_t, 0x2828);
static_assert(offsetof(PlayerChara_t, baseStats) == 0x1AF0);
static_assert(offsetof(PlayerChara_t, level) == 0x1B00);
static_assert(offsetof(PlayerChara_t, exp) == 0x1B04);
static_assert(offsetof(PlayerChara_t, equipment) == 0x1B18);
static_assert(offsetof(PlayerChara_t, equipCount) == 0x1B34);
static_assert(offsetof(PlayerChara_t, unlockedClasses) == 0x1B38);
static_assert(offsetof(PlayerChara_t, classGate) == 0x1B3C);
static_assert(offsetof(PlayerChara_t, activeClass) == 0x1B40);
static_assert(offsetof(PlayerChara_t, classes) == 0x1B58);
static_assert(offsetof(PlayerChara_t, permanentBonus) == 0x2800);

// One ability a class grants. Chara_FindClassSkill finds a class entry by
// classId then scans its skills for a rank. The camp Skill screen orders rows
// by index and shows name and desc as they are, both wide strings.
struct CharaSkillDef_t {
  /* 0x00 */ be_u32 rank;
  /* 0x04 */ be_u32 index;
  /* 0x08 */ be_u32 code;
  /* 0x0C */ be_u32 param;
  /* 0x10 */ be_u32 name;
  /* 0x14 */ be_u32 desc;
};
REX_STATIC_ASSERT_SIZE(CharaSkillDef_t, 0x18);
static_assert(offsetof(CharaSkillDef_t, index) == 0x04);
static_assert(offsetof(CharaSkillDef_t, code) == 0x08);
static_assert(offsetof(CharaSkillDef_t, param) == 0x0C);
static_assert(offsetof(CharaSkillDef_t, name) == 0x10);
static_assert(offsetof(CharaSkillDef_t, desc) == 0x14);

inline constexpr u32 kClassSkillCount = 15;
inline constexpr u32 kClassInnateCount = 3;
inline constexpr u32 kClassAbilityCount = kClassSkillCount + kClassInnateCount;

// One entry of the table g_pCharaClassTable points at.
struct CharaClassTableEntry_t {
  /* 0x000 */ u8 _pad000[0x10];
  /* 0x010 */ be_u32 classId;
  /* 0x014 */ be_i16 strength;
  /* 0x016 */ be_i16 agility;
  /* 0x018 */ be_i16 intellect;
  /* 0x01A */ be_i16 wisdom;
  /* 0x01C */ be_i16 vitality;
  /* 0x01E */ u8 _pad01E[0x0E];
  /* 0x02C */ be_i32 evade;
  /* 0x030 */ u8 _pad030[0x0C];
  /* 0x03C */ be_u32 name;
  /* 0x040 */ u8 _pad040[0x10];
  /* 0x050 */ CharaSkillDef_t skills[kClassSkillCount];
  /* 0x1B8 */ CharaSkillDef_t innate[kClassInnateCount];
  /* 0x200 */ u8 _pad200[0x30];
};
REX_STATIC_ASSERT_SIZE(CharaClassTableEntry_t, 0x230);
static_assert(offsetof(CharaClassTableEntry_t, classId) == 0x010);
static_assert(offsetof(CharaClassTableEntry_t, strength) == 0x014);
static_assert(offsetof(CharaClassTableEntry_t, vitality) == 0x01C);
static_assert(offsetof(CharaClassTableEntry_t, evade) == 0x02C);
static_assert(offsetof(CharaClassTableEntry_t, name) == 0x03C);
static_assert(offsetof(CharaClassTableEntry_t, skills) == 0x050);
static_assert(offsetof(CharaClassTableEntry_t, innate) == 0x1B8);

} // namespace bd::engine
