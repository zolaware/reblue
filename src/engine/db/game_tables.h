/**
 * @file    engine/db/game_tables.h
 * @brief   The item and skill tables DatabaseTask has already parsed, and
 *          lookups in them.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <rex/types.h>

#include "engine/mirror.h"

namespace bd::engine {

struct PHENOME__TABLE {
  /* 0x00 */ be_u32 vtable;
  /* 0x04 */ be_u32 flags;
  /* 0x08 */ be_u32 name;
  /* 0x0C */ be_u32 record;
  /* 0x10 */ be_u32 desc;
  /* 0x14 */ be_u32 id;
  /* 0x18 */ be_i32 engineType;
  /* 0x1C */ be_i32 subtype;
  /* 0x20 */ be_i32 targetShape;
  /* 0x24 */ be_i32 reach;
  /* 0x28 */ be_i32 targetSide;
  /* 0x2C */ be_i32 usable;
  /* 0x30 */ u8 _pad30[0x40 - 0x30];
};
static_assert(offsetof(PHENOME__TABLE, vtable) == 0x00);
static_assert(offsetof(PHENOME__TABLE, flags) == 0x04);
static_assert(offsetof(PHENOME__TABLE, name) == 0x08);
static_assert(offsetof(PHENOME__TABLE, record) == 0x0C);
static_assert(offsetof(PHENOME__TABLE, desc) == 0x10);
static_assert(offsetof(PHENOME__TABLE, id) == 0x14);
static_assert(offsetof(PHENOME__TABLE, engineType) == 0x18);
static_assert(offsetof(PHENOME__TABLE, subtype) == 0x1C);
static_assert(offsetof(PHENOME__TABLE, targetShape) == 0x20);
static_assert(offsetof(PHENOME__TABLE, reach) == 0x24);
static_assert(offsetof(PHENOME__TABLE, targetSide) == 0x28);
static_assert(offsetof(PHENOME__TABLE, usable) == 0x2C);
REX_STATIC_ASSERT_SIZE(PHENOME__TABLE, 0x40);

// The command a skill row's file type names.
enum class SkillCommand : u32 {
  kSkill = 0,
  kSpell = 1,
  kBattleCommand = 2,
  kSkipsWallAndReflectChecks = 8,
  kSkipsTargetStateChecks = 9,
  kAddEnemies = 6,
  kReviveFallen = 7,
  kDialogueLine = 10,
  kSwapOutEnemies = 11,
};

// The bits of the usable column.
enum class Usable : u32 { kField = 1, kBattle = 2 };

enum class TargetSide : u32 { kAlly = 1, kEnemy = 2, kAll = 3 };

enum class TargetShape : u32 {
  kNone = 0,
  kSingle = 4,
  kFormation = 7,
  kParty = 8,
  kCircle = 1,
  kRow = 5,
  kColumn = 6,
};

enum class Reach : u32 {
  kNone = 0,
  kShortRange = 1,
  kLongRange = 2,
  kFrontOnly = 3,
  kBackOnly = 4,
};

// The values are the file's own numbers of the mode of an effect row.
enum class EffectMode : u32 {
  kFlatScaledByTheUsersStats = 0,
  kPercentOfMax = 1,
  kSet = 2,
  kPercentOfCurrent = 3,
  kFlatNotScaled = 4,
};

enum class AreaMode : u32 { kNoCharge = 6, kAreaGrows = 3, kHitsGrow = 4 };

// The values are the bits of the flags of a skill row.
enum class SkillFlag : u32 {
  kHidesSkillName = 0x80,
  kSkipsWallAndReflectChecks = 0x400,
  kSkipsTargetStateChecks = 0x800,
  kIgnoresDefense = 0x1000,
  kCanHitTargetsThatDive = 0x2000,
  kGoldWonGrowsByHPLost = 0x4000,
};

enum class Attribute : u32 {
  kNonElemental = 1,
  kFire = 2,
  kWater = 4,
  kWind = 8,
  kEarth = 16,
  kLight = 32,
  kDark = 64,
};

// The values are the file's own param of an effect row of type status.
enum class EffectStatus : u32 {
  kSleep = 0,
  kDizzy = 1,
  kPoison = 2,
  kPanic = 3,
  kParalyze = 4,
  kStun = 5,
  kKelolon = 6,
  kStink = 7,
  kPetrify = 8,
  kKO = 9,
};

// The values are the file's own param of an effect row of type state.
enum class EffectState : u32 {
  kAgility = 11,
  kAmpedUp = 21,
  kHit = 22,
  kEvade = 23,
  kAttack = 25,
  kSpell = 26,
  kShield = 8,
  kShell = 9,
  kMagicEvade = 24,
  kTrapfloor = 2,
  kHPHeal = 3,
  kMPHeal = 13,
  kKelolonPower = 18,
  kStop = 27,
  kBurning = 28,
  kFrozen = 29,
  kSealed = 30,
  kSwallowed = 33,
  kPossessed = 34,
  kDefend = 7,
  kMagicDefend = 20,
  kReflect = 6,
  kPhysicalWall = 14,
  kMagicWall = 15,
  kPrevive = 16,
  kDoppelganger = 17,
  kReplicate = 38,
  kZombie = 31,
  kGhost = 32,
  kDelayedSkill = 19,
  kElementalMagicBoost = 35,
  kHPGainOnAttack = 36,
  kMPGainOnAttack = 37,
};

// The file types of an effect row.
enum class EffectType : u32 {
  kHPChange = 0,
  kMPChange = 1,
  kMaxHP = 27,
  kMaxMP = 28,
  kPhysicalAttack = 21,
  kPhysicalDefense = 22,
  kPhysicalAccuracy = 23,
  kPhysicalEvasion = 24,
  kMagicAttack = 25,
  kMagicDefense = 26,
  kRecovery = 38,
  kAgility = 39,
  kStatusAilment = 3,
  kBuffOrDebuff = 4,
  kAbility = 34,
  kSteal = 44,
  kBattleMessage = 40,
  kSleepResistance = 6,
  kKelolonResistance = 7,
  kDizzyResistance = 8,
  kPoisonResistance = 9,
  kParalysisResistance = 10,
  kPanicResistance = 11,
  kStinkResistance = 12,
  kPetrifyResistance = 13,
  kStunResistance = 14,
  kKOResistance = 41,
  kCancelResistance = 15,
  kSlowResistance = 49,
  kEraseResistance = 50,
  kNonElementalResistance = 16,
  kFireResistance = 17,
  kWaterResistance = 18,
  kEarthResistance = 19,
  kWindResistance = 20,
  kLightResistance = 51,
  kDarkResistance = 52,
  kBattleState = 35,
  kFormChange = 36,
  kBuffAndDebuffRemoval = 37,
  kSwap = 43,
  kHPCut = 45,
  kRemovalFromBattle = 46,
  kRowChange = 47,
  kTurnOrder = 48,
  kOverheatGauge = 53,
  kDamageByABattleCount = 55,
  kShadowClassLevel = 56,
  kNoEffect = 58,
  kFieldStealth = 59,
  kHPOffering = 60,
  kInstantKOByRace = 61,
  // Compares family, held in the value cell, with target params +0xA4.
  kInstantKOByFamily = 62,
};

enum class BattleFlag : u32 {
  kHasHeight = 0,
  kDoublePhysicalDamage = 1,
  kPhysicalGuard = 2,
  kSorcerersGuard = 3,
  kVenomGuard = 4,
  kInvincible = 5,
  kSacrifice = 6,
  kCharging = 7,
  kReadyStance = 8,
  kFastestAction = 9,
  kRedBarrier = 10,
  kControl = 11,
  kDive = 12,
  kCannotAttack = 13,
  kIgnoreDefense = 14,
  kUnlimitedHP = 15,
  kAfterWeaponMaster = 16,
  kPCVanished = 17,
  kExorcism = 18,
  // Flag bit 21, read by the handler at 0x8237D478.
  kFlying = 19,
  kCannotEvade = 20,
};

enum class BuffAndDebuffRemoval : u32 {
  kTimedStatAndResistanceChanges = 0,
  kBuffsAndDebuffs = 1,
  kBoth = 2,
};

enum class Swap : u32 {
  kHPAndMP = 0,
  kStatusAilments = 1,
  kAttackAndMagicStats = 2,
};

enum class RemovalFromBattle : u32 {
  kVanish = 0,
  kBlownAway = 1,
  kEaten = 2,
};

enum class RowChange : u32 { kFront = 0, kBack = 1, kSwap = 2 };

enum class BattleCount : u32 {
  // Play record +0xA50.
  kBattles = 0,
  kWins = 1,
  kEscapes = 2,
  // Play record +0xA64, counted by bdPlayRecordCountDefeat at 0x82370C70.
  kDefeats = 3,
};

enum class Race : u32 {
  kLivingMonster = 0,
  kGhost = 1,
  kMachine = 2,
  kLivingMagicalMonster = 3,
};

enum class AttackKind : u32 { kPhysical = 0, kMagic = 1 };

inline constexpr i64 kInt32Min = -(i64{1} << 31);
inline constexpr i64 kInt32Max = (i64{1} << 31) - 1;
inline constexpr i64 kEffectRateMax = 200;
inline constexpr i64 kEffectRateDefault = 100;
inline constexpr i64 kEffectModeMax = 4;

// The labels of the engine's motion script table, with the slot number the
// engine gives each.
enum class ScriptLabel : u32 {
  kAp01 = 0,
  kAp02 = 1,
  kWt01 = 2,
  kWt02 = 3,
  kDy01 = 4,
  kMf01 = 5,
  kMb01 = 6,
  kRf01 = 7,
  kGd01a = 8,
  kGd01b = 9,
  kGd01c = 10,
  kDm01 = 11,
  kDm02 = 12,
  kSt01a = 13,
  kSt01b = 14,
  kSt01c = 15,
  kSt02a = 16,
  kSt02b = 17,
  kSt02c = 18,
  kSt03a = 19,
  kSt03b = 20,
  kSt03c = 21,
  kAt01 = 22,
  kRa01 = 23,
  kRa02 = 24,
  kRa03 = 25,
  kRa04 = 26,
  kRa05 = 27,
  kCa01 = 28,
  kCa02 = 29,
  kCa03 = 30,
  kCa04 = 31,
  kCa05 = 32,
  kMg01 = 33,
  kMg02 = 34,
  kMg03 = 35,
  kMg04 = 36,
  kMg05 = 37,
  kMg06 = 38,
  kSk01 = 39,
  kSk02 = 40,
  kSk03 = 41,
  kSk04 = 42,
  kSk05 = 43,
  kSk06 = 44,
  kSk07 = 45,
  kSk08 = 46,
  kSk09 = 47,
  kSk10 = 48,
  kGs01a = 49,
  kGs01b = 50,
  kGs01c = 51,
  kSl01 = 52,
  kIt01 = 53,
  kIt02 = 54,
  kAv01 = 55,
  kPl01a = 56,
  kPl01b = 57,
  kPl01c = 58,
  kRe01 = 59,
  kDd01 = 60,
  kDd02 = 61,
  kDd03 = 62,
  kEs01 = 63,
  kWi01 = 64,
  kCc01 = 65,
  kAf01 = 66,
  kSc01a = 67,
  kSc01b = 68,
  kSc01c = 69,
  kSc02a = 70,
  kSc02b = 71,
  kSc02c = 72,
  kSc03a = 73,
  kSc03b = 74,
  kSc03c = 75,
  kSm01 = 76,
};

// The command table at 0x82060600 without its IF and RAND commands.
enum class ScriptCommand : u32 {
  kSetMotion = 1,
  kSetSiluetMotion = 2,
  kSetSiluetEnable = 3,
  kSetMove = 4,
  kSetRotate = 5,
  kSetExtend = 6,
  kSetNodeThrow = 7,
  kSetSiluetRotate = 8,
  kSetSiluetExtend = 9,
  kSetDamage = 10,
  kSetCamera = 11,
  kSetCameraMode = 12,
  kSetEffect = 13,
  kSetEffSeq = 14,
  kSetSE = 15,
  kSetFade = 16,
  kSetCameraQuake = 17,
  kSetScenePause = 18,
  kSetSceneSlow = 19,
  kSetFace = 20,
  kSetLip = 21,
  kSetSceneLight = 22,
  kSetD2Anime = 23,
  kSetPostEffect = 24,
  kSetEnd = 25,
  kSetMapChange = 26,
  kSetSiluetChange = 27,
  kSetSMMotion = 28,
  kSetSkillEnd = 29,
  kSetSceneFade = 30,
  kSetColor = 31,
  kSetSiluetColor = 32,
  kSetVibration = 33,
  kSetSEVolume = 34,
  kSetModeChange = 35,
};

// The words of the four place tables of the line parsers, as one set.
enum class ScriptPlace : u32 {
  kNone = 0,
  kTarget = 1,
  kOrigin = 2,
  kForward = 3,
  kBack = 4,
  kReference = 5,
  kCenter = 6,
  kOwner = 7,
  kSiluet = 8,
  kWorld = 9,
  kSummon = 10,
  kEnemy = 11,
  kEnemyEx = 12,
  kParty = 13,
  kAll = 14,
  kAllEx = 15,
};

inline constexpr std::array<EnumEntry, 9> kCommandEntries{{
    EnumEntry::Of("skill", SkillCommand::kSkill),
    EnumEntry::Of("spell", SkillCommand::kSpell),
    EnumEntry::Of("battle_command", SkillCommand::kBattleCommand),
    EnumEntry::Of("skips_wall_and_reflect_checks",
                  SkillCommand::kSkipsWallAndReflectChecks),
    EnumEntry::Of("skips_target_state_checks",
                  SkillCommand::kSkipsTargetStateChecks),
    EnumEntry::Of("add_enemies", SkillCommand::kAddEnemies),
    EnumEntry::Of("revive_fallen", SkillCommand::kReviveFallen),
    EnumEntry::Of("dialogue_line", SkillCommand::kDialogueLine),
    EnumEntry::Of("swap_out_enemies", SkillCommand::kSwapOutEnemies),
}};

inline constexpr std::array<EnumEntry, 2> kUsableEntries{{
    EnumEntry::Of("field", Usable::kField),
    EnumEntry::Of("battle", Usable::kBattle),
}};

inline constexpr std::array<EnumEntry, 3> kTargetSideEntries{{
    EnumEntry::Of("ally", TargetSide::kAlly),
    EnumEntry::Of("enemy", TargetSide::kEnemy),
    EnumEntry::Of("all", TargetSide::kAll),
}};

inline constexpr std::array<EnumEntry, 7> kTargetShapeEntries{{
    EnumEntry::Of("none", TargetShape::kNone),
    EnumEntry::Of("single", TargetShape::kSingle),
    EnumEntry::Of("formation", TargetShape::kFormation),
    EnumEntry::Of("party", TargetShape::kParty),
    EnumEntry::Of("circle", TargetShape::kCircle),
    EnumEntry::Of("row", TargetShape::kRow),
    EnumEntry::Of("column", TargetShape::kColumn),
}};

inline constexpr std::array<EnumEntry, 5> kReachEntries{{
    EnumEntry::Of("none", Reach::kNone),
    EnumEntry::Of("short_range", Reach::kShortRange),
    EnumEntry::Of("long_range", Reach::kLongRange),
    EnumEntry::Of("front_only", Reach::kFrontOnly),
    EnumEntry::Of("back_only", Reach::kBackOnly),
}};

inline constexpr std::array<EnumEntry, 5> kEffectModeEntries{{
    EnumEntry::Of("flat_scaled_by_the_users_stats",
                  EffectMode::kFlatScaledByTheUsersStats),
    EnumEntry::Of("percent_of_max", EffectMode::kPercentOfMax),
    EnumEntry::Of("set", EffectMode::kSet),
    EnumEntry::Of("percent_of_current", EffectMode::kPercentOfCurrent),
    EnumEntry::Of("flat_not_scaled", EffectMode::kFlatNotScaled),
}};

