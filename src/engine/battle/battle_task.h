/**
 * @file    engine/battle/battle_task.h
 * @brief   The battle manager: the phase machine, the enemy groups, and the
 *          command/group/member tree the target step picks out of.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#pragma once

#include <array>
#include <cstddef>
#include <optional>

#include <rex/kernel/types/memory.h>
#include <rex/types.h>

#include "engine/chara/chara.h"
#include "engine/battle/ene_task.h"
#include "engine/list.h"
#include "engine/mirror.h"
#include "engine/task.h"

namespace bd::engine {

inline constexpr u32 kDamageKindPhysical = 1;
inline constexpr u32 kDamageKindMagic = 2;

// The effect row one application of damage runs, as the row reads while the
// engine applies it.
struct BattleEffect {
  u32 id = 0;
  u32 type = 0;
  u32 param = 0;
  u32 mode = 0;
  i32 value = 0;
  i32 rate = 0;
  i32 duration = 0;
};

// One effect row taking HP off one target. owner and target are empty for
// anything that is not a party member or an enemy, and skill is zero when the
// row did not come from a skill being used. The stages are the terms of the
// engine's formula in the order it computes them, and each is empty until the
// engine has reached it. Only a row in the formula mode has any but the
// critical bonus.
struct BattleDamage {
  Chara owner;
  Chara target;
  u32 skill = 0;
  u32 kind = 0;
  u32 elementMask = 0;
  std::optional<BattleEffect> effect;

  std::optional<i32> base;
  std::optional<i32> defense;
  std::optional<i32> percent;
  std::optional<i32> resist;
  std::optional<i32> criticalBonus;
  std::optional<f64> guard;

  u32 amount = 0;
  bool absorbed = false;
};

// The word plates a PopUpTask plays over a chara, numbered as the engine
// numbers them.
enum class BattlePlate : u32 {
  kMiss = 0,
  kGuard = 1,
  kCritical = 2,
  kDefend = 3,
  kQuick = 4,
  kSlow = 5,
  kShield = 6,
  kShell = 7,
  kReflection = 8,
};

// The colors the engine's own result code gives a number over a chara.
enum class BattleNumberColor : u32 {
  kDamage = 0xFFFFFFFF,
  kHeal = 0xFF00FF7F,
  kMPDamage = 0xFFF960BB,
  kMPHeal = 0xFF7F3FFF,
};

// The recover glows, by the station effect kind the engine queues for each.
enum class BattleGlow : u32 {
  kHP = 3,
  kMP = 4,
};

enum class BattlePhase : u32 {
  kResult = 0,
  kAction = 1,
  kTransition = 2,
};

enum class BattleResult : u32 {
  kWon = 0,
  kLost = 1,
};

inline constexpr std::array<EnumEntry, 3> kBattlePhaseEntries{{
    {.name = "result",
     .value = static_cast<u32>(BattlePhase::kResult),
     .text = "The battle shows its result screen."},
    {.name = "action",
     .value = static_cast<u32>(BattlePhase::kAction),
     .text = "The battle starts the next action."},
    {.name = "transition",
     .value = static_cast<u32>(BattlePhase::kTransition),
     .text = "The battle moves into or out of the fight."},
}};

inline constexpr std::array<EnumEntry, 2> kBattleResultEntries{{
    {.name = "won",
     .value = static_cast<u32>(BattleResult::kWon),
     .text = "The party won the battle."},
    {.name = "lost",
     .value = static_cast<u32>(BattleResult::kLost),
     .text = "The party lost the battle."},
}};

inline constexpr std::array<EnumEntry, 2> kGlowEntries{{
    {.name = "hp",
     .value = static_cast<u32>(BattleGlow::kHP),
     .text = "The glow of an HP recovery."},
    {.name = "mp",
     .value = static_cast<u32>(BattleGlow::kMP),
     .text = "The glow of an MP recovery."},
}};

inline constexpr std::array<EnumEntry, 4> kPopupColorEntries{{
    {.name = "damage",
     .value = static_cast<u32>(BattleNumberColor::kDamage),
     .text = "The color of a damage number."},
    {.name = "heal",
     .value = static_cast<u32>(BattleNumberColor::kHeal),
     .text = "The color of an HP recovery number."},
    {.name = "mp_damage",
     .value = static_cast<u32>(BattleNumberColor::kMPDamage),
     .text = "The color of an MP damage number."},
    {.name = "mp_heal",
     .value = static_cast<u32>(BattleNumberColor::kMPHeal),
     .text = "The color of an MP recovery number."},
}};

inline constexpr std::array<EnumEntry, 9> kPopupPlateEntries{{
    {.name = "miss",
     .value = static_cast<u32>(BattlePlate::kMiss),
     .text = "The miss plate."},
    {.name = "guard",
     .value = static_cast<u32>(BattlePlate::kGuard),
     .text = "The guard plate."},
    {.name = "critical",
     .value = static_cast<u32>(BattlePlate::kCritical),
     .text = "The critical plate."},
    {.name = "defend",
     .value = static_cast<u32>(BattlePlate::kDefend),
     .text = "The defend plate."},
    {.name = "quick",
     .value = static_cast<u32>(BattlePlate::kQuick),
     .text = "The quick plate."},
    {.name = "slow",
     .value = static_cast<u32>(BattlePlate::kSlow),
     .text = "The slow plate."},
    {.name = "shield",
     .value = static_cast<u32>(BattlePlate::kShield),
     .text = "The shield plate."},
    {.name = "shell",
     .value = static_cast<u32>(BattlePlate::kShell),
     .text = "The shell plate."},
    {.name = "reflection",
     .value = static_cast<u32>(BattlePlate::kReflection),
     .text = "The reflection plate."},
}};

inline constexpr EnumSet kBattlePhaseSet{"battle_phase", kBattlePhaseEntries};
inline constexpr EnumSet kBattleResultSet{"battle_result",
                                          kBattleResultEntries};
inline constexpr EnumSet kGlowSet{"glow", kGlowEntries};
inline constexpr EnumSet kPopupColorSet{"popup_color", kPopupColorEntries};
inline constexpr EnumSet kPopupPlateSet{"popup_plate", kPopupPlateEntries};

// The region an action covers. Mode 0 and kShapeEverything both mean the
// player is not choosing one target out of many.
inline constexpr u32 kShapeEverything = 8;

// The engine's selectable test is handed a patched copy of the live block, so
// this is a byte copy and four field writes rather than a read.
struct BattleSelection_t {
  /* 0x00 */ be_u32 actor;
  /* 0x04 */ be_i32 side;
  /* 0x08 */ be_i32 commandSlot;
  /* 0x0C */ be_i32 group;
  /* 0x10 */ be_i32 member;
  /* 0x14 */ be_i32 part;
  /* 0x18 */ be_u32 flags;
};
static_assert(offsetof(BattleSelection_t, actor) == 0x00);
static_assert(offsetof(BattleSelection_t, side) == 0x04);
static_assert(offsetof(BattleSelection_t, commandSlot) == 0x08);
static_assert(offsetof(BattleSelection_t, group) == 0x0C);
static_assert(offsetof(BattleSelection_t, member) == 0x10);
static_assert(offsetof(BattleSelection_t, part) == 0x14);
static_assert(offsetof(BattleSelection_t, flags) == 0x18);
REX_STATIC_ASSERT_SIZE(BattleSelection_t, 0x1C);

