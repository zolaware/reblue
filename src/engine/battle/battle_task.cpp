/**
 * @file    engine/battle/battle_task.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#include "engine/battle/battle_task.h"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <optional>
#include <utility>
#include <vector>

#include <rex/ppc/hook.h>
#include <rex/kernel/types/memory.h>
#include <rex/ppc/call.h>
#include <rex/ppc/context.h>
#include <rex/ppc/midasm.h>
#include <rex/ppc/stack.h>

#include "core/mem.h"
#include "engine/battle/ene_pty_task.h"
#include "engine/chara/chara.h"
#include "engine/chara/field_player_entity.h"
#include "engine/chara/ply_task.h"
#include "engine/d2anime/anime_mouse.h"
#include "engine/db/game_tables.h"
#include "engine/events.h"
#include "engine/game/game.h"
#include "engine/graphics/tick_step.h"
#include "engine/lua/lua_events.h"
#include "engine/lua/lua_mods.h"
#include "engine/script/script_man_task.h"

REX_IMPORT(__imp__Btl__Result__CateUnlockTask__SetExplan, CateUnlockSetExplan,
           void(u32));
REX_IMPORT(__imp__PopUpTask__Create, PopUpTaskCreate, u32(u32, u32));
REX_IMPORT(__imp__BtlMotionScript__ManagerTask__PushStationEffect,
           PushStationEffect, void(u32, u32, u32));

namespace bd::engine {

namespace {

struct CateUnlockTask_t {
  /* 0x00 */ u8 unk_0x00[0x6C];
  /* 0x6C */ be_u32 state;
  /* 0x70 */ u8 unk_0x70[0x90 - 0x70];
  /* 0x90 */ be_u32 classList;
};
static_assert(offsetof(CateUnlockTask_t, state) == 0x6C);
static_assert(offsetof(CateUnlockTask_t, classList) == 0x90);

constexpr u32 kCateUnlockPickingClass = 1;

struct BattleMember_t {
  /* 0x00 */ u8 _pad00[0x18];
  /* 0x18 */ be_u32 actor;
  /* 0x1C */ u8 _pad1C[0x20 - 0x1C];
};
static_assert(offsetof(BattleMember_t, actor) == 0x18);
REX_STATIC_ASSERT_SIZE(BattleMember_t, 0x20);

struct BattleGroup_t {
  /* 0x00 */ rex::kernel::GuestStdVector<BattleMember_t, rex::kernel::GuestStdVectorLayout::kWithAllocator> members;
};
static_assert(offsetof(BattleGroup_t, members) == 0x00);
REX_STATIC_ASSERT_SIZE(BattleGroup_t, 0x10);

struct BattleCommand_t {
  /* 0x00 */ rex::kernel::GuestStdVector<BattleGroup_t, rex::kernel::GuestStdVectorLayout::kWithAllocator> groups;
  /* 0x10 */ u8 _pad10[0x7C - 0x10];
};
static_assert(offsetof(BattleCommand_t, groups) == 0x00);
REX_STATIC_ASSERT_SIZE(BattleCommand_t, 0x7C);

struct BattleShape_t {
  /* 0x00 */ u8 _pad00[0x20];
  /* 0x20 */ be_u32 mode;
  /* 0x24 */ u8 _pad24[0x28 - 0x24];
  /* 0x28 */ be_u32 enabled;
};
static_assert(offsetof(BattleShape_t, mode) == 0x20);
static_assert(offsetof(BattleShape_t, enabled) == 0x28);