inline constexpr std::array<EnumEntry, 3> kAreaModeEntries{{
    EnumEntry::Of("no_charge", AreaMode::kNoCharge),
    EnumEntry::Of("area_grows", AreaMode::kAreaGrows),
    EnumEntry::Of("hits_grow", AreaMode::kHitsGrow),
}};

inline constexpr std::array<EnumEntry, 6> kSkillFlagEntries{{
    EnumEntry::Of("hides_skill_name", SkillFlag::kHidesSkillName),
    EnumEntry::Of("skips_wall_and_reflect_checks",
                  SkillFlag::kSkipsWallAndReflectChecks),
    EnumEntry::Of("skips_target_state_checks",
                  SkillFlag::kSkipsTargetStateChecks),
    EnumEntry::Of("ignores_defense", SkillFlag::kIgnoresDefense),
    EnumEntry::Of("can_hit_targets_that_dive", SkillFlag::kCanHitTargetsThatDive),
    EnumEntry::Of("gold_won_grows_by_hp_lost", SkillFlag::kGoldWonGrowsByHPLost),
}};

inline constexpr std::array<EnumEntry, 7> kAttributeEntries{{
    EnumEntry::Of("non_elemental", Attribute::kNonElemental),
    EnumEntry::Of("fire", Attribute::kFire),
    EnumEntry::Of("water", Attribute::kWater),
    EnumEntry::Of("wind", Attribute::kWind),
    EnumEntry::Of("earth", Attribute::kEarth),
    EnumEntry::Of("light", Attribute::kLight),
    EnumEntry::Of("dark", Attribute::kDark),
}};

inline constexpr std::array<EnumEntry, 10> kEffectStatusEntries{{
    EnumEntry::Of("sleep", EffectStatus::kSleep),
    EnumEntry::Of("dizzy", EffectStatus::kDizzy),
    EnumEntry::Of("poison", EffectStatus::kPoison),
    EnumEntry::Of("panic", EffectStatus::kPanic),
    EnumEntry::Of("paralyze", EffectStatus::kParalyze),
    EnumEntry::Of("stun", EffectStatus::kStun),
    EnumEntry::Of("kelolon", EffectStatus::kKelolon),
    EnumEntry::Of("stink", EffectStatus::kStink),
    EnumEntry::Of("petrify", EffectStatus::kPetrify),
    EnumEntry::Of("ko", EffectStatus::kKO),
}};

inline constexpr std::array<EnumEntry, 33> kEffectStateEntries{{
    EnumEntry::Of("agility", EffectState::kAgility),
    EnumEntry::Of("amped_up", EffectState::kAmpedUp),
    EnumEntry::Of("accuracy", EffectState::kHit),
    EnumEntry::Of("evasion", EffectState::kEvade),
    EnumEntry::Of("attack", EffectState::kAttack),
    EnumEntry::Of("spell", EffectState::kSpell),
    EnumEntry::Of("shield", EffectState::kShield),
    EnumEntry::Of("shell", EffectState::kShell),
    EnumEntry::Of("magic_evasion", EffectState::kMagicEvade),
    EnumEntry::Of("trapfloor", EffectState::kTrapfloor),
    EnumEntry::Of("hp_heal", EffectState::kHPHeal),
    EnumEntry::Of("mp_heal", EffectState::kMPHeal),
    EnumEntry::Of("kelolon_power", EffectState::kKelolonPower),
    EnumEntry::Of("stop", EffectState::kStop),
    EnumEntry::Of("burning", EffectState::kBurning),
    EnumEntry::Of("frozen", EffectState::kFrozen),
    EnumEntry::Of("sealed", EffectState::kSealed),
    EnumEntry::Of("swallowed", EffectState::kSwallowed),
    EnumEntry::Of("possessed", EffectState::kPossessed),
    EnumEntry::Of("defend", EffectState::kDefend),
    EnumEntry::Of("magic_defend", EffectState::kMagicDefend),
    EnumEntry::Of("reflect", EffectState::kReflect),
    EnumEntry::Of("physical_wall", EffectState::kPhysicalWall),
    EnumEntry::Of("magic_wall", EffectState::kMagicWall),
    EnumEntry::Of("previve", EffectState::kPrevive),
    EnumEntry::Of("doppelganger", EffectState::kDoppelganger),
    EnumEntry::Of("replicate", EffectState::kReplicate),
    EnumEntry::Of("zombie", EffectState::kZombie),
    EnumEntry::Of("ghost", EffectState::kGhost),
    EnumEntry::Of("delayed_skill", EffectState::kDelayedSkill),
    EnumEntry::Of("elemental_magic_boost", EffectState::kElementalMagicBoost),
    EnumEntry::Of("hp_gain_on_attack", EffectState::kHPGainOnAttack),
    EnumEntry::Of("mp_gain_on_attack", EffectState::kMPGainOnAttack),
}};

inline constexpr std::array<EnumEntry, 53> kEffectTypeEntries{{
    EnumEntry::Of("hp_change", EffectType::kHPChange),
    EnumEntry::Of("mp_change", EffectType::kMPChange),
    EnumEntry::Of("max_hp", EffectType::kMaxHP),
    EnumEntry::Of("max_mp", EffectType::kMaxMP),
    EnumEntry::Of("physical_attack", EffectType::kPhysicalAttack),
    EnumEntry::Of("physical_defense", EffectType::kPhysicalDefense),
    EnumEntry::Of("physical_accuracy", EffectType::kPhysicalAccuracy),
    EnumEntry::Of("physical_evasion", EffectType::kPhysicalEvasion),
    EnumEntry::Of("magic_attack", EffectType::kMagicAttack),
    EnumEntry::Of("magic_defense", EffectType::kMagicDefense),
    EnumEntry::Of("recovery", EffectType::kRecovery),
    EnumEntry::Of("agility", EffectType::kAgility),
    EnumEntry::Of("status_ailment", EffectType::kStatusAilment),
    EnumEntry::Of("buff_or_debuff", EffectType::kBuffOrDebuff),
    EnumEntry::Of("ability", EffectType::kAbility),
    EnumEntry::Of("steal", EffectType::kSteal),
    EnumEntry::Of("battle_message", EffectType::kBattleMessage),
    EnumEntry::Of("sleep_resistance", EffectType::kSleepResistance),
    EnumEntry::Of("kelolon_resistance", EffectType::kKelolonResistance),
    EnumEntry::Of("dizzy_resistance", EffectType::kDizzyResistance),
    EnumEntry::Of("poison_resistance", EffectType::kPoisonResistance),
    EnumEntry::Of("paralysis_resistance", EffectType::kParalysisResistance),
    EnumEntry::Of("panic_resistance", EffectType::kPanicResistance),
    EnumEntry::Of("stink_resistance", EffectType::kStinkResistance),
    EnumEntry::Of("petrify_resistance", EffectType::kPetrifyResistance),
    EnumEntry::Of("stun_resistance", EffectType::kStunResistance),
    EnumEntry::Of("ko_resistance", EffectType::kKOResistance),
    EnumEntry::Of("cancel_resistance", EffectType::kCancelResistance),
    EnumEntry::Of("slow_resistance", EffectType::kSlowResistance),
    EnumEntry::Of("erase_resistance", EffectType::kEraseResistance),
    EnumEntry::Of("non_elemental_resistance",
                  EffectType::kNonElementalResistance),
    EnumEntry::Of("fire_resistance", EffectType::kFireResistance),
    EnumEntry::Of("water_resistance", EffectType::kWaterResistance),
    EnumEntry::Of("earth_resistance", EffectType::kEarthResistance),
    EnumEntry::Of("wind_resistance", EffectType::kWindResistance),
    EnumEntry::Of("light_resistance", EffectType::kLightResistance),
    EnumEntry::Of("dark_resistance", EffectType::kDarkResistance),
    EnumEntry::Of("battle_state", EffectType::kBattleState),
    EnumEntry::Of("form_change", EffectType::kFormChange),
    EnumEntry::Of("buff_and_debuff_removal", EffectType::kBuffAndDebuffRemoval),
    EnumEntry::Of("swap", EffectType::kSwap),
    EnumEntry::Of("hp_cut", EffectType::kHPCut),
    EnumEntry::Of("removal_from_battle", EffectType::kRemovalFromBattle),
    EnumEntry::Of("row_change", EffectType::kRowChange),
    EnumEntry::Of("turn_order", EffectType::kTurnOrder),
    EnumEntry::Of("overheat_gauge", EffectType::kOverheatGauge),
    EnumEntry::Of("damage_by_a_battle_count", EffectType::kDamageByABattleCount),
    EnumEntry::Of("shadow_class_level", EffectType::kShadowClassLevel),
    EnumEntry::Of("no_effect", EffectType::kNoEffect),
    EnumEntry::Of("field_stealth", EffectType::kFieldStealth),
    EnumEntry::Of("hp_offering", EffectType::kHPOffering),
    EnumEntry::Of("instant_ko_by_race", EffectType::kInstantKOByRace),
    {.name = "instant_ko_by_family",
     .value = static_cast<u32>(EffectType::kInstantKOByFamily),
     .text = "KOs a target whose enemy family equals the family field. The "
             "rate field is the chance."},
}};

inline constexpr std::array<EnumEntry, 21> kBattleFlagEntries{{
    EnumEntry::Of("has_height", BattleFlag::kHasHeight),
    EnumEntry::Of("double_physical_damage", BattleFlag::kDoublePhysicalDamage),
    EnumEntry::Of("physical_guard", BattleFlag::kPhysicalGuard),
    EnumEntry::Of("sorcerers_guard", BattleFlag::kSorcerersGuard),
    EnumEntry::Of("venom_guard", BattleFlag::kVenomGuard),
    EnumEntry::Of("invincible", BattleFlag::kInvincible),
    EnumEntry::Of("sacrifice", BattleFlag::kSacrifice),
    {.name = "charging",
     .value = static_cast<u32>(BattleFlag::kCharging),
     .text = "Set while a character waits for its skill to act. Cancel "
             "clears it."},
    EnumEntry::Of("ready_stance", BattleFlag::kReadyStance),
    EnumEntry::Of("fastest_action", BattleFlag::kFastestAction),
    EnumEntry::Of("red_barrier", BattleFlag::kRedBarrier),
    EnumEntry::Of("control", BattleFlag::kControl),
    EnumEntry::Of("dive", BattleFlag::kDive),
    EnumEntry::Of("cannot_attack", BattleFlag::kCannotAttack),
    EnumEntry::Of("ignore_defense", BattleFlag::kIgnoreDefense),
    EnumEntry::Of("unlimited_hp", BattleFlag::kUnlimitedHP),
    EnumEntry::Of("after_weapon_master", BattleFlag::kAfterWeaponMaster),
    EnumEntry::Of("pc_vanished", BattleFlag::kPCVanished),
    EnumEntry::Of("exorcism", BattleFlag::kExorcism),
    {.name = "flying",
     .value = static_cast<u32>(BattleFlag::kFlying),
     .text = "The target is airborne. A skill that hits diving targets "
             "misses it."},
    EnumEntry::Of("cannot_evade", BattleFlag::kCannotEvade),
}};

inline constexpr std::array<EnumEntry, 3> kRemovesEntries{{
    EnumEntry::Of("timed_stat_and_resistance_changes",
                  BuffAndDebuffRemoval::kTimedStatAndResistanceChanges),
    EnumEntry::Of("buffs_and_debuffs", BuffAndDebuffRemoval::kBuffsAndDebuffs),
    {.name = "both",
     .value = static_cast<u32>(BuffAndDebuffRemoval::kBoth),
     .text = "Removes what REMOVES_TIMED_STAT_AND_RESISTANCE_CHANGES and "
             "REMOVES_BUFFS_AND_DEBUFFS remove."},
}};

inline constexpr std::array<EnumEntry, 3> kSwapEntries{{
    EnumEntry::Of("hp_and_mp", Swap::kHPAndMP),
    EnumEntry::Of("status_ailments", Swap::kStatusAilments),
    EnumEntry::Of("attack_and_magic_stats", Swap::kAttackAndMagicStats),
}};

inline constexpr std::array<EnumEntry, 3> kRemovalEntries{{
    {.name = "vanish",
     .value = static_cast<u32>(RemovalFromBattle::kVanish),
     .text = "The target leaves the battle."},
    EnumEntry::Of("blown_away", RemovalFromBattle::kBlownAway),
    EnumEntry::Of("eaten", RemovalFromBattle::kEaten),
}};

inline constexpr std::array<EnumEntry, 3> kRowEntries{{
    EnumEntry::Of("front", RowChange::kFront),
    EnumEntry::Of("back", RowChange::kBack),
    EnumEntry::Of("swap", RowChange::kSwap),
}};

inline constexpr std::array<EnumEntry, 4> kCounterEntries{{
    {.name = "battles",
     .value = static_cast<u32>(BattleCount::kBattles),
     .text = "The battle count the Battle Records screen shows."},
    EnumEntry::Of("wins", BattleCount::kWins),
    EnumEntry::Of("escapes", BattleCount::kEscapes),
    {.name = "defeats",
     .value = static_cast<u32>(BattleCount::kDefeats),
     .text = "The total of enemies defeated."},
}};

inline constexpr std::array<EnumEntry, 4> kRaceEntries{{
    EnumEntry::Of("living_monster", Race::kLivingMonster),
    EnumEntry::Of("ghost", Race::kGhost),
    EnumEntry::Of("machine", Race::kMachine),
    EnumEntry::Of("living_magical_monster", Race::kLivingMagicalMonster),
}};

inline constexpr std::array<EnumEntry, 2> kAttackKindEntries{{
    EnumEntry::Of("physical", AttackKind::kPhysical),
    EnumEntry::Of("magic", AttackKind::kMagic),
}};