struct Vec3_t {
  be_f32 x;
  be_f32 y;
  be_f32 z;
};
REX_STATIC_ASSERT_SIZE(Vec3_t, 0x0C);

struct BattleCharaTask_t {
  /* 0x000 */ u8 _pad000[0x124];
  // BattleCharaTask_Construct builds a child task per part.
  /* 0x124 */ rex::kernel::GuestStdVector<rex::kernel::be_ptr<BattleCharaTask_t>,
                                          rex::kernel::GuestStdVectorLayout::kWithAllocator> parts;
  /* 0x134 */ u8 _pad134[0x13C - 0x134];
  /* 0x13C */ be_u32 motionControl;
  /* 0x140 */ u8 _pad140[0x15C - 0x140];
  /* 0x15C */ be_u32 chara;
  /* 0x160 */ u8 _pad160[0x1B8 - 0x160];
  /* 0x1B8 */ Vec3_t worldPos;
  /* 0x1C4 */ u8 _pad1C4[0x558 - 0x1C4];
  /* 0x558 */ be_i32 stolenItem;
  /* 0x55C */ u8 _pad55C[0x638 - 0x55C];
};
static_assert(offsetof(BattleCharaTask_t, parts) == 0x124);
static_assert(offsetof(BattleCharaTask_t, motionControl) == 0x13C);
static_assert(offsetof(BattleCharaTask_t, chara) == 0x15C);
static_assert(offsetof(BattleCharaTask_t, worldPos) == 0x1B8);
static_assert(offsetof(BattleCharaTask_t, stolenItem) == 0x558);
REX_STATIC_ASSERT_SIZE(BattleCharaTask_t, 0x638);