struct BattleTask_t {
  /* 0x000 */ u8 _pad000[0x074];
  /* 0x074 */ be_u32 combinedNum;
  /* 0x078 */ be_u32 partyHead; // chain PlyTask_t::nextParty
  /* 0x07C */ be_u32 enemyGroups;
  /* 0x080 */ be_u32 loadState;
  /* 0x084 */ be_f32 screenFade; // scales the alpha of the screen fade
  /* 0x088 */ u8 unk_0x088[0x094 - 0x088];
  /* 0x094 */ be_u32 phase;
  /* 0x098 */ be_u32 subPhase;
  /* 0x09C */ u8 unk_0x09C[0x0A8 - 0x09C];
  /* 0x0A8 */ be_f32 stepTime; // ticks, what the action steps count from
  /* 0x0AC */ u8 unk_0x0AC[0x10C - 0x0AC];
  /* 0x10C */ be_u32 gold;
  /* 0x110 */ u8 _pad110[0x118 - 0x110];
  /* 0x118 */ rex::kernel::GuestStdVector<BattleCommand_t, rex::kernel::GuestStdVectorLayout::kWithAllocator> commands;
  /* 0x128 */ u8 _pad128[0x158 - 0x128];
  /* 0x158 */ rex::kernel::GuestStdVector<rex::kernel::be_ptr<BattleCharaTask_t>,
                                          rex::kernel::GuestStdVectorLayout::kWithAllocator> actionOrder;
  /* 0x168 */ rex::kernel::GuestStdVector<rex::kernel::be_ptr<BattleCharaTask_t>,
                                          rex::kernel::GuestStdVectorLayout::kWithAllocator> charas;
  /* 0x178 */ u8 _pad178[0x1C0 - 0x178];
  /* 0x1C0 */ BattleSelection_t selection;
  /* 0x1DC */ u8 _pad1DC[0x1F8 - 0x1DC];
  /* 0x1F8 */ be_u32 actionStep;
  /* 0x1FC */ u8 _pad1FC[0x230 - 0x1FC];
  /* 0x230 */ be_u32 currentActor;
  /* 0x234 */ u8 _pad234[0x244 - 0x234];
  /* 0x244 */ be_u32 targetShape;
};
static_assert(offsetof(BattleTask_t, combinedNum) == 0x074);
static_assert(offsetof(BattleTask_t, partyHead) == 0x078);
static_assert(offsetof(BattleTask_t, enemyGroups) == 0x07C);
static_assert(offsetof(BattleTask_t, loadState) == 0x080);
static_assert(offsetof(BattleTask_t, screenFade) == 0x084);
static_assert(offsetof(BattleTask_t, phase) == 0x094);
static_assert(offsetof(BattleTask_t, subPhase) == 0x098);
static_assert(offsetof(BattleTask_t, stepTime) == 0x0A8);
static_assert(offsetof(BattleTask_t, gold) == 0x10C);
static_assert(offsetof(BattleTask_t, commands) == 0x118);
static_assert(offsetof(BattleTask_t, actionOrder) == 0x158);
static_assert(offsetof(BattleTask_t, charas) == 0x168);
static_assert(offsetof(BattleTask_t, selection) == 0x1C0);
static_assert(offsetof(BattleTask_t, actionStep) == 0x1F8);
static_assert(offsetof(BattleTask_t, currentActor) == 0x230);
static_assert(offsetof(BattleTask_t, targetShape) == 0x244);

// What PopUpTask__Create copies into the task it builds.
struct PopUpDesc_t {
  /* 0x00 */ be_u32 frame;
  /* 0x04 */ be_u32 delay;
  /* 0x08 */ be_f32 position[3];
  /* 0x14 */ be_f32 slide[3]; // screen units the popup eases out by
  /* 0x20 */ be_u32 color;
  /* 0x24 */ be_u32 text;
  /* 0x28 */ be_i32 value;
  /* 0x2C */ be_u32 kind;
  /* 0x30 */ be_u32 digitStyle;
};
REX_STATIC_ASSERT_SIZE(PopUpDesc_t, 0x34);
static_assert(offsetof(PopUpDesc_t, position) == 0x08);
static_assert(offsetof(PopUpDesc_t, color) == 0x20);
static_assert(offsetof(PopUpDesc_t, kind) == 0x2C);

// Kinds below this one are the word plates of BattlePlate.
constexpr u32 kPopUpNumber = 9;
constexpr u32 kPlateColor = 0xFFFFFFFF;

// One of the five places the engine's result code slides a popup to, the one
// up and to the right of the chara.
constexpr f32 kPopUpSlideX = 48.0f;
constexpr f32 kPopUpSlideY = -64.0f;

constexpr size_t kMaxCharas = 32;
constexpr u32 kGlowNoDelay = 0;

// The most gold the party can hold, which the result screen adds this to.
constexpr u64 kBattleGoldMax = 99999999;

constexpr u32 kLoadStateLoaded = 0;

// The step that draws one skill out of a list for the whole party, between the
// enemy groups of a chained battle.
constexpr u32 kActionStepSkillRoulette = 11;

constexpr size_t kMaxGroups = 16;
constexpr size_t kMaxEnemies = 64;
constexpr size_t kMembersPerGroup = 2;

// Engine status indices are the bit positions of CharaStatus. Everything except
// the flag word itself passes a status around as its index.
constexpr u32 kStatusIndexKnockedOut = 10;
static_assert(1u << kStatusIndexKnockedOut ==
              static_cast<u32>(CharaStatus::kKnockedOut));

// The effect step under way, which applies one row to one target. Its sites
// run in order inside one call, so the frame tells a nested or later call
// apart, and the entry site starts it clean whichever way the last one left.
struct EffectStep {
  u32 frame = 0;
  u32 row = 0;
  u32 target = 0;
  u32 source = 0;
  u32 kind = 0;
  bool staged = false;
  std::optional<i32> resistOverride;
  BattleDamage damage;
};

struct HostState {
  // Read by the console and the state readers off the engine thread, so the
  // address and the step it was taken in move together in one word.
  std::atomic<u64> captured{0};
  std::atomic<u32> gameStep{0};
  // The state holds at game over for as long as the screen is up, so the
  // publish rides the entry into it. One thread only, hence a plain bool.
  bool gameOverShown = false;
  // The skill each SKILL__TABLE__Use on the stack is running the effect of.
  std::vector<u32> skillsInUse;
  // The item each bdItemApplyEffects on the stack is running the effects of.
  std::vector<u32> itemsInUse;
  EffectStep effectStep;
};