inline constexpr std::array<EnumEntry, 77> kScriptLabelEntries{{
    EnumEntry::Of("ap01", ScriptLabel::kAp01),
    EnumEntry::Of("ap02", ScriptLabel::kAp02),
    EnumEntry::Of("wt01", ScriptLabel::kWt01),
    EnumEntry::Of("wt02", ScriptLabel::kWt02),
    EnumEntry::Of("dy01", ScriptLabel::kDy01),
    EnumEntry::Of("mf01", ScriptLabel::kMf01),
    EnumEntry::Of("mb01", ScriptLabel::kMb01),
    EnumEntry::Of("rf01", ScriptLabel::kRf01),
    EnumEntry::Of("gd01a", ScriptLabel::kGd01a),
    EnumEntry::Of("gd01b", ScriptLabel::kGd01b),
    EnumEntry::Of("gd01c", ScriptLabel::kGd01c),
    EnumEntry::Of("dm01", ScriptLabel::kDm01),
    EnumEntry::Of("dm02", ScriptLabel::kDm02),
    EnumEntry::Of("st01a", ScriptLabel::kSt01a),
    EnumEntry::Of("st01b", ScriptLabel::kSt01b),
    EnumEntry::Of("st01c", ScriptLabel::kSt01c),
    EnumEntry::Of("st02a", ScriptLabel::kSt02a),
    EnumEntry::Of("st02b", ScriptLabel::kSt02b),
    EnumEntry::Of("st02c", ScriptLabel::kSt02c),
    EnumEntry::Of("st03a", ScriptLabel::kSt03a),
    EnumEntry::Of("st03b", ScriptLabel::kSt03b),
    EnumEntry::Of("st03c", ScriptLabel::kSt03c),
    EnumEntry::Of("at01", ScriptLabel::kAt01),
    EnumEntry::Of("ra01", ScriptLabel::kRa01),
    EnumEntry::Of("ra02", ScriptLabel::kRa02),
    EnumEntry::Of("ra03", ScriptLabel::kRa03),
    EnumEntry::Of("ra04", ScriptLabel::kRa04),
    EnumEntry::Of("ra05", ScriptLabel::kRa05),
    EnumEntry::Of("ca01", ScriptLabel::kCa01),
    EnumEntry::Of("ca02", ScriptLabel::kCa02),
    EnumEntry::Of("ca03", ScriptLabel::kCa03),
    EnumEntry::Of("ca04", ScriptLabel::kCa04),
    EnumEntry::Of("ca05", ScriptLabel::kCa05),
    EnumEntry::Of("mg01", ScriptLabel::kMg01),
    EnumEntry::Of("mg02", ScriptLabel::kMg02),
    EnumEntry::Of("mg03", ScriptLabel::kMg03),
    EnumEntry::Of("mg04", ScriptLabel::kMg04),
    EnumEntry::Of("mg05", ScriptLabel::kMg05),
    EnumEntry::Of("mg06", ScriptLabel::kMg06),
    EnumEntry::Of("sk01", ScriptLabel::kSk01),
    EnumEntry::Of("sk02", ScriptLabel::kSk02),
    EnumEntry::Of("sk03", ScriptLabel::kSk03),
    EnumEntry::Of("sk04", ScriptLabel::kSk04),
    EnumEntry::Of("sk05", ScriptLabel::kSk05),
    EnumEntry::Of("sk06", ScriptLabel::kSk06),
    EnumEntry::Of("sk07", ScriptLabel::kSk07),
    EnumEntry::Of("sk08", ScriptLabel::kSk08),
    EnumEntry::Of("sk09", ScriptLabel::kSk09),
    EnumEntry::Of("sk10", ScriptLabel::kSk10),
    EnumEntry::Of("gs01a", ScriptLabel::kGs01a),
    EnumEntry::Of("gs01b", ScriptLabel::kGs01b),
    EnumEntry::Of("gs01c", ScriptLabel::kGs01c),
    EnumEntry::Of("sl01", ScriptLabel::kSl01),
    EnumEntry::Of("it01", ScriptLabel::kIt01),
    EnumEntry::Of("it02", ScriptLabel::kIt02),
    EnumEntry::Of("av01", ScriptLabel::kAv01),
    EnumEntry::Of("pl01a", ScriptLabel::kPl01a),
    EnumEntry::Of("pl01b", ScriptLabel::kPl01b),
    EnumEntry::Of("pl01c", ScriptLabel::kPl01c),
    EnumEntry::Of("re01", ScriptLabel::kRe01),
    EnumEntry::Of("dd01", ScriptLabel::kDd01),
    EnumEntry::Of("dd02", ScriptLabel::kDd02),
    EnumEntry::Of("dd03", ScriptLabel::kDd03),
    EnumEntry::Of("es01", ScriptLabel::kEs01),
    EnumEntry::Of("wi01", ScriptLabel::kWi01),
    EnumEntry::Of("cc01", ScriptLabel::kCc01),
    EnumEntry::Of("af01", ScriptLabel::kAf01),
    EnumEntry::Of("sc01a", ScriptLabel::kSc01a),
    EnumEntry::Of("sc01b", ScriptLabel::kSc01b),
    EnumEntry::Of("sc01c", ScriptLabel::kSc01c),
    EnumEntry::Of("sc02a", ScriptLabel::kSc02a),
    EnumEntry::Of("sc02b", ScriptLabel::kSc02b),
    EnumEntry::Of("sc02c", ScriptLabel::kSc02c),
    EnumEntry::Of("sc03a", ScriptLabel::kSc03a),
    EnumEntry::Of("sc03b", ScriptLabel::kSc03b),
    EnumEntry::Of("sc03c", ScriptLabel::kSc03c),
    EnumEntry::Of("sm01", ScriptLabel::kSm01),
}};

inline constexpr std::array<EnumEntry, 35> kScriptCommandEntries{{
    EnumEntry::Of("SET_MOTION", ScriptCommand::kSetMotion),
    EnumEntry::Of("SET_SILUET_MOTION", ScriptCommand::kSetSiluetMotion),
    EnumEntry::Of("SET_SILUET_ENABLE", ScriptCommand::kSetSiluetEnable),
    EnumEntry::Of("SET_MOVE", ScriptCommand::kSetMove),
    EnumEntry::Of("SET_ROTATE", ScriptCommand::kSetRotate),
    EnumEntry::Of("SET_EXTEND", ScriptCommand::kSetExtend),
    EnumEntry::Of("SET_NODE_THROW", ScriptCommand::kSetNodeThrow),
    EnumEntry::Of("SET_SILUET_ROTATE", ScriptCommand::kSetSiluetRotate),
    EnumEntry::Of("SET_SILUET_EXTEND", ScriptCommand::kSetSiluetExtend),
    EnumEntry::Of("SET_DAMAGE", ScriptCommand::kSetDamage),
    EnumEntry::Of("SET_CAMERA", ScriptCommand::kSetCamera),
    EnumEntry::Of("SET_CAMERA_MODE", ScriptCommand::kSetCameraMode),
    EnumEntry::Of("SET_EFFECT", ScriptCommand::kSetEffect),
    EnumEntry::Of("SET_EFFSEQ", ScriptCommand::kSetEffSeq),
    EnumEntry::Of("SET_SE", ScriptCommand::kSetSE),
    EnumEntry::Of("SET_FADE", ScriptCommand::kSetFade),
    EnumEntry::Of("SET_CAMERA_QUAKE", ScriptCommand::kSetCameraQuake),
    EnumEntry::Of("SET_SCENE_PAUSE", ScriptCommand::kSetScenePause),
    EnumEntry::Of("SET_SCENE_SLOW", ScriptCommand::kSetSceneSlow),
    EnumEntry::Of("SET_FACE", ScriptCommand::kSetFace),
    EnumEntry::Of("SET_LIP", ScriptCommand::kSetLip),
    EnumEntry::Of("SET_SCENE_LIGHT", ScriptCommand::kSetSceneLight),
    EnumEntry::Of("SET_D2ANIME", ScriptCommand::kSetD2Anime),
    EnumEntry::Of("SET_POSTEFFECT", ScriptCommand::kSetPostEffect),
    EnumEntry::Of("SET_END", ScriptCommand::kSetEnd),
    EnumEntry::Of("SET_MAP_CHANGE", ScriptCommand::kSetMapChange),
    EnumEntry::Of("SET_SILUET_CHANGE", ScriptCommand::kSetSiluetChange),
    EnumEntry::Of("SET_SM_MOTION", ScriptCommand::kSetSMMotion),
    EnumEntry::Of("SET_SKILL_END", ScriptCommand::kSetSkillEnd),
    EnumEntry::Of("SET_SCENE_FADE", ScriptCommand::kSetSceneFade),
    EnumEntry::Of("SET_COLOR", ScriptCommand::kSetColor),
    EnumEntry::Of("SET_SILUET_COLOR", ScriptCommand::kSetSiluetColor),
    EnumEntry::Of("SET_VIBRATION", ScriptCommand::kSetVibration),
    EnumEntry::Of("SET_SE_VOLUME", ScriptCommand::kSetSEVolume),
    EnumEntry::Of("SET_MODE_CHANGE", ScriptCommand::kSetModeChange),
}};

inline constexpr std::array<EnumEntry, 16> kScriptPlaceEntries{{
    EnumEntry::Of("NONE", ScriptPlace::kNone),
    EnumEntry::Of("TARGET", ScriptPlace::kTarget),
    EnumEntry::Of("ORIGIN", ScriptPlace::kOrigin),
    EnumEntry::Of("FORWARD", ScriptPlace::kForward),
    EnumEntry::Of("BACK", ScriptPlace::kBack),
    EnumEntry::Of("REFERENCE", ScriptPlace::kReference),
    EnumEntry::Of("CENTER", ScriptPlace::kCenter),
    EnumEntry::Of("OWNER", ScriptPlace::kOwner),
    EnumEntry::Of("SILUET", ScriptPlace::kSiluet),
    EnumEntry::Of("WORLD", ScriptPlace::kWorld),
    EnumEntry::Of("SUMMON", ScriptPlace::kSummon),
    EnumEntry::Of("ENEMY", ScriptPlace::kEnemy),
    EnumEntry::Of("ENEMY_EX", ScriptPlace::kEnemyEx),
    EnumEntry::Of("PARTY", ScriptPlace::kParty),
    EnumEntry::Of("ALL", ScriptPlace::kAll),
    EnumEntry::Of("ALL_EX", ScriptPlace::kAllEx),
}};

// Stock motion names, with the id bdMotionIdByName 0x82297C20 gives each.
inline constexpr std::array<EnumEntry, 92> kMotionEntries{{
    EnumEntry::Of("FD_AP01", 25u),
    EnumEntry::Of("FD_AP02", 26u),
    EnumEntry::Of("FD_LV01", 27u),
    EnumEntry::Of("FD_SN01", 29u),
    EnumEntry::Of("FD_AT01A", 31u),
    EnumEntry::Of("FD_AT02A", 34u),
    EnumEntry::Of("FD_AT02B", 35u),
    EnumEntry::Of("FD_AT02C", 36u),
    EnumEntry::Of("FD_SP01A", 39u),
    EnumEntry::Of("BT_AP01", 379u),
    EnumEntry::Of("BT_AP02", 380u),
    EnumEntry::Of("BT_DY01", 382u),
    EnumEntry::Of("BT_DD01", 383u),
    EnumEntry::Of("BT_DD02", 384u),
    EnumEntry::Of("BT_DD03", 385u),
    EnumEntry::Of("BT_ES01", 386u),
    EnumEntry::Of("BT_WT01", 387u),
    EnumEntry::Of("BT_WT02", 388u),
    EnumEntry::Of("BT_WT03", 389u),
    EnumEntry::Of("BT_GD01A", 390u),
    EnumEntry::Of("BT_GD01B", 391u),
    EnumEntry::Of("BT_GD01C", 392u),
    EnumEntry::Of("BT_AT01A", 393u),
    EnumEntry::Of("BT_AT01B", 394u),
    EnumEntry::Of("BT_AT01C", 395u),
    EnumEntry::Of("BT_AV01", 396u),
    EnumEntry::Of("BT_DM01", 397u),
    EnumEntry::Of("BT_DM02", 398u),
    EnumEntry::Of("BT_DM05", 401u),
    EnumEntry::Of("BT_PL01A", 403u),
    EnumEntry::Of("BT_PL01B", 404u),
    EnumEntry::Of("BT_PL01C", 405u),
    EnumEntry::Of("BT_MF01", 406u),
    EnumEntry::Of("BT_MB01", 407u),
    EnumEntry::Of("BT_RF01", 408u),
    EnumEntry::Of("BT_ST01A", 409u),
    EnumEntry::Of("BT_ST01B", 410u),
    EnumEntry::Of("BT_ST01C", 411u),
    EnumEntry::Of("BT_ST02A", 412u),
    EnumEntry::Of("BT_ST02B", 413u),
    EnumEntry::Of("BT_ST02C", 414u),
    EnumEntry::Of("BT_ST03A", 415u),
    EnumEntry::Of("BT_ST03B", 416u),
    EnumEntry::Of("BT_ST03C", 417u),
    EnumEntry::Of("BT_SK01A", 418u),
    EnumEntry::Of("BT_SK01B", 419u),
    EnumEntry::Of("BT_SK01C", 420u),
    EnumEntry::Of("BT_SK02A", 421u),
    EnumEntry::Of("BT_SK02B", 422u),
    EnumEntry::Of("BT_SK02C", 423u),
    EnumEntry::Of("BT_SK03A", 424u),
    EnumEntry::Of("BT_SK03B", 425u),
    EnumEntry::Of("BT_SK03C", 426u),
    EnumEntry::Of("BT_SK04A", 427u),
    EnumEntry::Of("BT_SK04B", 428u),
    EnumEntry::Of("BT_SK04C", 429u),
    EnumEntry::Of("BT_SK05A", 430u),
    EnumEntry::Of("BT_SK05B", 431u),
    EnumEntry::Of("BT_SK05C", 432u),
    EnumEntry::Of("BT_SK06A", 433u),
    EnumEntry::Of("BT_SK06B", 434u),
    EnumEntry::Of("BT_SK06C", 435u),
    EnumEntry::Of("BT_SK09B", 443u),
    EnumEntry::Of("BT_SK10B", 446u),
    EnumEntry::Of("BT_RA01B", 449u),
    EnumEntry::Of("BT_RA02B", 452u),
    EnumEntry::Of("BT_RA03B", 455u),
    EnumEntry::Of("BT_RA04B", 458u),
    EnumEntry::Of("BT_RA05B", 461u),
    EnumEntry::Of("BT_CA01", 463u),
    EnumEntry::Of("BT_CA02", 464u),
    EnumEntry::Of("BT_CA03", 465u),
    EnumEntry::Of("BT_CA04", 466u),
    EnumEntry::Of("BT_CA05", 467u),
    EnumEntry::Of("BT_MG01", 468u),
    EnumEntry::Of("BT_MG02", 469u),
    EnumEntry::Of("BT_MG03", 470u),
    EnumEntry::Of("BT_MG04", 471u),
    EnumEntry::Of("BT_MG05", 472u),
    EnumEntry::Of("BT_GS01A", 473u),
    EnumEntry::Of("BT_GS01B", 474u),
    EnumEntry::Of("BT_GS01C", 475u),
    EnumEntry::Of("BT_SL01", 476u),
    EnumEntry::Of("BT_IT01", 478u),
    EnumEntry::Of("BT_IT02", 479u),
    EnumEntry::Of("BT_RE01", 480u),
    EnumEntry::Of("BT_WI01", 481u),
    EnumEntry::Of("BT_CC01", 483u),
    EnumEntry::Of("BT_SM01A", 484u),
    EnumEntry::Of("BT_SM01B", 485u),
    EnumEntry::Of("BT_SM01C", 486u),
    EnumEntry::Of("BT_CB01A", 487u),
}};

// The words of the hit table at 0x8206FF08.
inline constexpr std::array<EnumEntry, 6> kScriptHitEntries{{
    EnumEntry::Of("NONE", 0u),
    EnumEntry::Of("LEFT", 1u),
    EnumEntry::Of("RIGHT", 2u),
    EnumEntry::Of("FRONT", 3u),
    EnumEntry::Of("BACK", 4u),
    EnumEntry::Of("RANDOM", 5u),
}};

// The words of the quake table at 0x8206FDC0.
inline constexpr std::array<EnumEntry, 5> kScriptQuakeEntries{{
    EnumEntry::Of("NONE", 0u),
    EnumEntry::Of("FIX", 1u),
    EnumEntry::Of("RANDOM", 2u),
    EnumEntry::Of("FIX_AIM", 3u),
    EnumEntry::Of("RANDOM_AIM", 4u),
}};

// The words of the posteffect table at 0x8206FF98.
inline constexpr std::array<EnumEntry, 4> kScriptPostEffectEntries{{
    EnumEntry::Of("FISH_EYE", 0u),
    EnumEntry::Of("DISCOLOR", 1u),
    EnumEntry::Of("NOISE", 2u),
    EnumEntry::Of("REVERSE", 3u),
}};