class BattleShape : public Object {
public:
  BattleShape() = default;
  explicit BattleShape(u32 address) : Object(address) {}

  u32 Mode() const;
  bool Enabled() const;
};

class BattleMember : public Object {
public:
  BattleMember() = default;
  explicit BattleMember(u32 address) : Object(address) {}

  u32 ActorAddress() const;
};

class BattleGroup : public Object {
public:
  BattleGroup() = default;
  explicit BattleGroup(u32 address) : Object(address) {}

  size_t MemberCount() const;
  BattleMember MemberAt(size_t i) const;
};

class BattleCommand : public Object {
public:
  BattleCommand() = default;
  explicit BattleCommand(u32 address) : Object(address) {}

  size_t GroupCount() const;
  BattleGroup GroupAt(size_t i) const;
};

// No root global exists: the manager is passed only as 'this', so the
// handle the facade answers with is captured by the scene update hook and is
// empty until that hook has run this step.
class BattleTask : public Task {
public:
  BattleTask() = default;
  explicit BattleTask(u32 address) : Task(address) {}

  // Called once at the top of each bdMainGameStep. The captured manager EA is
  // only trusted within the step that produced it: a freed manager block loses
  // its DEAD sentinel once the heap reuses it, so the sentinel alone cannot
  // prove liveness across frames.
  static void OnBattleGameStep();

  // Before the title launches.
  static void AttachTitle();

  // After the title unloaded. Clears the captured manager and the skill, item
  // and effect steps under way without touching game memory.
  static void DetachTitle();

  // What an unresolved manager reads as, for the fields where every value the
  // engine writes is a real one.
  static constexpr u32 kNoPhase = ~0u;

  u32 CombinedNum() const;
  bool ResourcesLoaded() const;

  u32 Phase() const; // 0=result, 1=action-dispatch, 2=transition
  u32 SubPhase() const;
  u32 ActionStep() const;

  Task CurrentActor() const;

  List<Task> EnemyGroups() const;
  static List<EneTask> EnemiesOf(const Task &group);

  size_t EnemyCount() const;
  EneTask EnemyAt(size_t i) const;

  size_t CommandCount() const;
  BattleCommand CommandAt(size_t i) const;

  BattleShape TargetShape() const;

  // The block the engine's own selectable test is handed a patched copy of.
  u32 SelectionAddress() const;

  // The gold the result screen pays out. The engine adds to it during a
  // battle, so a gain a mod grants belongs here and not in the party's gold.
  u32 Gold() const;
  bool AddGold(u32 amount);

  // The battle's task for a chara, empty when the chara is not in this battle.
  Task CharaTask(const Chara &chara) const;

  // Engine thread. Each is false when the chara is not in this battle. The
  // number shows as its absolute value, color is 0xAARRGGBB.
  bool ShowNumber(const Chara &chara, i32 number, u32 color);
  bool ShowPlate(const Chara &chara, BattlePlate plate);
  bool Glow(const Chara &chara, BattleGlow glow);
};

} // namespace bd::engine