std::optional<HostState> g_host;

constexpr u32 kStepShift = 32;

// The battle's step timer over the last update. The engine keeps one battle.
TickStep<1> g_stepTime;

// The timer counts one a tick. The skip button and a new step make it jump.
void RecordStepTime(const BattleTask_t &battle, f32 before) {
  const f32 after = battle.stepTime;
  g_stepTime.Record({before}, {after});
  // The other steps draw from the timer too, and are left alone.
  if (battle.actionStep != kActionStepSkillRoulette || after < before ||
      after > before + 1.0f)
    g_stepTime.Snap();
}

// The screen fades rise by up to 1/15 a tick and fall by up to 2/15. More is
// the start of another one.
constexpr f32 kScreenFadeMaxRise = 0.07f;
constexpr f32 kScreenFadeMaxFall = 0.14f;

TickStep<1> g_screenFade;

void RecordScreenFade(const BattleTask_t &battle, f32 before) {
  const f32 after = battle.screenFade;
  g_screenFade.Record({before}, {after});
  if (after > before + kScreenFadeMaxRise ||
      after < before - kScreenFadeMaxFall)
    g_screenFade.Snap();
}

BattleTask Captured() {
  if (!g_host)
    return {};
  // The manager is only valid while the battle view task is live.
  if (!Game::Get().BattleCameraTask()) {
    g_host->captured.store(0, std::memory_order_relaxed);
    return {};
  }
  // bdBattleSceneUpdate runs inside the engine step, before any host reader.
  // A capture from an earlier step means the battle scene no longer updates
  // (teardown) and the address must not be dereferenced.
  const u64 packed = g_host->captured.load(std::memory_order_relaxed);
  const u32 address = static_cast<u32>(packed);
  if (!address || static_cast<u32>(packed >> kStepShift) !=
                      g_host->gameStep.load(std::memory_order_relaxed))
    return {};
  return BattleTask(address);
}

// Safe with a DEAD or null address, which clears the capture.
void OnBattleManagerSeen(u32 address) {
  const u64 packed =
      BattleTask(address)
          ? (u64{g_host->gameStep.load(std::memory_order_relaxed)}
             << kStepShift) |
                address
          : 0;
  g_host->captured.store(packed, std::memory_order_relaxed);
}

bool ShowPopUp(u32 charaTask, const Chara &chara, u32 kind, i32 value,
               u32 color) {
  if (!charaTask)
    return false;
  rex::ppc::StackFrame frame;
  const auto desc = frame.Push<PopUpDesc_t>();
  const Vec3 at = chara.Position();
  desc->position[0] = at[0];
  desc->position[1] = at[1];
  desc->position[2] = at[2];
  desc->slide[0] = kPopUpSlideX;
  desc->slide[1] = kPopUpSlideY;
  desc->color = color;
  desc->value = value;
  desc->kind = kind;
  return PopUpTaskCreate(charaTask, desc.GetGuestAddress()) != 0;
}

// Every enemy reachable from the manager, in group then chain order.
std::vector<EneTask> EnemiesIn(const BattleTask &task) {
  std::vector<EneTask> out;
  size_t groups = 0;
  for (const Task &group : task.EnemyGroups()) {
    if (groups++ >= kMaxGroups)
      break;
    for (const EneTask &enemy : BattleTask::EnemiesOf(group)) {
      if (out.size() >= kMaxEnemies)
        break;
      out.push_back(enemy);
    }
  }
  return out;
}

// The enemy behind a battle params block, or an empty handle for anything
// else. The engine hands its status API the params rather than the task, and a
// party member has the same layout under it, so this uses the kind test the
// engine's own battle code uses.
EneTask EnemyFromParams(u32 params) {
  const Chara chara = Chara::FromParams(params);
  return chara.IsEnemy() ? EneTask::FromChara(chara) : EneTask();
}

// The party member behind the same block, or an empty handle. There is no
// mirror of the kind test here, because TemplateChara_Npc's constructor stamps
// an NPC with the same kind a party member carries. Roster membership is the
// positive test, and it reaches the battle because BattleCharaTask_Construct is
// handed the field PlyTask's own Chara rather than a battle-local copy.
PlyTask MemberFromParams(u32 params) {
  const PlyTask task = PlyTask::FromChara(Chara::FromParams(params));
  return Game::Get().FieldPlayerEntity().Roster().Contains(task.Address())
             ? task
             : PlyTask();
}

Chara CharaFromParams(u32 params) {
  if (!params)
    return {};
  if (const Chara chara = Chara::FromParams(params); chara.IsEnemy())
    return chara;
  if (const PlyTask member = MemberFromParams(params))
    return member.Chara();
  return {};
}