// The face table at 0x82779220, which 0x82739888 fills, with its ids.
inline constexpr std::array<EnumEntry, 100> kFaceEntries{{
    EnumEntry::Of("FACE_NORMAL", 1u),
    EnumEntry::Of("FACE_NORMAL_IN", 2u),
    EnumEntry::Of("FACE_BLINK", 3u),
    EnumEntry::Of("FACE_CLOSE", 4u),
    EnumEntry::Of("FACE_CLOSE_IN", 5u),
    EnumEntry::Of("FACE_NM_CLOSE", 6u),
    EnumEntry::Of("FACE_NM_CLOSE_IN", 7u),
    EnumEntry::Of("FACE_NM_CLOSE_OUT", 8u),
    EnumEntry::Of("FACE_KI", 9u),
    EnumEntry::Of("FACE_KI_IN", 10u),
    EnumEntry::Of("FACE_KI_BLINK", 11u),
    EnumEntry::Of("FACE_KI_CLOSE", 12u),
    EnumEntry::Of("FACE_KI_CLOSE_IN", 13u),
    EnumEntry::Of("FACE_DO", 14u),
    EnumEntry::Of("FACE_DO_IN", 15u),
    EnumEntry::Of("FACE_DO_OUT", 16u),
    EnumEntry::Of("FACE_DO_BLINK", 17u),
    EnumEntry::Of("FACE_DO_CLOSE", 18u),
    EnumEntry::Of("FACE_DO_CLOSE_IN", 19u),
    EnumEntry::Of("FACE_DO_CLOSE_OUT", 20u),
    EnumEntry::Of("FACE_DO_REV", 21u),
    EnumEntry::Of("FACE_DO_REV_IN", 22u),
    EnumEntry::Of("FACE_DO_REV_BLINK", 23u),
    EnumEntry::Of("FACE_DO_REV_CLOSE", 24u),
    EnumEntry::Of("FACE_DO_REV_CLOSE_IN", 25u),
    EnumEntry::Of("FACE_DO_REV_CLOSE_OUT", 26u),
    EnumEntry::Of("FACE_NK", 27u),
    EnumEntry::Of("FACE_NK_IN", 28u),
    EnumEntry::Of("FACE_NK_BLINK", 29u),
    EnumEntry::Of("FACE_NK_CLOSE", 30u),
    EnumEntry::Of("FACE_NK_CLOSE_IN", 31u),
    EnumEntry::Of("FACE_NK_CLOSE_OUT", 32u),
    EnumEntry::Of("FACE_KO", 33u),
    EnumEntry::Of("FACE_KO_IN", 34u),
    EnumEntry::Of("FACE_KO_BLINK", 35u),
    EnumEntry::Of("FACE_KO_CLOSE", 36u),
    EnumEntry::Of("FACE_KO_CLOSE_IN", 37u),
    EnumEntry::Of("FACE_AI", 38u),
    EnumEntry::Of("FACE_AI_IN", 39u),
    EnumEntry::Of("FACE_AI_BLINK", 40u),
    EnumEntry::Of("FACE_AI_CLOSE", 41u),
    EnumEntry::Of("FACE_AI_CLOSE_IN", 42u),
    EnumEntry::Of("FACE_AI_CLOSE_OUT", 43u),
    EnumEntry::Of("FACE_RA", 44u),
    EnumEntry::Of("FACE_RA_IN", 45u),
    EnumEntry::Of("FACE_RA_BLINK", 46u),
    EnumEntry::Of("FACE_RA_CLOSE", 47u),
    EnumEntry::Of("FACE_RA_CLOSE_IN", 48u),
    EnumEntry::Of("FACE_SP", 49u),
    EnumEntry::Of("FACE_SP_IN", 50u),
    EnumEntry::Of("FACE_SP_BLINK", 51u),
    EnumEntry::Of("FACE_SP_CLOSE", 52u),
    EnumEntry::Of("FACE_SP_CLOSE_IN", 53u),
    EnumEntry::Of("FACE_OD", 54u),
    EnumEntry::Of("FACE_OD_IN", 55u),
    EnumEntry::Of("FACE_OD_BLINK", 56u),
    EnumEntry::Of("FACE_OD_CLOSE", 57u),
    EnumEntry::Of("FACE_OD_CLOSE_IN", 58u),
    EnumEntry::Of("FACE_OD_CLOSE_OUT", 59u),
    EnumEntry::Of("FACE_KU_CLOSE", 60u),
    EnumEntry::Of("FACE_KU_CLOSE_IN", 61u),
    EnumEntry::Of("FACE_KU_CLOSE_OUT", 62u),
    EnumEntry::Of("FACE_KU_REV_CLOSE", 63u),
    EnumEntry::Of("FACE_KU_REV_CLOSE_IN", 64u),
    EnumEntry::Of("FACE_KU_REV_CLOSE_OUT", 65u),
    EnumEntry::Of("FACE_AK_CLOSE", 66u),
    EnumEntry::Of("FACE_AK_CLOSE_IN", 67u),
    EnumEntry::Of("FACE_AK_CLOSE_OUT", 68u),
    EnumEntry::Of("FACE_SL_BLINK", 69u),
    EnumEntry::Of("FACE_SL_CLOSE", 70u),
    EnumEntry::Of("FACE_SL_CLOSE_IN", 71u),
    EnumEntry::Of("FACE_SL_CLOSE_OUT", 72u),
    EnumEntry::Of("FACE_SD_BLINK", 73u),
    EnumEntry::Of("FACE_SD_CLOSE", 74u),
    EnumEntry::Of("FACE_SD_CLOSE_IN", 75u),
    EnumEntry::Of("FACE_SD_CLOSE_OUT", 76u),
    EnumEntry::Of("FACE_SD_REV_BLINK", 77u),
    EnumEntry::Of("FACE_SD_REV_CLOSE", 78u),
    EnumEntry::Of("FACE_SD_REV_CLOSE_IN", 79u),
    EnumEntry::Of("FACE_SD_REV_CLOSE_OUT", 80u),
    EnumEntry::Of("FACE_SA_BLINK", 81u),
    EnumEntry::Of("FACE_SA_CLOSE", 82u),
    EnumEntry::Of("FACE_SA_CLOSE_IN", 83u),
    EnumEntry::Of("FACE_SA_CLOSE_OUT", 84u),
    EnumEntry::Of("FACE_SK_BLINK", 85u),
    EnumEntry::Of("FACE_SK_CLOSE", 86u),
    EnumEntry::Of("FACE_SK_CLOSE_IN", 87u),
    EnumEntry::Of("FACE_SK_CLOSE_OUT", 88u),
    EnumEntry::Of("FACE_TA", 89u),
    EnumEntry::Of("FACE_TB", 90u),
    EnumEntry::Of("TEST001", 91u),
    EnumEntry::Of("TEST002", 92u),
    EnumEntry::Of("TEST003", 93u),
    EnumEntry::Of("TEST004", 94u),
    EnumEntry::Of("TEST005", 95u),
    EnumEntry::Of("TEST006", 96u),
    EnumEntry::Of("TEST007", 97u),
    EnumEntry::Of("TEST008", 98u),
    EnumEntry::Of("TEST009", 99u),
    EnumEntry::Of("TEST010", 100u),
}};

// Stock camera names, records of the battle camera files BTL_XSCA reads.
inline constexpr std::array<EnumEntry, 275> kScriptCameraEntries{{
    EnumEntry::Of("BCM01_BT_SK02A", 0u),
    EnumEntry::Of("BCM02_BT_SK01A", 1u),
    EnumEntry::Of("BCM02_BT_SK03A", 2u),
    EnumEntry::Of("BCM02_BT_SK04A", 3u),
    EnumEntry::Of("BCM02_BT_SK05A", 4u),
    EnumEntry::Of("BCM02_BT_SK06A", 5u),
    EnumEntry::Of("BCM02_BT_SK07A", 6u),
    EnumEntry::Of("BCM04_BT_SK01A", 7u),
    EnumEntry::Of("BCM04_BT_SK02A", 8u),
    EnumEntry::Of("BCM04_BT_SK03A", 9u),
    EnumEntry::Of("BCM04_BT_SK04A", 10u),
    EnumEntry::Of("BCM04_BT_SK05A", 11u),
    EnumEntry::Of("BCM04_BT_SK06A", 12u),
    EnumEntry::Of("BCM05_BT_SK01A", 13u),
    EnumEntry::Of("BCM05_BT_SK02A", 14u),
    EnumEntry::Of("BCM06_BT_SK01A", 15u),
    EnumEntry::Of("BCM06_BT_SK05A", 16u),
    EnumEntry::Of("BCM07_BT_SK01A", 17u),
    EnumEntry::Of("BCM07_BT_SK02A", 18u),
    EnumEntry::Of("BCM07_BT_SK06A", 19u),
    EnumEntry::Of("BCM08_BT_SK01A", 20u),
    EnumEntry::Of("BCM08_BT_SK04A", 21u),
    EnumEntry::Of("BCM08_BT_SK05A", 22u),
    EnumEntry::Of("BCM08_BT_SK06A", 23u),
    EnumEntry::Of("BCM09_BT_SK01A", 24u),
    EnumEntry::Of("BCM09_BT_SK02A", 25u),
    EnumEntry::Of("BCM09_BT_SK05A", 26u),
    EnumEntry::Of("BCM09_BT_SK06A", 27u),
    EnumEntry::Of("BCM10_BT_SK02A", 28u),
    EnumEntry::Of("BCM10_BT_SK03A", 29u),
    EnumEntry::Of("BCM10_BT_SK04A", 30u),
    EnumEntry::Of("BCM10_BT_SK05A", 31u),
    EnumEntry::Of("BCM10_BT_SK06A", 32u),
    EnumEntry::Of("BCM15_BT_SK01A", 33u),
    EnumEntry::Of("BCM15_BT_SK02A", 34u),
    EnumEntry::Of("BCM15_BT_SK04A", 35u),
    EnumEntry::Of("BCM17_BT_SK01A", 36u),
    EnumEntry::Of("BCM17_BT_SK02A", 37u),
    EnumEntry::Of("BCM17_BT_SK03A", 38u),
    EnumEntry::Of("BCM17_BT_SK04A", 39u),
    EnumEntry::Of("BCM19_BT_SK01A", 40u),
    EnumEntry::Of("BCM19_BT_SK03A", 41u),
    EnumEntry::Of("BCM19_BT_SK04A", 42u),
    EnumEntry::Of("BCM21_BT_SK01A", 43u),
    EnumEntry::Of("BCM21_BT_SK02A", 44u),
    EnumEntry::Of("BCM21_BT_SK03A", 45u),
    EnumEntry::Of("BCM21_BT_SK04A", 46u),
    EnumEntry::Of("BCM21_BT_SK06A", 47u),
    EnumEntry::Of("BCM23_BT_SK01A", 48u),
    EnumEntry::Of("BCM23_BT_SK02A", 49u),
    EnumEntry::Of("BCM23_BT_SK03A", 50u),
    EnumEntry::Of("BCM24_BT_SK01A", 51u),
    EnumEntry::Of("BCM24_BT_SK02A", 52u),
    EnumEntry::Of("BCM24_BT_SK03A", 53u),
    EnumEntry::Of("BCM24_BT_SK05A", 54u),
    EnumEntry::Of("BCM24_BT_SK06A", 55u),
    EnumEntry::Of("BCM25_BT_SK01A", 56u),
    EnumEntry::Of("BCM25_BT_SK02A", 57u),
    EnumEntry::Of("BCM25_BT_SK03A", 58u),
    EnumEntry::Of("BCM25_BT_SK04A", 59u),
    EnumEntry::Of("BCM26_BT_SK01A", 60u),
    EnumEntry::Of("BCM26_BT_SK03A", 61u),
    EnumEntry::Of("BCM26_BT_SK05A", 62u),
    EnumEntry::Of("BCM27_BT_SK01A", 63u),
    EnumEntry::Of("BCM27_BT_SK03A", 64u),
    EnumEntry::Of("BCM28_BT_SK01A", 65u),
    EnumEntry::Of("BCM28_BT_SK02A", 66u),
    EnumEntry::Of("BCM28_BT_SK03A", 67u),
    EnumEntry::Of("BCM29_BT_SK01A", 68u),
    EnumEntry::Of("BCM29_BT_SK02A", 69u),
    EnumEntry::Of("BCM29_BT_SK03A", 70u),
    EnumEntry::Of("BCM29_BT_SK04A", 71u),
    EnumEntry::Of("BCM29_BT_SK05A", 72u),
    EnumEntry::Of("BCM30_BT_SK01A", 73u),
    EnumEntry::Of("BCM30_BT_SK02A", 74u),
    EnumEntry::Of("BCM30_BT_SK03A", 75u),
    EnumEntry::Of("BCM31_BT_SK05A", 76u),
    EnumEntry::Of("BCM32_BT_SK01A", 77u),
    EnumEntry::Of("BCM32_BT_SK02A", 78u),
    EnumEntry::Of("BCM32_BT_SK04A", 79u),
    EnumEntry::Of("BCM32_BT_SK06A", 80u),
    EnumEntry::Of("BCM33_BT_SK05A", 81u),
    EnumEntry::Of("BCM34_BT_SK02A", 82u),
    EnumEntry::Of("BCM34_BT_SK03A", 83u),
    EnumEntry::Of("BCM35_BT_SK01A", 84u),
    EnumEntry::Of("BCM35_BT_SK02A", 85u),
    EnumEntry::Of("BCM35_BT_SK03A", 86u),
    EnumEntry::Of("BCM35_BT_SK04A", 87u),
    EnumEntry::Of("BCM36_BT_SK01A", 88u),
    EnumEntry::Of("BCM36_BT_SK02A", 89u),
    EnumEntry::Of("BCM36_BT_SK03A", 90u),
    EnumEntry::Of("BCM36_BT_SK04A", 91u),
    EnumEntry::Of("BCM36_BT_SK05A", 92u),
    EnumEntry::Of("BCM38_BT_SK01A", 93u),
    EnumEntry::Of("BCM38_BT_SK02A", 94u),
    EnumEntry::Of("BCM38_BT_SK05A", 95u),
    EnumEntry::Of("BCM38_BT_SK08A", 96u),
    EnumEntry::Of("BCM39_BT_SK01A", 97u),
    EnumEntry::Of("BCM39_BT_SK02A", 98u),
    EnumEntry::Of("BCM39_BT_SK03A", 99u),
    EnumEntry::Of("BCM39_BT_SK05A", 100u),
    EnumEntry::Of("BCM41_BT_SK01A", 101u),
    EnumEntry::Of("BCM41_BT_SK02A", 102u),
    EnumEntry::Of("BCM41_BT_SK04A", 103u),
    EnumEntry::Of("BCM41_BT_SK06A", 104u),
    EnumEntry::Of("BCM47_BT_SK01A", 105u),
    EnumEntry::Of("BCM47_BT_SK05A", 106u),
    EnumEntry::Of("BCM48_BT_SK01A", 107u),
    EnumEntry::Of("BCM48_BT_SK02A", 108u),
    EnumEntry::Of("BCM49_BT_SK01A", 109u),
    EnumEntry::Of("BCM49_BT_SK02A", 110u),
    EnumEntry::Of("BCM49_BT_SK03A", 111u),
    EnumEntry::Of("BCM49_BT_SK04A", 112u),
    EnumEntry::Of("BCM49_BT_SK05A", 113u),
    EnumEntry::Of("BCM49_BT_SK07A", 114u),
    EnumEntry::Of("BCM49_BT_SK08A", 115u),
    EnumEntry::Of("BCM49_BT_SK09A", 116u),
    EnumEntry::Of("BCM56_BT_SK02A", 117u),
    EnumEntry::Of("BCM56_BT_SK05A", 118u),
    EnumEntry::Of("ECM000_SK01_L", 119u),
    EnumEntry::Of("ECM000_SK01_M", 120u),
    EnumEntry::Of("ECM000_SK01_S", 121u),
    EnumEntry::Of("ECM000_SK02_L", 122u),
    EnumEntry::Of("ECM000_SK02_M", 123u),
    EnumEntry::Of("ECM000_SK03_L", 124u),
    EnumEntry::Of("ECM000_SK03_M", 125u),
    EnumEntry::Of("ECM000_SK03_S", 126u),
    EnumEntry::Of("ECM000_SK04_M", 127u),
    EnumEntry::Of("ECM000_SK04_S", 128u),
    EnumEntry::Of("ECM000_SK05_M", 129u),
    EnumEntry::Of("ECM000_SK05_S", 130u),
    EnumEntry::Of("ECM000_SK06_L", 131u),
    EnumEntry::Of("ECM000_SK06_M", 132u),
    EnumEntry::Of("ECM000_SK08_L", 133u),
    EnumEntry::Of("ECM000_SK09_L", 134u),
    EnumEntry::Of("ECM000_SK09_M", 135u),
    EnumEntry::Of("ECM000_SK09_S", 136u),
    EnumEntry::Of("ECM000_SK10_L", 137u),
    EnumEntry::Of("ECM000_SK10_M", 138u),
    EnumEntry::Of("ECM000_SK10_S", 139u),
    EnumEntry::Of("ECM000_SK11_S", 140u),
    EnumEntry::Of("ECM000_SK12_L", 141u),
    EnumEntry::Of("ECM000_SK13_L", 142u),
    EnumEntry::Of("ECM000_SK13_M", 143u),
    EnumEntry::Of("ECM000_SK14_L", 144u),
    EnumEntry::Of("ECM000_SK14_M", 145u),
    EnumEntry::Of("ECM000_SK14_S", 146u),
    EnumEntry::Of("ECM000_SK15_L", 147u),
    EnumEntry::Of("ECM000_SK15_M", 148u),
    EnumEntry::Of("ECM000_SK16_L", 149u),
    EnumEntry::Of("ECMDD_045_L", 150u),
    EnumEntry::Of("EM_BT_BS01_SK01", 151u),
    EnumEntry::Of("EM_BT_BS07_DD01", 152u),
    EnumEntry::Of("EM_BT_BS08_DD01", 153u),
    EnumEntry::Of("EM_BT_BS09_DD01", 154u),
    EnumEntry::Of("EM_BT_BS10_DD01", 155u),
    EnumEntry::Of("EM_BT_BS15_DD01", 156u),
    EnumEntry::Of("EM_BT_BS17_DD01", 157u),
    EnumEntry::Of("EM_BT_BS19_DD01", 158u),
    EnumEntry::Of("EM_BT_BS21_DD01", 159u),
    EnumEntry::Of("EM_BT_BS24_DD01", 160u),
    EnumEntry::Of("EM_BT_BS25_DD01", 161u),
    EnumEntry::Of("EM_BT_BS26_DD01", 162u),
    EnumEntry::Of("EM_BT_BS28_DD01", 163u),
    EnumEntry::Of("EM_BT_BS29_DD01", 164u),
    EnumEntry::Of("EM_BT_BS30_DD01", 165u),
    EnumEntry::Of("EM_BT_BS34_DD01", 166u),
    EnumEntry::Of("EM_BT_BS35_DD01", 167u),
    EnumEntry::Of("EM_BT_BS36_DD01", 168u),
    EnumEntry::Of("EM_BT_BS38_DD01", 169u),
    EnumEntry::Of("EM_BT_BS39_DD01", 170u),
    EnumEntry::Of("EM_BT_BS41_DD01", 171u),
    EnumEntry::Of("EM_BT_BS47_DD01", 172u),
    EnumEntry::Of("PCM00_GD", 173u),
    EnumEntry::Of("PCM01_BT_CA01", 174u),
    EnumEntry::Of("PCM01_BT_CA02", 175u),
    EnumEntry::Of("PCM01_BT_CA03", 176u),
    EnumEntry::Of("PCM01_BT_CA04", 177u),
    EnumEntry::Of("PCM01_BT_CA05", 178u),
    EnumEntry::Of("PCM01_BT_MG01", 179u),
    EnumEntry::Of("PCM01_BT_MG02", 180u),
    EnumEntry::Of("PCM01_BT_MG03", 181u),
    EnumEntry::Of("PCM01_BT_MG04", 182u),
    EnumEntry::Of("PCM01_BT_MG05", 183u),
    EnumEntry::Of("PCM01_BT_RA01", 184u),
    EnumEntry::Of("PCM01_BT_RA02", 185u),
    EnumEntry::Of("PCM01_BT_RA03", 186u),
    EnumEntry::Of("PCM01_BT_RA04", 187u),
    EnumEntry::Of("PCM01_BT_RA05", 188u),
    EnumEntry::Of("PCM01_BT_SK01", 189u),
    EnumEntry::Of("PCM01_BT_SK02", 190u),
    EnumEntry::Of("PCM01_BT_SK03", 191u),
    EnumEntry::Of("PCM01_BT_SK04", 192u),
    EnumEntry::Of("PCM01_BT_SL01", 193u),
    EnumEntry::Of("PCM01_BT_SM01", 194u),
    EnumEntry::Of("PCM02_BT_CA01", 195u),
    EnumEntry::Of("PCM02_BT_CA02", 196u),
    EnumEntry::Of("PCM02_BT_CA03", 197u),
    EnumEntry::Of("PCM02_BT_CA04", 198u),
    EnumEntry::Of("PCM02_BT_MG01", 199u),
    EnumEntry::Of("PCM02_BT_MG02", 200u),
    EnumEntry::Of("PCM02_BT_MG03", 201u),
    EnumEntry::Of("PCM02_BT_MG04", 202u),
    EnumEntry::Of("PCM02_BT_MG05", 203u),
    EnumEntry::Of("PCM02_BT_RA01", 204u),
    EnumEntry::Of("PCM02_BT_RA02", 205u),
    EnumEntry::Of("PCM02_BT_RA03", 206u),
    EnumEntry::Of("PCM02_BT_RA04", 207u),
    EnumEntry::Of("PCM02_BT_RA05", 208u),
    EnumEntry::Of("PCM02_BT_SK01", 209u),
    EnumEntry::Of("PCM02_BT_SK02", 210u),
    EnumEntry::Of("PCM02_BT_SK03", 211u),
    EnumEntry::Of("PCM02_BT_SK04", 212u),
    EnumEntry::Of("PCM02_BT_SM01", 213u),
    EnumEntry::Of("PCM03_BT_CA01", 214u),
    EnumEntry::Of("PCM03_BT_CA02", 215u),
    EnumEntry::Of("PCM03_BT_CA03", 216u),
    EnumEntry::Of("PCM03_BT_CA04", 217u),
    EnumEntry::Of("PCM03_BT_CA05", 218u),
    EnumEntry::Of("PCM03_BT_MG01", 219u),
    EnumEntry::Of("PCM03_BT_MG02", 220u),
    EnumEntry::Of("PCM03_BT_MG03", 221u),
    EnumEntry::Of("PCM03_BT_MG04", 222u),
    EnumEntry::Of("PCM03_BT_MG05", 223u),
    EnumEntry::Of("PCM03_BT_RA01", 224u),
    EnumEntry::Of("PCM03_BT_RA02", 225u),
    EnumEntry::Of("PCM03_BT_RA03", 226u),
    EnumEntry::Of("PCM03_BT_RA04", 227u),
    EnumEntry::Of("PCM03_BT_RA05", 228u),
    EnumEntry::Of("PCM03_BT_SK01", 229u),
    EnumEntry::Of("PCM03_BT_SK02", 230u),
    EnumEntry::Of("PCM03_BT_SK03", 231u),
    EnumEntry::Of("PCM03_BT_SK04", 232u),
    EnumEntry::Of("PCM03_BT_SM01", 233u),
    EnumEntry::Of("PCM04_BT_CA01", 234u),
    EnumEntry::Of("PCM04_BT_CA02", 235u),
    EnumEntry::Of("PCM04_BT_CA03", 236u),
    EnumEntry::Of("PCM04_BT_CA04", 237u),
    EnumEntry::Of("PCM04_BT_CA05", 238u),
    EnumEntry::Of("PCM04_BT_MG02", 239u),
    EnumEntry::Of("PCM04_BT_MG03", 240u),
    EnumEntry::Of("PCM04_BT_MG04", 241u),
    EnumEntry::Of("PCM04_BT_MG05", 242u),
    EnumEntry::Of("PCM04_BT_RA01", 243u),
    EnumEntry::Of("PCM04_BT_RA02", 244u),
    EnumEntry::Of("PCM04_BT_RA03", 245u),
    EnumEntry::Of("PCM04_BT_RA04", 246u),
    EnumEntry::Of("PCM04_BT_RA05", 247u),
    EnumEntry::Of("PCM04_BT_SK01", 248u),
    EnumEntry::Of("PCM04_BT_SK02", 249u),
    EnumEntry::Of("PCM04_BT_SK03", 250u),
    EnumEntry::Of("PCM04_BT_SK04", 251u),
    EnumEntry::Of("PCM04_BT_SM01", 252u),
    EnumEntry::Of("PCM05_BT_CA01", 253u),
    EnumEntry::Of("PCM05_BT_CA02", 254u),
    EnumEntry::Of("PCM05_BT_CA03", 255u),
    EnumEntry::Of("PCM05_BT_CA04", 256u),
    EnumEntry::Of("PCM05_BT_CA05", 257u),
    EnumEntry::Of("PCM05_BT_MG01", 258u),
    EnumEntry::Of("PCM05_BT_MG02", 259u),
    EnumEntry::Of("PCM05_BT_MG03", 260u),
    EnumEntry::Of("PCM05_BT_MG04", 261u),
    EnumEntry::Of("PCM05_BT_MG05", 262u),
    EnumEntry::Of("PCM05_BT_RA01", 263u),
    EnumEntry::Of("PCM05_BT_RA02", 264u),
    EnumEntry::Of("PCM05_BT_RA03", 265u),
    EnumEntry::Of("PCM05_BT_RA04", 266u),
    EnumEntry::Of("PCM05_BT_RA05", 267u),
    EnumEntry::Of("PCM05_BT_SK01", 268u),
    EnumEntry::Of("PCM05_BT_SK02", 269u),
    EnumEntry::Of("PCM05_BT_SK03", 270u),
    EnumEntry::Of("PCM05_BT_SK04", 271u),
    EnumEntry::Of("PCM05_BT_SM01", 272u),
    EnumEntry::Of("PCM_BT_MG03_C", 273u),
    EnumEntry::Of("PCM_BT_SK02_C", 274u),
}};

// Stock model node names, which SET_EXTEND hashes through 0x8227D960.
inline constexpr std::array<EnumEntry, 6> kScriptNodeEntries{{
    EnumEntry::Of("spine0", 0u),
    EnumEntry::Of("spine1", 1u),
    EnumEntry::Of("spine2", 2u),
    EnumEntry::Of("spine3", 3u),
    EnumEntry::Of("spine4", 4u),
    EnumEntry::Of("spine5", 5u),
}};

// Stock vibration names, which vibration_dat.xml holds.
inline constexpr std::array<EnumEntry, 37> kScriptVibrationEntries{{
    EnumEntry::Of("vv_ji01_01", 0u),
    EnumEntry::Of("vv_ji01_02", 1u),
    EnumEntry::Of("vv_ji01_03", 2u),
    EnumEntry::Of("vv_ji01_04", 3u),
    EnumEntry::Of("vv_ji01_05", 4u),
    EnumEntry::Of("vv_ji01_06", 5u),
    EnumEntry::Of("vv_ji01_07", 6u),
    EnumEntry::Of("vv_ji01_08", 7u),
    EnumEntry::Of("vv_ji02_01", 8u),
    EnumEntry::Of("vv_ji02_02", 9u),
    EnumEntry::Of("vv_ji02_03", 10u),
    EnumEntry::Of("vv_ji02_04", 11u),
    EnumEntry::Of("vv_ji02_05", 12u),
    EnumEntry::Of("vv_ji02_06", 13u),
    EnumEntry::Of("vv_ji02_07", 14u),
    EnumEntry::Of("vv_ji02_08", 15u),
    EnumEntry::Of("vv_ji03_01", 16u),
    EnumEntry::Of("vv_ji03_02", 17u),
    EnumEntry::Of("vv_ji03_03", 18u),
    EnumEntry::Of("vv_ji03_04", 19u),
    EnumEntry::Of("vv_ji03_05", 20u),
    EnumEntry::Of("vv_ji03_06", 21u),
    EnumEntry::Of("vv_ji03_07", 22u),
    EnumEntry::Of("vv_ji04_01", 23u),
    EnumEntry::Of("vv_ji04_02", 24u),
    EnumEntry::Of("vv_ji04_03", 25u),
    EnumEntry::Of("vv_ji04_04", 26u),
    EnumEntry::Of("vv_ji04_05", 27u),
    EnumEntry::Of("vv_ji04_06", 28u),
    EnumEntry::Of("vv_ji05_01", 29u),
    EnumEntry::Of("vv_ji05_02", 30u),
    EnumEntry::Of("vv_ji05_03", 31u),
    EnumEntry::Of("vv_ji05_04", 32u),
    EnumEntry::Of("vv_ji05_05", 33u),
    EnumEntry::Of("vv_ji05_06", 34u),
    EnumEntry::Of("vv_ji05_07", 35u),
    EnumEntry::Of("vv_ji05_08", 36u),
}};

// The file types of the system and shadow class rows have no word.
inline constexpr std::array<u32, 2> kCommandNumbers{3, 4};
inline constexpr std::array<u32, 1> kTargetSideNumbers{0};
inline constexpr std::array<u32, 2> kTargetShapeNumbers{2, 3};

inline constexpr EnumSet kAttributeSet{"attribute", kAttributeEntries, true};
inline constexpr EnumSet kCommandSet{"command", kCommandEntries};
inline constexpr EnumSet kUsableSet{"usable", kUsableEntries, true};
inline constexpr EnumSet kTargetSideSet{"target_side", kTargetSideEntries};
inline constexpr EnumSet kTargetShapeSet{"target_shape", kTargetShapeEntries};
inline constexpr EnumSet kReachSet{"reach", kReachEntries};
inline constexpr EnumSet kEffectStatusSet{"effect_status", kEffectStatusEntries};
inline constexpr EnumSet kEffectStateSet{"effect_state", kEffectStateEntries};
inline constexpr EnumSet kEffectTypeSet{"effect_type", kEffectTypeEntries};
inline constexpr EnumSet kEffectModeSet{"effect_mode", kEffectModeEntries};
inline constexpr EnumSet kBattleFlagSet{"battle_flag", kBattleFlagEntries};
inline constexpr EnumSet kRemovesSet{"removes", kRemovesEntries};
inline constexpr EnumSet kSwapSet{"swap", kSwapEntries};
inline constexpr EnumSet kRemovalSet{"removal", kRemovalEntries};
inline constexpr EnumSet kRowSet{"row", kRowEntries};
inline constexpr EnumSet kCounterSet{"counter", kCounterEntries};
inline constexpr EnumSet kRaceSet{"race", kRaceEntries};
inline constexpr EnumSet kAttackKindSet{"attack_kind", kAttackKindEntries};
inline constexpr EnumSet kAreaModeSet{"area_mode", kAreaModeEntries};
inline constexpr EnumSet kSkillFlagSet{"skill_flag", kSkillFlagEntries, true};
inline constexpr EnumSet kScriptLabelSet{"script_label", kScriptLabelEntries};
inline constexpr EnumSet kScriptCommandSet{"script_command",
                                           kScriptCommandEntries};
inline constexpr EnumSet kScriptPlaceSet{"script_place", kScriptPlaceEntries};
inline constexpr EnumSet kMotionSet{"motion", kMotionEntries};
inline constexpr EnumSet kScriptHitSet{"script_hit", kScriptHitEntries};
inline constexpr EnumSet kScriptQuakeSet{"script_quake", kScriptQuakeEntries};
inline constexpr EnumSet kScriptPostEffectSet{"script_posteffect",
                                              kScriptPostEffectEntries};
inline constexpr EnumSet kFaceSet{"face", kFaceEntries};
inline constexpr EnumSet kScriptCameraSet{"script_camera",
                                          kScriptCameraEntries};