constexpr size_t kMaxSkillsInUse = 16;
constexpr i64 kMaxDamage = 0x7FFFFFFF;

constexpr size_t kMaxItemsInUse = 16;

constexpr u32 kEffectHPChange = 38;
constexpr u32 kElementNone = 1;
constexpr u32 kElementBits = 7;

// The resist the engine's element loop starts from before it keeps the lowest.
constexpr i32 kResistLoopStart = 200;

// bdSkillEffectApply's stack frame, from its r1. The value and the percent
// slots mirror their registers.
struct SkillEffectApplyFrame_t {
  /* 0x00 */ u8 unk_0x00[0x50];
  /* 0x50 */ be_i32 percent;
  /* 0x54 */ u8 unk_0x54[0x58 - 0x54];
  /* 0x58 */ be_i32 duration;
  /* 0x5C */ u8 unk_0x5C[0x90 - 0x5C];
  /* 0x90 */ be_i32 value;
};
static_assert(offsetof(SkillEffectApplyFrame_t, percent) == 0x50);
static_assert(offsetof(SkillEffectApplyFrame_t, duration) == 0x58);
static_assert(offsetof(SkillEffectApplyFrame_t, value) == 0x90);

BattleDamage DamageOf(const EffectStep &step) {
  BattleDamage damage;
  damage.owner = CharaFromParams(step.source);
  damage.target = CharaFromParams(step.target);
  damage.skill = g_host->skillsInUse.empty() ? 0 : g_host->skillsInUse.back();
  damage.kind = step.kind;
  const auto *row =
      step.row ? mem::try_at<const EffectRow_t>(step.row) : nullptr;
  if (!row)
    return damage;
  damage.effect = BattleEffect{static_cast<u32>(row->id),
                               static_cast<u32>(row->type),
                               static_cast<u32>(row->param),
                               static_cast<u32>(row->mode),
                               row->value,
                               row->rate,
                               row->duration};
  const u32 mask = static_cast<u32>(row->param);
  damage.elementMask = mask ? mask : kElementNone;
  return damage;
}

// The lowest stored resist among the elements of a mask, which is where the
// engine's own loop starts before the target's states adjust it.
std::optional<i32> StoredResist(const Chara &target, u32 elementMask) {
  if (!target)
    return std::nullopt;
  i32 lowest = kResistLoopStart;
  for (u32 bit = 0; bit < kElementBits; ++bit)
    if (elementMask & (1u << bit))
      lowest = std::min(lowest, target.ElementResist(bit));
  return lowest;
}

void OfferDamageStages(PPCRegister &value, PPCRegister &defense,
                       PPCRegister &percent, PPCRegister &critical,
                       PPCRegister &guard, u32 frame) {
  EffectStep &step = g_host->effectStep;
  if (step.frame != frame || step.staged)
    return;
  const LuaMods &mods = LuaMods::Get();
  if (!mods.HasHandlers(kLuaPreDamageAppliedEvent) &&
      !mods.HasHandlers(kLuaPostDamageAppliedEvent))
    return;
  const auto *row =
      step.row ? mem::try_at<const EffectRow_t>(step.row) : nullptr;
  if (!row || static_cast<u32>(row->type) != kEffectHPChange)
    return;

  BattleDamage &damage = step.damage;
  damage = DamageOf(step);
  damage.base =
      static_cast<i32>(std::clamp<i64>(-i64{value.s32}, 0, kMaxDamage));
  damage.defense = defense.s32;
  damage.percent = percent.s32;
  damage.criticalBonus = critical.s32;
  damage.guard = guard.f64;
  damage.resist = StoredResist(damage.target, damage.elementMask);

  const BattleDamage offered = damage;
  RunBattleDamage(damage);

  if (damage.base && damage.base != offered.base) {
    value.s64 = -i64{*damage.base};
    mem::try_store<i32>(frame + offsetof(SkillEffectApplyFrame_t, value),
                        value.s32);
  }
  if (damage.defense && damage.defense != offered.defense)
    defense.s64 = *damage.defense;
  if (damage.percent && damage.percent != offered.percent) {
    percent.s64 = *damage.percent;
    mem::try_store<i32>(
        frame + offsetof(SkillEffectApplyFrame_t, percent), percent.s32);
  }
  if (damage.criticalBonus && damage.criticalBonus != offered.criticalBonus)
    critical.s64 = *damage.criticalBonus;
  if (damage.guard && damage.guard != offered.guard)
    guard.f64 = static_cast<f32>(*damage.guard);
  if (damage.resist && damage.resist != offered.resist)
    step.resistOverride = damage.resist;
  step.staged = true;
}

void ApplyResistStage(PPCRegister &resist, u32 frame) {
  EffectStep &step = g_host->effectStep;
  if (!step.staged || step.frame != frame)
    return;
  if (step.resistOverride)
    resist.s64 = *step.resistOverride;
  step.damage.resist = resist.s32;
}