inline constexpr EnumSet kScriptNodeSet{"script_node", kScriptNodeEntries};
inline constexpr EnumSet kScriptVibrationSet{"script_vibration",
                                             kScriptVibrationEntries};
extern const EnumSet kEnemySet;
extern const EnumSet kItemSet;

// The values are bdItmConvLoad's index of the itm_conv.csv category name.
enum class ItemCategory : u32 {
  kCure = 0,
  kAttack = 1,
  kSupport = 2,
  kGrow = 3,
  kMagicbook = 4,
  kEquip = 5,
  kImportant = 6,
};

inline constexpr std::array<EnumEntry, 7> kItemCategoryEntries{{
    EnumEntry::Of("cure", ItemCategory::kCure),
    EnumEntry::Of("attack", ItemCategory::kAttack),
    EnumEntry::Of("support", ItemCategory::kSupport),
    EnumEntry::Of("grow", ItemCategory::kGrow),
    EnumEntry::Of("magicbook", ItemCategory::kMagicbook),
    EnumEntry::Of("equip", ItemCategory::kEquip),
    EnumEntry::Of("important", ItemCategory::kImportant),
}};

inline constexpr EnumSet kItemCategorySet{"item_category",
                                          kItemCategoryEntries};

inline constexpr u32 kPhenomeNameCap = 128;
inline constexpr u32 kPhenomeRecordCap = 1024;
inline constexpr u32 kPhenomeDescCap = 256;

struct ITEM__TABLE {
  /* 0x00 */ PHENOME__TABLE phenome;
  /* 0x40 */ be_i32 price;
  /* 0x44 */ be_i32 icon;
  /* 0x48 */ u8 _pad48[0x4C - 0x48];
  /* 0x4C */ be_u32 classMask;
};
static_assert(offsetof(ITEM__TABLE, phenome) == 0x00);
static_assert(offsetof(ITEM__TABLE, price) == 0x40);
static_assert(offsetof(ITEM__TABLE, icon) == 0x44);
static_assert(offsetof(ITEM__TABLE, classMask) == 0x4C);
REX_STATIC_ASSERT_SIZE(ITEM__TABLE, 0x50);

inline constexpr std::array<MirrorField, 14> kItemTableFields{{
    {"flags", offsetof(PHENOME__TABLE, flags), MirrorKind::kU32},
    {"name", offsetof(PHENOME__TABLE, name), MirrorKind::kTextPtr16, 1,
     kPhenomeNameCap},
    {"record", offsetof(PHENOME__TABLE, record), MirrorKind::kTextPtr16, 1,
     kPhenomeRecordCap},
    {"description", offsetof(PHENOME__TABLE, desc), MirrorKind::kTextPtr16, 1,
     kPhenomeDescCap},
    {"id", offsetof(PHENOME__TABLE, id), MirrorKind::kU32},
    {"engine_type", offsetof(PHENOME__TABLE, engineType), MirrorKind::kI32},
    {"subtype", offsetof(PHENOME__TABLE, subtype), MirrorKind::kI32},
    {.lua = "target_shape", .offset = offsetof(PHENOME__TABLE, targetShape),
     .kind = MirrorKind::kI32, .set = &kTargetShapeSet},
    {.lua = "reach", .offset = offsetof(PHENOME__TABLE, reach),
     .kind = MirrorKind::kI32, .set = &kReachSet},
    {.lua = "target_side", .offset = offsetof(PHENOME__TABLE, targetSide),
     .kind = MirrorKind::kI32, .set = &kTargetSideSet},
    {.lua = "usable", .offset = offsetof(PHENOME__TABLE, usable),
     .kind = MirrorKind::kI32, .set = &kUsableSet},
    {"price", offsetof(ITEM__TABLE, price), MirrorKind::kI32},
    {"icon", offsetof(ITEM__TABLE, icon), MirrorKind::kI32},
    {"class_mask", offsetof(ITEM__TABLE, classMask), MirrorKind::kU32},
}};
inline constexpr MirrorType kItemTableType{"item", sizeof(ITEM__TABLE),
                                           kItemTableFields};

struct SKILL__TABLE {
  /* 0x00 */ PHENOME__TABLE phenome;
  /* 0x40 */ be_i32 chargeTime;
  /* 0x44 */ be_i32 mp;
  /* 0x48 */ u8 _pad48[0x4C - 0x48];
  /* 0x4C */ be_i32 charge;
  /* 0x50 */ u8 _pad50[0x54 - 0x50];
  /* 0x54 */ be_i32 chargeArea;
  /* 0x58 */ u8 _pad58[0x5C - 0x58];
  /* 0x5C */ be_i32 areaMode;
  /* 0x60 */ u8 _pad60[0x64 - 0x60];
};
static_assert(offsetof(SKILL__TABLE, phenome) == 0x00);
static_assert(offsetof(SKILL__TABLE, chargeTime) == 0x40);
static_assert(offsetof(SKILL__TABLE, mp) == 0x44);
static_assert(offsetof(SKILL__TABLE, charge) == 0x4C);
static_assert(offsetof(SKILL__TABLE, chargeArea) == 0x54);
static_assert(offsetof(SKILL__TABLE, areaMode) == 0x5C);
REX_STATIC_ASSERT_SIZE(SKILL__TABLE, 0x64);

inline constexpr std::array<MirrorField, 16> kSkillTableFields{{
    {.lua = "flags", .offset = offsetof(PHENOME__TABLE, flags),
     .kind = MirrorKind::kU32, .set = &kSkillFlagSet},
    {"name", offsetof(PHENOME__TABLE, name), MirrorKind::kTextPtr16, 1,
     kPhenomeNameCap},
    {"record", offsetof(PHENOME__TABLE, record), MirrorKind::kTextPtr16, 1,
     kPhenomeRecordCap},
    {"description", offsetof(PHENOME__TABLE, desc), MirrorKind::kTextPtr16, 1,
     kPhenomeDescCap},
    {"id", offsetof(PHENOME__TABLE, id), MirrorKind::kU32},
    {"engine_type", offsetof(PHENOME__TABLE, engineType), MirrorKind::kI32},
    {"subtype", offsetof(PHENOME__TABLE, subtype), MirrorKind::kI32},
    {.lua = "target_shape", .offset = offsetof(PHENOME__TABLE, targetShape),
     .kind = MirrorKind::kI32, .set = &kTargetShapeSet},
    {.lua = "reach", .offset = offsetof(PHENOME__TABLE, reach),
     .kind = MirrorKind::kI32, .set = &kReachSet},
    {.lua = "target_side", .offset = offsetof(PHENOME__TABLE, targetSide),
     .kind = MirrorKind::kI32, .set = &kTargetSideSet},
    {.lua = "usable", .offset = offsetof(PHENOME__TABLE, usable),
     .kind = MirrorKind::kI32, .set = &kUsableSet},
    {"charge_time", offsetof(SKILL__TABLE, chargeTime), MirrorKind::kI32},
    {"mp", offsetof(SKILL__TABLE, mp), MirrorKind::kI32},
    {"charge", offsetof(SKILL__TABLE, charge), MirrorKind::kI32},
    {"charge_area", offsetof(SKILL__TABLE, chargeArea), MirrorKind::kI32},
    {.lua = "area_mode", .offset = offsetof(SKILL__TABLE, areaMode),
     .kind = MirrorKind::kI32, .set = &kAreaModeSet},
}};
inline constexpr MirrorType kSkillTableType{"skill", sizeof(SKILL__TABLE),
                                            kSkillTableFields};

// One slot of the pool the game builds its effect rows into, as the loader
// leaves it: the id is the file id plus kEffectKeyBase, and the words are the
// engine's own numbering, which differs from the file's for the type and the
// param.
struct EffectRow_t {
  /* 0x00 */ be_i32 id;
  /* 0x04 */ be_i32 type;
  /* 0x08 */ be_i32 param;
  /* 0x0C */ be_i32 value;
  /* 0x10 */ be_i32 duration;
  /* 0x14 */ be_i32 rate;
  /* 0x18 */ be_i32 mode;
};
static_assert(offsetof(EffectRow_t, id) == 0x00);
static_assert(offsetof(EffectRow_t, type) == 0x04);
static_assert(offsetof(EffectRow_t, param) == 0x08);
static_assert(offsetof(EffectRow_t, value) == 0x0C);
static_assert(offsetof(EffectRow_t, duration) == 0x10);
static_assert(offsetof(EffectRow_t, rate) == 0x14);
static_assert(offsetof(EffectRow_t, mode) == 0x18);
REX_STATIC_ASSERT_SIZE(EffectRow_t, 0x1C);

inline constexpr std::array<MirrorField, 7> kEffectTableFields{{
    {"pool_key", offsetof(EffectRow_t, id), MirrorKind::kU32},
    {"engine_type", offsetof(EffectRow_t, type), MirrorKind::kI32},
    {"engine_param", offsetof(EffectRow_t, param), MirrorKind::kI32},
    {"value", offsetof(EffectRow_t, value), MirrorKind::kI32},
    {"duration", offsetof(EffectRow_t, duration), MirrorKind::kI32},
    {"rate", offsetof(EffectRow_t, rate), MirrorKind::kI32},
    {.lua = "mode", .offset = offsetof(EffectRow_t, mode),
     .kind = MirrorKind::kI32, .set = &kEffectModeSet},
}};
inline constexpr MirrorType kEffectTableType{"effect", sizeof(EffectRow_t),
                                             kEffectTableFields};

// The columns of a SkTb_new row a defined technique sets.
enum class SkillColumn : u32 {
  kFileType = 0,
  kSubtype = 1,
  kUsable = 2,
  kReach = 3,
  kTargetShape = 4,
  kTargetSide = 5,
  kFlags = 6,
  kEffects = 7,
  kMP = 8,
  kChargeTime = 9,
  kCharge = 11,
  kChargeArea = 13,
  kAreaMode = 15,
  kId = 17,
};

inline constexpr u32 kSkillColumnCount = 20;

// The engine keeps a skill id in a signed word and ends the battle
// presentation tables at a row keyed -1.
inline constexpr u32 kSkillIdMax = 0x7FFFFFFF;
inline constexpr u32 kBuiltinSkillFirst = 10000;
inline constexpr u32 kBuiltinSkillLast = 10099;

inline constexpr u32 kModSkillFirst = 20000;
inline constexpr u32 kModSkillLast = 32767;

struct ModRowKey {
  std::string modId;
  std::string key;

  std::string Text() const;
  static std::optional<ModRowKey> Parse(std::string_view text);
  auto operator<=>(const ModRowKey &) const = default;
};

enum class ModTable : u8 { kSkill, kEffect };

// The loader drops flag bits from 24 up.
inline constexpr u32 kSkillFlagMask = 0x00FFFFFF;

inline constexpr u32 kSkillMPAll = 999;
inline constexpr u32 kSkillEffectMax = 12;

// The effect and cue columns of the battle presentation rows. An effect id of
// 0 is what the engine itself replaces with kPresentationEffectFallback and an
// empty sub letter, so it needs no defined file of its own. A label that
// poses the owner alone takes its charge effect from the effect id when no
// charge id is given.
inline constexpr u32 kPresentationEffectFallback = 226;
inline constexpr u32 kPresentationChargeDefault = 245;
inline constexpr u32 kPresentationCueMax = 5;

enum class ScriptValueType : u8 { kWhole, kNumber, kText, kMember, kList };

struct ScriptValue {
  ScriptValueType type = ScriptValueType::kWhole;
  i64 whole = 0;
  f64 number = 0;
  std::string text;
  std::string set;
  std::vector<ScriptValue> list;

  bool IsMemberOf(const EnumSet &enumSet) const;

  bool operator==(const ScriptValue &) const = default;
};

using ScriptLine = std::vector<ScriptValue>;

// Lua script lines by the CHARA slot id of the member that plays them.
using MemberScripts = std::map<u32, std::vector<ScriptLine>>;

// The key of a plain list of lines that every member plays.
inline constexpr u32 kScriptEveryMember = 0;

struct SkillPresentation {
  // The keys of the presentation table the definition gave. An update changes
  // only these.
  std::set<std::string, std::less<>> given;
  std::string script;
  std::optional<MemberScripts> lines;
  u32 scriptOf = 0;
  std::optional<u32> effId;
  std::optional<u32> chargeId;
  std::string chargeSub = "a";
  u32 reflectId = 0;
  std::string reflectSub;
  std::vector<std::string> cues;
};

// A technique a mod adds, or the fields of a stock one it changes. effects are
// the file ids of rows of the effect table, the stock ones or ones a mod
// defined. given holds the names of the fields the definition gave: a new
// row takes the defaults below for the rest, an update keeps the stock row's
// values for them.
struct SkillDefinition {
  std::set<std::string, std::less<>> given;
  ModRowKey row;
  u32 id = 0;
  std::string name;
  std::string desc;
  u32 command = static_cast<u32>(SkillCommand::kSkill);
  u32 subtype = 0; // an update only
  u32 usable = static_cast<u32>(Usable::kBattle);
  u32 targetSide = static_cast<u32>(TargetSide::kAll);
  u32 targetShape = static_cast<u32>(TargetShape::kSingle);
  u32 reach = static_cast<u32>(Reach::kShortRange);
  u32 flags = 0;
  u32 mp = 0;
  u32 chargeTime = 75;
  u32 charge = 40;
  u32 chargeArea = 50;
  u32 areaMode = 6;
  std::vector<u32> effects;
  SkillPresentation presentation;

  // The values of the definition and its effect cell as one text, which
  // differs when any value differs.
  std::string Signature(const std::string &effects) const;
};

// Why a definition was refused, and the field of it the reason is about:
// a field of the definition, or presentation.<key>.
struct SkillRefusal {
  SkillRefusal(std::string_view field, std::string message)
      : field(field), message(std::move(message)) {}

  std::string field;
  std::string message;
};

// The values of a technique a table or a mod defined, every one given, and
// what could not be read.
struct SkillCopy {
  SkillDefinition definition;
  bool stock = false;
  std::vector<std::string> notes;
};

struct SkillScript {
  std::string label;
  std::optional<MemberScripts> lines;
};

// ImpItemSkill__LoadItems gives an ItTb row the id of its position plus one.
enum class ItemColumn : u32 {
  kFileType = 0,
  kSubtype = 1,
  kUsable = 2,
  kReach = 3,
  kTargetShape = 4,
  kTargetSide = 5,
  kFlags = 6,
  kEffects = 7,
  kPrice = 8,
  kSpell = 9,
  kIcon = 10,
};

inline constexpr u32 kItemColumnCount = 11;

// ImpItemSkill__TranslateItemRow takes a spellbook's effects from kSpell.
inline constexpr u32 kItemFileTypeSpellbook = 2;
inline constexpr u32 kItemSubtypeSpellbook = 2;

// Engine type 4, which only Player_ApplyAccessoryEffects applies.
inline constexpr u32 kItemFileTypeEquipment = 1;

// ImpItemSkill__LoadItems keeps bits 0 to 23, the pair table at 0x82061908.
inline constexpr u32 kItemFlagMask = 0x00FFFFFF;
inline constexpr u32 kItemIconMax = 27;

// TranslateType maps file types 4, 5, 0, 2, 1, 3 to engine types 0 to 5.
inline constexpr std::array<u32, 6> kItemFileTypeOf{4, 5, 0, 2, 1, 3};
inline constexpr u32 kItemEngineTypeMax = 5;
inline constexpr u32 kItemEngineTypeSpellbook = 3;
inline constexpr u32 kItemEngineTypeEquipment = 4;
inline constexpr u32 kItemEngineTypeKey = 5;
inline constexpr u32 kItemSubtypeKey = 7;
inline constexpr u32 kItemIconKey = 19;
inline constexpr u32 kItemSubtypeMax = 7;

// bdSaveBlockCapture saves the learned spells 1 to 72 only.
inline constexpr u32 kItemSpellMax = 72;