void NotePercentStage(u32 percent, u32 critical, u32 frame) {
  EffectStep &step = g_host->effectStep;
  if (!step.staged || step.frame != frame)
    return;
  step.damage.criticalBonus = static_cast<i32>(critical);
  step.damage.percent = static_cast<i32>(percent + critical);
}

void ReportDamage(i32 change, i32 critical, u32 target, u32 frame) {
  EffectStep step = std::exchange(g_host->effectStep, {});
  if (!LuaMods::Get().HasHandlers(kLuaPostDamageAppliedEvent))
    return;
  const bool known = step.frame == frame;
  BattleDamage damage;
  if (known && step.staged) {
    damage = step.damage;
  } else {
    if (change >= 0)
      return;
    if (!known) {
      step = {};
      step.target = target;
    }
    damage = DamageOf(step);
    damage.criticalBonus = critical;
  }
  damage.absorbed = change > 0;
  const i64 size = change < 0 ? -i64{change} : i64{change};
  damage.amount = static_cast<u32>(std::min(size, kMaxDamage));
  RunBattleDamageDealt(damage);
}

// Runs the function of an effect row written in Lua and leaves its result code
// in result. False for every other row, with every register as found.
bool ApplyLuaEffect(u32 type, u32 row, u32 target, u32 source, i32 value,
                    PPCRegister &result, u32 frame) {
  if (type != kEffectEngineTypeLua)
    return false;
  const auto *slot = mem::try_at<const EffectRow_t>(row);
  const i32 key = slot ? static_cast<i32>(slot->id) : 0;
  LuaEffectApply apply;
  apply.effect = key > static_cast<i32>(kEffectKeyBase)
                     ? static_cast<u32>(key) - kEffectKeyBase
                     : 0;
  apply.target = CharaFromParams(target);
  apply.source = CharaFromParams(source);
  apply.value = value;
  apply.duration =
      mem::try_field<i32>(frame, offsetof(SkillEffectApplyFrame_t, duration));
  apply.rate = slot ? static_cast<i32>(slot->rate) : 0;
  apply.skill = g_host->skillsInUse.empty() ? 0 : g_host->skillsInUse.back();
  apply.item = g_host->itemsInUse.empty() ? 0 : g_host->itemsInUse.back();
  apply.inBattle = static_cast<bool>(Game::Get().BattleCameraTask());
  result.u64 = RunLuaEffect(apply);
  return true;
}

} // namespace

u32 BattleShape::Mode() const {
  const auto *self = Self<BattleShape_t>();
  return self ? static_cast<u32>(self->mode) : 0;
}

bool BattleShape::Enabled() const {
  const auto *self = Self<BattleShape_t>();
  return self && static_cast<u32>(self->enabled) != 0;
}

u32 BattleMember::ActorAddress() const {
  const auto *self = Self<BattleMember_t>();
  return self ? static_cast<u32>(self->actor) : 0;
}

size_t BattleGroup::MemberCount() const {
  const auto *self = Self<BattleGroup_t>();
  return self ? std::min<size_t>(self->members.size(), kMembersPerGroup) : 0;
}

BattleMember BattleGroup::MemberAt(size_t i) const {
  const auto *self = Self<BattleGroup_t>();
  if (!self || i >= std::min<size_t>(self->members.size(), kMembersPerGroup))
    return {};
  return BattleMember(self->members.GetAddress(i));
}

size_t BattleCommand::GroupCount() const {
  const auto *self = Self<BattleCommand_t>();
  return self ? self->groups.size() : 0;
}

BattleGroup BattleCommand::GroupAt(size_t i) const {
  const auto *self = Self<BattleCommand_t>();
  if (!self || i >= self->groups.size())
    return {};
  return BattleGroup(self->groups.GetAddress(i));
}

void BattleTask::OnBattleGameStep() {
  g_host->gameStep.fetch_add(1, std::memory_order_relaxed);
}

void BattleTask::AttachTitle() {
  g_host.emplace();
}

void BattleTask::DetachTitle() {
  g_host.reset();
}

u32 BattleTask::CombinedNum() const {
  const auto *self = Self<BattleTask_t>();
  return self ? static_cast<u32>(self->combinedNum) : kNoPhase;
}

bool BattleTask::ResourcesLoaded() const {
  const auto *self = Self<BattleTask_t>();
  return self && static_cast<u32>(self->loadState) == kLoadStateLoaded;
}

u32 BattleTask::Phase() const {
  const auto *self = Self<BattleTask_t>();
  return self ? static_cast<u32>(self->phase) : kNoPhase;
}

u32 BattleTask::SubPhase() const {
  const auto *self = Self<BattleTask_t>();
  return self ? static_cast<u32>(self->subPhase) : kNoPhase;
}