// bdPlayRecordMarkItem and the notebook take ids 1 to 512.
inline constexpr u32 kItemObtainedMax = 512;

// bdItmConvLoad gives the ids it appends display numbers 900 to 950.
inline constexpr u32 kItemConvCodeFirst = 900;
inline constexpr u32 kItemConvModDisplayFirst = 951;

// bdShopDataLoad reads database\shop\shoptbl%03d.u16 at every shop visit.
inline constexpr u32 kShopMax = 999;

// The stock shop files are numbers 1 to 87.
inline constexpr u32 kShopAddedFirst = 900;
inline constexpr u32 kShopAddedLast = kShopMax;

struct ShopGood {
  u32 item = 0;
  std::optional<ModRowKey> added;
  std::optional<u32> price;
};

struct ItemDefinition {
  std::set<std::string, std::less<>> given;
  ModRowKey row;
  u32 id = 0;
  std::string name;
  std::string record;
  std::string desc;
  u32 engineType = kItemEngineTypeKey;
  u32 subtype = kItemSubtypeKey;
  u32 spell = 0;
  u32 usable = 0;
  u32 reach = 0;
  u32 targetShape = 0;
  u32 targetSide = 0;
  u32 flags = 0;
  u32 price = 0;
  u32 icon = kItemIconKey;
  u32 category = 0;
  std::vector<u32> effects;
  std::string picture;
  std::filesystem::path pictureFile;
  u32 notebookNumber = 0;

  // Why the picture file cannot serve as the item's picture, key naming the
  // item in the message, or empty when it can.
  std::optional<std::string> PictureRefused(std::string_view key) const;

  bool operator==(const ItemDefinition &) const = default;
};

// An entry of the list bdItmConvLoad builds from itm_conv.csv.
struct ItemListEntry {
  u32 id = 0;
  u32 number = 0;
  u32 category = 0;
};

// The zako numbers no shipped enemy file holds. The download file holds 281
// to 299 and 451 to 469.
inline constexpr u32 kEnemyAddedFirst = 300;
inline constexpr u32 kEnemyAddedLast = 450;

// Import__ParseEnemyRows reads 58 cells per row, 51 whole numbers from the
// level on, and stops at the first line that starts with a comma.
inline constexpr u32 kEnemyColumnCount = 58;

enum class EnemyColumn : u32 {
  kNumber = 0,
  kCategory = 1,
  kSize = 2,
  kGrid = 3,
  kName = 4,
  kSpecies = 5,
  kLevel = 6,
  kResistFirst = 18,
  kExp = 45,
  kDropFirst = 49,
  kStealFirst = 53,
  kMovement = 57,
};

// The definition fields that write one whole number cell, and the cell.
inline constexpr std::array<std::pair<std::string_view, u32>, 16>
    kEnemyNumberColumns{{
        {"level", 6},
        {"hp", 7},
        {"mp", 8},
        {"attack", 9},
        {"magic_attack", 10},
        {"defense", 11},
        {"magic_defense", 12},
        {"evasion", 13},
        {"recovery", 14},
        {"accuracy", 15},
        {"agility", 16},
        {"cooldown", 17},
        {"exp", 45},
        {"sp", 46},
        {"gold", 47},
        {"medals", 48},
    }};

// The enemy fields only the file decides, which a definition cannot change.
inline constexpr std::array<std::string_view, 6> kEnemyFixedFields{
    "number", "category", "size", "grid", "species", "movement"};

// The name cell holds at most 16 UTF-16 units.
inline constexpr u32 kEnemyNameUnits = 16;
inline constexpr u32 kEnemyRewardSlots = 2;

// An item an enemy drops or has stolen. added names a row db.item:Add added,
// whose id is read when the rows are written. A slot with item 0 is skipped.
// Gmk_ItemDrop_RollVictoryDrops adds a drop's rate to the item's weight in
// the area's drop pool, and drop items 1000 to 1005 add it to a drop
// category's weight instead. A steal picks among the steal slots by their
// rates as weights, or picks a slot at random and succeeds with rate times
// the skill's chance divided by 100 as a percent.
struct EnemyReward {
  u32 item = 0;
  std::optional<ModRowKey> added;
  u32 rate = 0;

  bool operator==(const EnemyReward &) const = default;
};

struct EnemyDefinition {
  std::set<std::string, std::less<>> given;
  ModRowKey row;
  u32 id = 0;
  bool boss = false;
  u32 base = 0;
  std::string name;
  std::map<u32, i64> cells;
  std::vector<EnemyReward> drops;
  std::vector<EnemyReward> steals;
  std::string bestiary;

  bool operator==(const EnemyDefinition &) const = default;
};

// An entry of the list bdCharaModelPackListLoad builds from
// pack_chr_model.txt.
struct CharaModelPack_t {
  /* 0x00 */ char model[64];
  /* 0x40 */ char ipk[64];
};
static_assert(offsetof(CharaModelPack_t, model) == 0x00);
static_assert(offsetof(CharaModelPack_t, ipk) == 0x40);
REX_STATIC_ASSERT_SIZE(CharaModelPack_t, 0x80);

// The cells of an effect row, indexed by their column in the file.
inline constexpr u32 kEffectCellCount = 17;

enum class EffectCell : u32 {
  kType = 2,
  kParam = 3,
  kValue = 4,
  kDuration = 5,
  kRate = 6,
  kMode = 7,
  kSkill = 9,
  kAttributes = 12,
  kAttackKind = 16,
};

// Effect ids a mod may define run from here. The pool key is the id plus
// kEffectKeyBase.
inline constexpr u32 kEffectIdFirst = 100000;
inline constexpr u32 kEffectKeyBase = 1000;
inline constexpr u32 kEffectIdMax = kSkillIdMax - kEffectKeyBase;

// ImpItemSkill__TranslateType has no entry for this file type.
inline constexpr u32 kEffectFileTypeLua = 67;
// bdSkillEffectApply has no handler for an engine type above 66.
inline constexpr u32 kEffectEngineTypeLua = 67;

const char *ToString(EffectCell cell);

// An effect row a mod adds, or the cells of a stock one it changes. An id left
// out is allocated. Cells 0 and 1, the id and the name, are not held here.
// givenCells are the cells the definition set, which are all an update
// changes. A lua row has its behavior in a Lua function.
struct EffectDefinition {
  ModRowKey row;
  std::optional<u32> id;
  std::array<i32, kEffectCellCount> cells{};
  std::vector<u32> givenCells;
  bool lua = false;

  // The cells from the type on, as the file writes them. The skill list cell
  // is empty when it holds no skill.
  std::string CellsText() const;
};

// The id of a defined effect, or why it was refused.
struct DefinedEffect {
  u32 id = 0;
  std::optional<std::string> refused;
};

inline constexpr u32 kChrNameChars = 64;
inline constexpr u32 kChrIdChars = 32;

struct IdChrTableRow_t {
  /* 0x000 */ be_u16 officialName[kChrNameChars];
  /* 0x080 */ be_u16 devName[kChrNameChars];
  /* 0x100 */ char chrId[kChrIdChars];
  /* 0x120 */ char modelId[kChrIdChars];
  /* 0x140 */ be_i32 premotion;
  /* 0x144 */ be_i32 colorFlag;
  /* 0x148 */ be_f32 scale;
  /* 0x14C */ be_u32 locopMask;
};
static_assert(offsetof(IdChrTableRow_t, officialName) == 0x000);
static_assert(offsetof(IdChrTableRow_t, devName) == 0x080);
static_assert(offsetof(IdChrTableRow_t, chrId) == 0x100);
static_assert(offsetof(IdChrTableRow_t, modelId) == 0x120);
static_assert(offsetof(IdChrTableRow_t, premotion) == 0x140);
static_assert(offsetof(IdChrTableRow_t, colorFlag) == 0x144);
static_assert(offsetof(IdChrTableRow_t, scale) == 0x148);
static_assert(offsetof(IdChrTableRow_t, locopMask) == 0x14C);
REX_STATIC_ASSERT_SIZE(IdChrTableRow_t, 0x150);

inline constexpr std::array<MirrorField, 8> kIdChrTableFields{{
    {"official_name", offsetof(IdChrTableRow_t, officialName),
     MirrorKind::kText16, 1, kChrNameChars},
    {"dev_name", offsetof(IdChrTableRow_t, devName), MirrorKind::kText16, 1,
     kChrNameChars},
    {"chr_id", offsetof(IdChrTableRow_t, chrId), MirrorKind::kText8, 1,
     kChrIdChars},
    {"model_id", offsetof(IdChrTableRow_t, modelId), MirrorKind::kText8, 1,
     kChrIdChars},
    {"premotion", offsetof(IdChrTableRow_t, premotion), MirrorKind::kI32},
    {"color_flag", offsetof(IdChrTableRow_t, colorFlag), MirrorKind::kI32},
    {"scale", offsetof(IdChrTableRow_t, scale), MirrorKind::kF32},
    {"locop_mask", offsetof(IdChrTableRow_t, locopMask), MirrorKind::kU32},
}};
inline constexpr MirrorType kIdChrTableType{
    "id_chr_table", sizeof(IdChrTableRow_t), kIdChrTableFields};

struct IdChrModelRow_t {
  /* 0x00 */ be_u16 modelName[kChrNameChars];
  /* 0x80 */ char modelId[kChrIdChars];
  /* 0xA0 */ char dummyModel[kChrIdChars];
  /* 0xC0 */ be_i32 collisionType;
  /* 0xC4 */ be_f32 collisionRadius;
  /* 0xC8 */ be_f32 collisionOffset[3];
  /* 0xD4 */ be_f32 collisionHeight;
  /* 0xD8 */ be_f32 moveMotionBlendRate;
  /* 0xDC */ be_f32 speedInfo;
  /* 0xE0 */ u8 _padE0[0xE4 - 0xE0];
};
static_assert(offsetof(IdChrModelRow_t, modelName) == 0x00);
static_assert(offsetof(IdChrModelRow_t, modelId) == 0x80);
static_assert(offsetof(IdChrModelRow_t, dummyModel) == 0xA0);
static_assert(offsetof(IdChrModelRow_t, collisionType) == 0xC0);
static_assert(offsetof(IdChrModelRow_t, collisionRadius) == 0xC4);
static_assert(offsetof(IdChrModelRow_t, collisionOffset) == 0xC8);
static_assert(offsetof(IdChrModelRow_t, collisionHeight) == 0xD4);
static_assert(offsetof(IdChrModelRow_t, moveMotionBlendRate) == 0xD8);
static_assert(offsetof(IdChrModelRow_t, speedInfo) == 0xDC);
REX_STATIC_ASSERT_SIZE(IdChrModelRow_t, 0xE4);

inline constexpr std::array<MirrorField, 9> kIdChrModelFields{{
    {"model_name", offsetof(IdChrModelRow_t, modelName), MirrorKind::kText16,
     1, kChrNameChars},
    {"model_id", offsetof(IdChrModelRow_t, modelId), MirrorKind::kText8, 1,
     kChrIdChars},
    {"dummy_model", offsetof(IdChrModelRow_t, dummyModel), MirrorKind::kText8,
     1, kChrIdChars},
    {"collision_type", offsetof(IdChrModelRow_t, collisionType),
     MirrorKind::kI32},
    {"collision_radius", offsetof(IdChrModelRow_t, collisionRadius),
     MirrorKind::kF32},
    {"collision_offset", offsetof(IdChrModelRow_t, collisionOffset),
     MirrorKind::kF32, 3},
    {"collision_height", offsetof(IdChrModelRow_t, collisionHeight),
     MirrorKind::kF32},
    {"move_motion_blend_rate", offsetof(IdChrModelRow_t, moveMotionBlendRate),
     MirrorKind::kF32},
    {"speed_info", offsetof(IdChrModelRow_t, speedInfo), MirrorKind::kF32},
}};
inline constexpr MirrorType kIdChrModelType{
    "id_chr_model", sizeof(IdChrModelRow_t), kIdChrModelFields};

struct NamelistChrRow_t {
  /* 0x000 */ char id[kChrIdChars];
  /* 0x020 */ be_u16 name[kChrNameChars];
  /* 0x0A0 */ be_u16 lengthHint[kChrNameChars];
  /* 0x120 */ be_u32 crc;
};
static_assert(offsetof(NamelistChrRow_t, id) == 0x000);
static_assert(offsetof(NamelistChrRow_t, name) == 0x020);
static_assert(offsetof(NamelistChrRow_t, lengthHint) == 0x0A0);
static_assert(offsetof(NamelistChrRow_t, crc) == 0x120);
REX_STATIC_ASSERT_SIZE(NamelistChrRow_t, 0x124);

inline constexpr std::array<MirrorField, 4> kNamelistChrFields{{
    {"id", offsetof(NamelistChrRow_t, id), MirrorKind::kText8, 1, kChrIdChars},
    {"name", offsetof(NamelistChrRow_t, name), MirrorKind::kText16, 1,
     kChrNameChars},
    {"length_hint", offsetof(NamelistChrRow_t, lengthHint),
     MirrorKind::kText16, 1, kChrNameChars},
    {"crc", offsetof(NamelistChrRow_t, crc), MirrorKind::kU32},
}};
inline constexpr MirrorType kNamelistChrType{
    "namelist_chr", sizeof(NamelistChrRow_t), kNamelistChrFields};

struct BGMRecord_t {
  /* 0x00 */ be_u32 cue;
  /* 0x04 */ be_u32 soundBank;
  /* 0x08 */ be_u32 waveBank;
  /* 0x0C */ be_u32 unk_0x0C;
};
static_assert(offsetof(BGMRecord_t, cue) == 0x00);
static_assert(offsetof(BGMRecord_t, soundBank) == 0x04);
static_assert(offsetof(BGMRecord_t, waveBank) == 0x08);
static_assert(offsetof(BGMRecord_t, unk_0x0C) == 0x0C);
REX_STATIC_ASSERT_SIZE(BGMRecord_t, 0x10);

inline constexpr u32 kBGMTableCount = 87;
inline constexpr u32 kBGMNameCap = 32;

inline constexpr std::array<MirrorField, 3> kBGMFields{{
    {"cue", offsetof(BGMRecord_t, cue), MirrorKind::kTextPtr8, 1, kBGMNameCap},
    {"sound_bank", offsetof(BGMRecord_t, soundBank), MirrorKind::kTextPtr8, 1,
     kBGMNameCap},
    {"wave_bank", offsetof(BGMRecord_t, waveBank), MirrorKind::kTextPtr8, 1,
     kBGMNameCap},
}};
inline constexpr MirrorType kBGMType{"bgm", sizeof(BGMRecord_t), kBGMFields};

// Both tables are flat arrays the engine searches linearly by an id field. The
// item table holds the records the equipment array and the item save data
// index, and ITEM__TABLE__FindById is fed one everywhere the camp screens call
// it. The skill table is a different array with its own record size. Each
// record's name is in the active language, so read it instead of parsing the
// shipped .u16 files. A lookup is a linear scan, so call it once per subject
// per frame, not per draw.
class GameTables {
public:
  static GameTables &Get();

  // Subscribes to PreModUnloaded, once.
  void Init();

  // After the title unloaded. Clears every mod row and what was read from the
  // served files, removes the patches this mounted and starts the session
  // numbers over, without touching game memory.
  void Reset();

  // The words the engine keeps for the item table, the skill table and the
  // effect pool. All zero before the tables are built and while the task that
  // owns them is destroyed.
  struct TableWords {
    u32 itemArray = 0;
    u32 itemFill = 0;
    u32 itemCapacity = 0;
    u32 skillArray = 0;
    u32 skillFill = 0;
    u32 skillCapacity = 0;
    u32 effectPool = 0;
    u32 effectFill = 0;

    bool operator==(const TableWords &) const = default;

    bool Empty() const {
      return !itemArray && !itemFill && !itemCapacity && !skillArray &&
             !skillFill && !skillCapacity && !effectPool && !effectFill;
    }
    bool Built() const {
      return itemArray && itemCapacity && skillArray && skillCapacity &&
             effectPool && effectFill;
    }
  };

  TableWords Words() const;

  // Engine thread. Drops what was read from the served files, for after the
  // engine has built the tables again.
  void Reload();

  // An engine wide string at an absolute address, for records that carry a name
  // pointer of their own. Empty when the pointer does not resolve.
  static std::string Name(u32 stringVA);

  // The name a player sees for a namelist_chr id, built the way
  // bdCharaMakeShortName builds it: pc01, ch562_00, em001, bs01. Empty when
  // no row holds the id or the row's name is empty.
  static std::optional<std::string> DisplayName(std::string_view id);

  // Empty when the table is not loaded or the id is not in it.
  std::string ItemName(u32 id) const;
  std::string SkillName(u32 id) const;

  // Engine address of the skill record, or zero.
  u32 SkillRecord(u32 id) const;

  // True once the engine has built its skill table, so a row defined from
  // now on takes effect at the next load from the title.
  bool TableBuilt() const;

  static bool IsKeyText(std::string_view text);

  u32 SessionNumber(ModTable table, const ModRowKey &row);
  std::optional<u32> FindSessionNumber(ModTable table,
                                       const ModRowKey &row) const;
  const ModRowKey *SessionRow(ModTable table, u32 number) const;

  // A stock row, a built-in row or one a mod defined, held back or not.
  bool SkillDefined(u32 id);

  // Whether the skill table file the engine reads holds a row with this id,
  // which makes a definition of it an update.
  bool SkillIsStock(u32 id);

  u32 ScriptOf(u32 id) const;

  // The cells of a row of the skill or item effect file the engine reads, in
  // the file's columns. Empty when neither file holds a row with this id.
  std::vector<std::string> StockEffectCells(u32 id);

  // Engine thread. Defines a technique as rows the skill table, its word
  // file in every language and the battle presentation tables take the next
  // time the engine reads them, which for the skill table is the next load
  // from the title. The same owner defining the id again replaces its rows.
  // An id the skill table file already holds is an update instead: only the
  // given fields change, in the stock row and in its word rows and
  // presentation rows, and two mods changing the same field resolve to the
  // one that defined last. Returns why the definition was refused.
  std::optional<std::string> AddSkill(std::string_view owner,
                                      const SkillDefinition &definition);

  // Engine thread. Runs the checks AddSkill runs and defines nothing. The ids
  // of pendingEffects count as effect rows that exist.
  std::optional<SkillRefusal>
  CheckSkill(std::string_view owner, const SkillDefinition &definition,
             std::span<const u32> pendingEffects = {});

  // Engine thread. The same for an effect definition.
  std::optional<SkillRefusal>
  CheckEffect(std::string_view owner, const EffectDefinition &definition);

  // Engine thread. The values of a skill of the skill table file or one a mod
  // defined, read from the file rows and the name and desc the table holds.
  std::optional<SkillCopy> CopySkill(u32 id);

  // Engine thread. The numbers N for which bef_N<sub>.efp exists, asked the
  // way the presentation check asks. ScriptEffectNumbers gives the numbers
  // from 1 the eff_id check takes for a label, with the IF SKILL tests of
  // the script reading testedSkill, or matching no id when it is empty.
  std::vector<u32> EffectNumbers(std::string_view sub);
  std::vector<u32> ScriptEffectNumbers(std::string_view script,
                                       std::optional<u32> testedSkill);
  std::string StockScript(u32 id);

  SkillScript PlayedScript(u32 id);

  // Engine thread. The cue names of the sound list, sorted and in lower case.
  // Empty when the list cannot be read.
  std::vector<std::string> CueNames();

  // Engine thread. Defines an effect row the effect table takes the next
  // time the engine builds its pool. An owner defining the same cells again
  // gets the same id back. An id the effect table file already holds is an
  // update of that row, resolved as for AddSkill.
  DefinedEffect AddEffect(std::string_view owner,
                          const EffectDefinition &definition);

  // Whether the effect table the engine reads, or a mod, has a row with this
  // file id.
  bool EffectExists(u32 id);

  bool ItemEffectExists(u32 id);

  // Whether a mod defined the row with this file id with a Lua function.
  bool IsLuaEffect(u32 id) const;

  bool ItemIsStock(u32 id);

  std::optional<std::string> AddItem(std::string_view owner,
                                     const ItemDefinition &definition);
  std::optional<std::string> CheckItem(const ItemDefinition &definition);

  std::vector<ItemListEntry> ItemListEntries() const;
  const ModRowKey *ItemRow(u32 id) const;
  std::optional<u32> FindItemId(const ModRowKey &row) const;
  std::optional<u32> DefinedItemId(const ModRowKey &row) const;

  std::optional<std::string> EditShop(std::string_view owner, u32 shop,
                                      u32 item, std::optional<u32> price,
                                      bool remove);
  std::optional<std::string> AddShop(std::string_view owner,
                                     const ModRowKey &row,
                                     std::vector<ShopGood> goods, u32 &number);
  std::optional<std::string> ShopRefused(u32 shop) const;

  // Engine thread. With a key, defines a zako variant: rows of the enemy
  // tables copied from the base with the given fields, the files the engine
  // reads per enemy served under the variant's number, and live rows of the
  // name, model and pack lists. Ids run from 300 in mod id and key order at
  // the first build of a run, then stay for the run. With an id, updates the
  // given fields of a stock row. Returns why the definition was refused.
  std::optional<std::string> AddEnemy(std::string_view owner,
                                      const EnemyDefinition &definition);
  std::optional<std::string> CheckEnemy(const EnemyDefinition &definition);

  const ModRowKey *EnemyRow(u32 id) const;
  std::optional<u32> FindEnemyId(const ModRowKey &row) const;
  std::optional<u32> DefinedEnemyId(const ModRowKey &row) const;
  // The zako a variant copies, empty for an id that is not a variant.
  std::optional<u32> EnemyBase(u32 id) const;

  // Engine thread, as ScriptManTask__Init starts the enemy tables. Fixes the
  // variant ids and writes the live rows of every variant.
  void BuildEnemies();

  bool EnemyIsStock(u32 id, bool boss);

  // The sorted ids of the rows mods defined, not counting updates of stock
  // rows.
  std::vector<u32> AddedSkillIds() const;
  std::vector<u32> AddedEffectIds() const;

  // The sorted ids of the stock rows a mod updates.
  std::vector<u32> UpdatedSkillIds() const;
  std::vector<u32> UpdatedEffectIds() const;
  std::vector<u32> UpdatedItemIds() const;

  // Drops every row an owner defined and every update it made, which puts
  // the stock rows back. Does nothing for an owner with none.
  void RemoveRowsOf(std::string_view owner);

  u64 Definitions() const { return definitions_; }

  // Checks the presentations whose files could not be listed when defined,
  // and drops the ones that name a missing file. Called every mod step.
  void ResolvePending();

  // The loaded tables as the engine stores them, each empty until the game
  // has loaded it. BGMTable is keyed by the one based number the play_bgm
  // opcode names.
  static const MirrorCollection &ItemTable();
  static const MirrorCollection &SkillTable();
  static const MirrorCollection &EffectTable();
  static const MirrorCollection &IdChrTable();
  static const MirrorCollection &IdChrModel();
  static const MirrorCollection &NamelistChr();
  static const MirrorCollection &BGMTable();

  // The fields db.skill:Add, its presentation table, db.effect:Add and
  // db.item:Add take, which the Lua parsing and the dev panel both read.
  static std::span<const LuaField> SkillFields();
  static std::span<const LuaField> EffectFields();
  static std::span<const LuaField> ItemFields();
  static std::span<const LuaField> EnemyFields();
  static std::span<const LuaField> PresentationFields();
  static std::span<const LuaStruct> Structs();

private:
  // A file or sound cue a presentation names, the field that named it, and
  // for an effect file of a script the line that loads it.
  struct PresentationNeed {
    std::string field;
    std::string name;
    bool cue = false;
    std::string usedBy;

    bool operator==(const PresentationNeed &) const = default;
  };

  static std::vector<PresentationNeed>
  ScriptNeeds(std::string_view script, u32 effId, u32 testedSkill);

  static std::optional<std::string>
  WriteScript(const std::vector<ScriptLine> &lines, u32 effId,
              std::vector<std::string> &rows,
              std::vector<PresentationNeed> &needs);

  // Rows by slot id. A member with no lines takes the first list by slot.
  static std::optional<std::string>
  WriteScripts(const MemberScripts &scripts, u32 effId,
               std::map<u32, std::vector<std::string>> &rows,
               std::vector<PresentationNeed> &needs);

  struct AddedSkill {
    u32 id = 0;
    std::string name;
    std::string desc;
    std::string table;
    std::vector<std::string> words;
    std::string motion;
    std::string effect;
    std::string sound;
    std::vector<PresentationNeed> needs;
    bool verified = true;
    u32 scriptOf = 0;
    std::optional<MemberScripts> lines;
    std::map<u32, std::vector<std::string>> scriptRows; // by CHARA slot id

    bool operator==(const AddedSkill &) const = default;
  };

  struct AddedEffect {
    u32 id = 0;
    std::string cells;
    bool lua = false;

    bool operator==(const AddedEffect &) const = default;
  };

  struct StockUpdate {
    u64 order = 0;
    u32 id = 0;
    std::vector<std::string> fields;

    bool operator==(const StockUpdate &) const = default;
  };

  template <typename Update>
  using UpdatesByOwner =
      std::map<std::string, std::vector<Update>, std::less<>>;

  struct UpdatedSkill : StockUpdate {
    SkillDefinition definition;
    std::string effects;
    std::string signature;

    bool operator==(const UpdatedSkill &other) const {
      return signature == other.signature;
    }
  };

  struct UpdatedEffect : StockUpdate {
    std::array<i32, kEffectCellCount> cells{};
    std::vector<u32> givenCells;

    bool operator==(const UpdatedEffect &other) const = default;
  };

  struct UpdatedItem : StockUpdate {
    ItemDefinition definition;
    std::string effects;

    bool operator==(const UpdatedItem &other) const = default;
  };

  struct SessionNumbers {
    std::map<ModRowKey, u32> numbers;
    std::map<u32, ModRowKey> rows;
    u32 next = 0;
  };

  struct AddedItem {
    ModRowKey row;
    std::string owner;
    bool defined = true;
    std::vector<std::string> table;
    std::vector<std::string> words;
    u32 category = 0;
    std::filesystem::path picture;
    u32 notebookNumber = 0;

    bool operator==(const AddedItem &) const = default;
  };

  struct UpdatedEnemy : StockUpdate {
    EnemyDefinition definition;

    bool operator==(const UpdatedEnemy &other) const = default;
  };

  struct AddedEnemy {
    std::string owner;
    bool defined = true;
    EnemyDefinition definition;

    bool operator==(const AddedEnemy &) const = default;
  };

  struct ShopEdit {
    std::string owner;
    u32 shop = 0;
    u32 item = 0;
    std::optional<u32> price;
    bool remove = false;
  };

  struct AddedShop {
    ModRowKey row;
    std::string owner;
    u32 number = 0;
    std::vector<ShopGood> goods;
  };

  GameTables() = default;

  bool EffectNumberTaken(u32 id);
  bool Holds(const AddedSkill &skill) const;
  void MountAdded(std::string_view owner);
  void RebuildScriptOf();
  void MountScripts();
  void MountUpdates();
  std::optional<SkillRefusal>
  DefineSkill(std::string_view owner, const SkillDefinition &definition,
              bool commit, std::span<const u32> pendingEffects);
  std::optional<SkillRefusal>
  UpdateSkill(std::string_view owner, const SkillDefinition &definition,
              bool commit, std::span<const u32> pendingEffects);
  DefinedEffect DefineEffect(std::string_view owner,
                             const EffectDefinition &definition, bool commit);
  DefinedEffect UpdateEffect(std::string_view owner,
                             const EffectDefinition &definition, bool commit);
  std::optional<std::string> DefineItem(std::string_view owner,
                                        const ItemDefinition &definition,
                                        bool commit);
  std::optional<std::string> DefineNewItem(std::string_view owner,
                                           const ItemDefinition &definition,
                                           bool commit);
  bool ItemIdsFixed();
  std::optional<std::string> MountItems();
  void MountPictures();
  std::optional<std::string> NotebookNumberRefused(const ItemDefinition &d,
                                                   std::string_view key);
  std::optional<std::string> DefineEnemy(std::string_view owner,
                                         const EnemyDefinition &definition,
                                         bool commit);
  std::optional<std::string> DefineNewEnemy(std::string_view owner,
                                            const EnemyDefinition &definition,
                                            bool commit);
  // Why the name, bestiary, drops or steals of a definition are refused.
  // enemy is how the messages name the enemy.
  std::optional<std::string> EnemyFieldsRefused(const EnemyDefinition &d,
                                                const std::string &enemy) const;
  void MountEnemies();
  void WriteEnemyRows(bool append);
  // Writes the definition's given fields into the cells of an enemy row.
  void EnemyCells(std::vector<std::string> &cells,
                  const EnemyDefinition &definition) const;
  // Writes the name into the live namelist row of the id, or with no name
  // puts back the name the row held before the first write.
  void WriteLiveName(const std::string &chrId,
                     const std::optional<std::string> &name);
  void MountShops();
  const AddedShop *AddedShopOf(u32 number) const;
  std::optional<u32> UnknownEffect(std::span<const u32> effects,
                                   std::span<const u32> pendingEffects,
                                   bool itemEffects, std::string &cell);
  template <typename Update>
  const Update *StoreUpdate(UpdatesByOwner<Update> &updates,
                            std::string_view owner, Update update);
  bool LoadCues();
  // Where this run's mod skill and effect numbers start.
  void StartSession();

  // The ids of the effect file the engine reads, read once.
  const std::set<u32> &ServedEffects();
  const std::set<u32> &ServedItemEffects();
  // Empty when the need is met, the reason when it is not. known is false when
  // the file system or the cue list cannot be read, so the answer is open.
  std::optional<std::string> MissingNeed(const PresentationNeed &need,
                                         bool &known);

  std::map<std::string, std::vector<AddedSkill>, std::less<>> addedSkills_;
  std::map<std::string, std::vector<AddedEffect>, std::less<>> addedEffects_;
  std::map<std::string, std::vector<UpdatedSkill>, std::less<>> updatedSkills_;
  std::map<std::string, std::vector<UpdatedEffect>, std::less<>>
      updatedEffects_;
  UpdatesByOwner<UpdatedItem> updatedItems_;
  std::vector<AddedItem> addedItems_;
  u32 itemFirst_ = 0;
  bool itemIdsFixed_ = false;
  UpdatesByOwner<UpdatedEnemy> updatedEnemies_;
  std::map<std::string, std::vector<u16>> stockNames_;
  std::vector<AddedEnemy> addedEnemies_;
  bool enemyIdsFixed_ = false;
  std::set<u32> liveEnemies_;
  std::vector<ShopEdit> shopEdits_;
  std::vector<AddedShop> addedShops_;
  std::map<ModRowKey, u32> shopNumbers_;
  std::array<SessionNumbers, 2> session_;
  u64 updateOrder_ = 0;
  u64 definitions_ = 0;
  std::set<u32> servedEffects_;
  std::set<u32> servedItemEffects_;
  std::set<std::string, std::less<>> cues_;
  std::map<u32, std::string> stockLabels_;
  u64 stockLabelsRevision_ = 0;
  std::array<std::atomic<u32>, kModSkillLast - kModSkillFirst + 1> scriptOf_{};
  std::string scriptSection_;
};

} // namespace bd::engine