u32 BattleTask::ActionStep() const {
  const auto *self = Self<BattleTask_t>();
  return self ? static_cast<u32>(self->actionStep) : kNoPhase;
}

Task BattleTask::CurrentActor() const {
  const auto *self = Self<BattleTask_t>();
  return Task(self ? static_cast<u32>(self->currentActor) : 0);
}

List<Task> BattleTask::EnemyGroups() const {
  const auto *self = Self<BattleTask_t>();
  return List<Task>(self ? static_cast<u32>(self->enemyGroups) : 0,
                    offsetof(EnePtyTask_t, next));
}

List<EneTask> BattleTask::EnemiesOf(const Task &group) {
  const auto *self = mem::try_at<const EnePtyTask_t>(group.Address());
  return self ? EneTask::GroupFrom(static_cast<u32>(self->enemyHead))
              : List<EneTask>();
}

size_t BattleTask::EnemyCount() const { return EnemiesIn(*this).size(); }

EneTask BattleTask::EnemyAt(size_t i) const {
  const std::vector<EneTask> enemies = EnemiesIn(*this);
  return i < enemies.size() ? enemies[i] : EneTask();
}

size_t BattleTask::CommandCount() const {
  const auto *self = Self<BattleTask_t>();
  return self ? self->commands.size() : 0;
}

BattleCommand BattleTask::CommandAt(size_t i) const {
  const auto *self = Self<BattleTask_t>();
  if (!self || i >= self->commands.size())
    return {};
  return BattleCommand(self->commands.GetAddress(i));
}

BattleShape BattleTask::TargetShape() const {
  const auto *self = Self<BattleTask_t>();
  return BattleShape(self ? static_cast<u32>(self->targetShape) : 0);
}

u32 BattleTask::SelectionAddress() const {
  const u32 address = Address();
  return address ? address + offsetof(BattleTask_t, selection) : 0;
}

u32 BattleTask::Gold() const {
  const auto *self = Self<BattleTask_t>();
  return self ? static_cast<u32>(self->gold) : 0;
}

bool BattleTask::AddGold(u32 amount) {
  auto *self = mem::try_at<BattleTask_t>(Address());
  if (!self)
    return false;
  const u64 total = u64{static_cast<u32>(self->gold)} + amount;
  self->gold = static_cast<u32>(std::min<u64>(total, kBattleGoldMax));
  return true;
}

Task BattleTask::CharaTask(const Chara &chara) const {
  const auto *self = mem::try_at<const BattleTask_t>(Address());
  if (!self || !chara)
    return {};
  const std::optional<rex::kernel::MemoryView> view = mem::view();
  if (!view)
    return {};
  const size_t count = std::min(self->charas.size(), kMaxCharas);
  for (size_t i = 0; i < count; ++i) {
    const auto *slot = self->charas.TryAt(i, *view);
    if (!slot)
      break;
    const u32 address = slot->GetAddress();
    const auto *task = mem::try_at<const BattleCharaTask_t>(address);
    if (task && static_cast<u32>(task->chara) == chara.Address())
      return Task(address);
  }
  return {};
}

bool BattleTask::ShowNumber(const Chara &chara, i32 number, u32 color) {
  return ShowPopUp(CharaTask(chara).Address(), chara, kPopUpNumber, number,
                   color);
}

bool BattleTask::ShowPlate(const Chara &chara, BattlePlate plate) {
  return ShowPopUp(CharaTask(chara).Address(), chara, static_cast<u32>(plate), 0,
                   kPlateColor);
}

bool BattleTask::Glow(const Chara &chara, BattleGlow glow) {
  const auto *task =
      mem::try_at<const BattleCharaTask_t>(CharaTask(chara).Address());
  const u32 control = task ? static_cast<u32>(task->motionControl) : 0;
  if (!control || !mem::try_at<u8>(control))
    return false;
  PushStationEffect(control, static_cast<u32>(glow), kGlowNoDelay);
  return true;
}

engine::BattleTask Game::BattleTask() const { return Captured(); }

} // namespace bd::engine

// BattleTask has no root global. The per-frame scene update is the one reliable
// place it appears as 'this', so the root is captured here.
REX_DETOUR(bdBattleSceneUpdate, void, (u32 battle)) {
  bd::engine::OnBattleManagerSeen(battle);
  const auto *self = bd::mem::at<const bd::engine::BattleTask_t>(battle);
  if (!self) {
    original(battle);
    return;
  }
  const f32 stepTime = self->stepTime;
  const f32 screenFade = self->screenFade;
  original(battle);
  bd::engine::RecordStepTime(*self, stepTime);
  bd::engine::RecordScreenFade(*self, screenFade);
}

// Draws the skill roulette and the screen fade from between two ticks.
REX_DETOUR(BattleTask__Draw, void, (u32 battle)) {
  auto *self = bd::mem::at<bd::engine::BattleTask_t>(battle);
  if (!self) {
    original(battle);
    return;
  }
  const bd::engine::DrawLoan<1> stepTime({&self->stepTime},
                                         bd::engine::g_stepTime);
  const bd::engine::DrawLoan<1> screenFade({&self->screenFade},
                                           bd::engine::g_screenFade);
  original(battle);
}

// Mirrors the scene state machine after each update, so the GAME OVER screen is
// caught the frame it comes up.
REX_DETOUR(ScriptManTask__Update, void, (u32 task)) {
  const bd::engine::ScriptManTask scene(task);
  original(task);
  const bool gameOver = scene.SceneState() == bd::engine::kSceneStateGameOver;
  // The GAME OVER screen reads Confirm and Cancel with no AnimeMenu.
  if (gameOver)
    bd::engine::MenuMouse::Get().MarkInputOwned(bd::engine::InputOwner::Menu);
  if (gameOver && !bd::engine::g_host->gameOverShown)
    bd::engine::Events::Publish(bd::engine::GameOverShown{});
  bd::engine::g_host->gameOverShown = gameOver;
}

// The EneTask append that ends every enemy spawn. The task is 0 on the
// allocation failure path, which still runs the append.
REX_MIDASM_HOOK(bdEnemySpawnLinkHook, (u32 enemy)) {
  const bd::engine::EneTask task(enemy);
  if (!task)
    return;
  bd::engine::Events::Publish(bd::engine::EnemySpawned{task.Address()});
}
REX_MIDASM_AT(bdEnemySpawnLinkHook, kbdEnemySpawnLinkHook, after, r3);

// The pointer to the ground attribute word of the ray hit under an enemy,
// which the next instruction loads to pick its idle motion. Ground with no
// attribute leaves it null, and the hook skips the load as for no ground hit.
REX_MIDASM_BRANCH(bdEnemyGroundAttributeHook, (u32 attributeVa)) {
  return attributeVa == 0;
}
REX_MIDASM_AT(bdEnemyGroundAttributeHook, kbdEnemyGroundAttributeHook, before,
              kbdEnemyGroundAttributeHook_Target, r11);

// Chara_AddStatus, which the whole title funnels a death through: the knocked
// out index is the one that also zeroes current HP. It is generic over every
// combatant, so MemberKO publishes from here rather than from the field, and
// the two events differ only in which side the block rebases to.
REX_DETOUR(Chara_AddStatus, void,
           (u32 params, i32 status, i32 value, i32 extra, u32 source)) {
  const bool killing =
      u32(status) == bd::engine::kStatusIndexKnockedOut &&
      !bd::engine::Chara::FromParams(params).HasStatus(
          bd::engine::CharaStatus::kKnockedOut);
  const bd::engine::EneTask enemy =
      killing ? bd::engine::EnemyFromParams(params) : bd::engine::EneTask{};
  const bd::engine::PlyTask member =
      killing && !enemy ? bd::engine::MemberFromParams(params)
                        : bd::engine::PlyTask{};

  original(params, status, value, extra, source);

  if (enemy)
    bd::engine::Events::Publish(bd::engine::EnemyKO{enemy.Address()});
  else if (member)
    bd::engine::Events::Publish(bd::engine::MemberKO{member.Address()});
}

// The effect call inside SKILL__TABLE__Use, bracketed so a loss of HP under
// it can name the skill.
REX_MIDASM_HOOK(bdSkillEffectBeginHook, (u32 skill)) {
  if (bd::engine::g_host->skillsInUse.size() >= bd::engine::kMaxSkillsInUse)
    bd::engine::g_host->skillsInUse.clear();
  bd::engine::g_host->skillsInUse.push_back(skill);
}
REX_MIDASM_AT(bdSkillEffectBeginHook, kbdSkillEffectBeginHook, before, r29);

REX_MIDASM_HOOK(bdSkillEffectEndHook, ()) {
  if (!bd::engine::g_host->skillsInUse.empty())
    bd::engine::g_host->skillsInUse.pop_back();
}
REX_MIDASM_AT(bdSkillEffectEndHook, kbdSkillEffectEndHook, before);

// The bdItemApplyEffects call of BattleCharaTask__ApplyActionToTarget and of
// bdItemUse, with the item id in r3.
REX_MIDASM_HOOK(bdItemEffectBeginHook, (u32 item)) {
  if (bd::engine::g_host->itemsInUse.size() >= bd::engine::kMaxItemsInUse)
    bd::engine::g_host->itemsInUse.clear();
  bd::engine::g_host->itemsInUse.push_back(item);
}
REX_MIDASM_AT(bdItemEffectBeginHook, kbdItemEffectBeginHook_1, before, r3);
REX_MIDASM_AT(bdItemEffectBeginHook, kbdItemEffectBeginHook_2, before, r3);

REX_MIDASM_HOOK(bdItemEffectEndHook, ()) {
  if (!bd::engine::g_host->itemsInUse.empty())
    bd::engine::g_host->itemsInUse.pop_back();
}
REX_MIDASM_AT(bdItemEffectEndHook, kbdItemEffectEndHook_1, before);
REX_MIDASM_AT(bdItemEffectEndHook, kbdItemEffectEndHook_2, before);

// The shared apply target of bdSkillEffectApply, after the chance roll and the
// mode stage, with the duration in the frame. The branch target is its
// epilogue.
REX_MIDASM_BRANCH(bdLuaEffectApplyHook,
                  (u32 type, u32 row, u32 target, u32 source, u32 value,
                   PPCRegister &r3, PPCContext &ctx)) {
  return bd::engine::ApplyLuaEffect(type, row, target, source,
                                    static_cast<i32>(value), r3,
                                    ctx.r1.u32 + rex::ppc::kRedZone);
}
REX_MIDASM_AT(bdLuaEffectApplyHook, kbdLuaEffectApplyHook, before,
              kbdLuaEffectApplyHook_Target, r4, r29, r17, r25, r20, r3, ctx);

// The effect step, once its arguments are in the registers that hold them
// for the whole call.
REX_MIDASM_HOOK(bdEffectStepBeginHook,
                (u32 row, u32 target, u32 source, u32 kind, PPCContext &ctx)) {
  bd::engine::EffectStep &step = bd::engine::g_host->effectStep;
  step = {};
  step.frame = ctx.r1.u32 + rex::ppc::kRedZone;
  step.row = row;
  step.target = target;
  step.source = source;
  step.kind = kind;
}
REX_MIDASM_AT(bdEffectStepBeginHook, kbdEffectStepBeginHook, before, r19, r17,
              r22, r26, ctx);

// Where the physical and the magic path of a formula row join, with the base
// value, the defense, the percent and the guard each in the register the
// engine reads next. The handlers run here, once for the hit.
REX_MIDASM_HOOK(bdDamageStagesHook,
                (PPCRegister &r20, PPCRegister &r30, PPCRegister &r18,
                 PPCRegister &r14, PPCRegister &f27, PPCContext &ctx)) {
  bd::engine::OfferDamageStages(r20, r30, r18, r14, f27,
                                ctx.r1.u32 + rex::ppc::kRedZone);
}
REX_MIDASM_AT(bdDamageStagesHook, kbdDamageStagesHook, before, r20, r30, r18,
              r14, f27, ctx);

// The effective element resist, just before the engine branches on it.
REX_MIDASM_HOOK(bdDamageResistHook, (PPCRegister &r31, PPCContext &ctx)) {
  bd::engine::ApplyResistStage(r31, ctx.r1.u32 + rex::ppc::kRedZone);
}
REX_MIDASM_AT(bdDamageResistHook, kbdDamageResistHook, before, r31, ctx);

REX_MIDASM_HOOK(bdDamagePercentHook,
                (u32 percent, u32 critical, PPCContext &ctx)) {
  bd::engine::NotePercentStage(percent, critical,
                                 ctx.r1.u32 + rex::ppc::kRedZone);
}
REX_MIDASM_AT(bdDamagePercentHook, kbdDamagePercentHook, before, r18, r14, ctx);

// The one call that adds a signed change to current HP.
REX_MIDASM_HOOK(bdDamageDealtHook,
                (PPCRegister &r20, PPCRegister &r14, u32 target,
                 PPCContext &ctx)) {
  bd::engine::ReportDamage(r20.s32, r14.s32, target,
                           ctx.r1.u32 + rex::ppc::kRedZone);
}
REX_MIDASM_AT(bdDamageDealtHook, kbdDamageDealtHook, after, r20, r14, r17, ctx);

// The one read of the action's skill id while a motion script timeline builds.
REX_MIDASM_HOOK(bdMotionScriptSkillTestHook, (PPCRegister &r11)) {
  if (const u32 stock = bd::engine::GameTables::Get().ScriptOf(r11.u32))
    r11.u64 = stock;
}
REX_MIDASM_AT(bdMotionScriptSkillTestHook, kbdMotionScriptSkillTestHook, after,
              r11);

// Reached only for battle event scenes with step id 76, which is a Corporeal
// special attack cinematic beginning and pack\summon\swNN.ipk loading.
REX_DETOUR(bdSummonPackLoad, void, (u32 scene)) {
  bd::engine::Events::Publish(bd::engine::SummonStarted{});
  original(scene);
}

// The engine rewrites the Explan description only from a pad Up or Down, so a
// cursor the pointer moved leaves it stale.
REX_DETOUR(Btl__Result__CateUnlockTask__Update, void, (u32 task)) {
  original(task);
  const auto *self = bd::mem::try_at<const bd::engine::CateUnlockTask_t>(task);
  if (!self || self->state != bd::engine::kCateUnlockPickingClass)
    return;
  const u32 list = self->classList;
  if (bd::engine::MenuMouse::Get().Moved(list))
    CateUnlockSetExplan(task);
}
