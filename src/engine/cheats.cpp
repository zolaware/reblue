/**
 * @file    engine/cheats.cpp
 * @license BSD 3-Clause, see LICENSE
 */
#include "engine/cheats.h"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <vector>

#include <rex/ppc/hook.h>
#include <rex/setting.h>

#include "core/cvar_table.h"
#include "core/logging.h"
#include "core/mem.h"
#include "engine/achievements/achievements.h"
#include "engine/battle/battle_task.h"
#include "engine/battle/ene_task.h"
#include "engine/chara/chara.h"
#include "engine/chara/field_player_entity.h"
#include "engine/chara/player.h"
#include "engine/chara/ply_task.h"
#include "engine/db/game_tables.h"
#include "engine/events.h"
#include "engine/game/game.h"
#include "engine/save/item_save_data.h"

// The guest's own award-EXP entry point (0x823B3CD0 global, 0x823B3EF8 asia).
// It adds to the running total at chara+0x1B04 and then walks its own level-up
// loop until the surplus is spent, refusing to pass the max level table[0]
// names. Handing it the bonus beats storing the total ourselves: the levels
// land on the battle that earned them instead of the one after, which is what
// a bare write leaves behind.
REX_IMPORT(__imp__Player__AddExp, GuestAddExp, u32(u32, u32));

namespace bd::engine {
namespace {

// What ItemSaveData::SetGold clamps to, so pinning here writes what the guest
// would have stored rather than a value it has to correct.
constexpr u32 kGoldMax = 99999999u;

// What ItemSaveData::SetAt clamps a stack to, so pinning here writes a count
// the guest would have stored itself.
constexpr u32 kItemStackMax = 99u;

// Ceiling on the id sweep for "give all". Well past the ids the shipped item
// table uses, and the walk stops early once the inventory is full anyway.
constexpr u32 kMaxItemId = 4095u;

// Logic steps a fired grant stays lit before disarming: about half a second at
// the fixed 30Hz simulation rate. Long enough to see, short enough that the
// row is plainly a button rather than a setting.
constexpr u32 kGrantLitSteps = 15;

// EXP and class SP are read back as signed by the screens that print them, so
// a top-up allowed to run to the u32 ceiling shows up as a negative number.
// This sits far above anything a playthrough reaches and an order of magnitude
// below where the sign bit turns over.
constexpr u32 kProgressMax = 99999999u;

// Every class bit set.
constexpr u32 kAllClasses = (1u << kCharaClassCount) - 1u;

// Steps the reward award keeps retrying after the battle-end edge, at the
// fixed 30Hz simulation rate. Two seconds covers a guest that banks its
// rewards after the edge without reaching far enough to catch a chest opened
// on the way out.
constexpr u32 kSettleSteps = 60;

// Multipliers are offered as a short menu, but a console write can put
// anything in the setting, so both ends are held to something survivable.
constexpr i32 kMultMin = 1;
constexpr i32 kMultMax = 99;
constexpr i32 kStatBonusMax = 99999;

// Every non-grant cheat setting this module owns, paired with the Adopt that
// re-reads it into member state. One pair of tables drives Init's watches,
// AdoptCvars' re-read and ResetAll's list; the grant settings ride on
// kGrantEntries with AdoptGrants.
} // namespace

struct Cheats::SettingTables {
  struct BoolSettingEntry {
    rex::Setting<bool> bd::cvars::Table::*setting;
    void (Cheats::*adopt)();
  };
  static constexpr BoolSettingEntry kBoolSettings[] = {
      {&bd::cvars::Table::cheat_invincible, &Cheats::AdoptInvincible},
      {&bd::cvars::Table::cheat_infinite_mp, &Cheats::AdoptInfiniteMP},
      {&bd::cvars::Table::cheat_infinite_gold, &Cheats::AdoptInfiniteGold},
      {&bd::cvars::Table::cheat_status_immune, &Cheats::AdoptStatusImmune},
      {&bd::cvars::Table::cheat_unlock_classes, &Cheats::AdoptUnlockClasses},
      {&bd::cvars::Table::cheat_one_hit_kill, &Cheats::AdoptOneHitKill},
      {&bd::cvars::Table::cheat_infinite_medals, &Cheats::AdoptInfiniteMedals},
      {&bd::cvars::Table::cheat_infinite_items, &Cheats::AdoptInfiniteItems},
      {&bd::cvars::Table::cheat_give_all_items, &Cheats::AdoptGiveAllItems},
      {&bd::cvars::Table::cheat_unlock_achievements,
       &Cheats::AdoptUnlockAchievements},
      {&bd::cvars::Table::cheat_reset_achievements,
       &Cheats::AdoptResetAchievements},
  };

  struct IntSettingEntry {
    rex::Setting<i32> bd::cvars::Table::*setting;
    void (Cheats::*adopt)();
  };
  static constexpr IntSettingEntry kIntSettings[] = {
      {&bd::cvars::Table::cheat_attack_mult, &Cheats::AdoptAttackMult},
      {&bd::cvars::Table::cheat_magic_attack_mult,
       &Cheats::AdoptMagicAttackMult},
      {&bd::cvars::Table::cheat_defence_mult, &Cheats::AdoptDefenceMult},
      {&bd::cvars::Table::cheat_magic_defence_mult,
       &Cheats::AdoptMagicDefenceMult},
      {&bd::cvars::Table::cheat_agility_mult, &Cheats::AdoptAgilityMult},
      {&bd::cvars::Table::cheat_stat_bonus, &Cheats::AdoptStatBonus},
      {&bd::cvars::Table::cheat_exp_mult, &Cheats::AdoptExpMult},
      {&bd::cvars::Table::cheat_sp_mult, &Cheats::AdoptSpMult},
      {&bd::cvars::Table::cheat_gold_mult, &Cheats::AdoptGoldMult},
      {&bd::cvars::Table::cheat_medals_mult, &Cheats::AdoptMedalsMult},
  };
};

namespace {

// Each category grant is its own setting so the menu has a row to bind to.
struct GrantEntry {
  CheatItemCategory cat;
  rex::Setting<bool> bd::cvars::Table::*setting;
};
constexpr GrantEntry kGrantEntries[] = {
    {CheatItemCategory::kHeal, &bd::cvars::Table::cheat_give_heal},
    {CheatItemCategory::kUsable, &bd::cvars::Table::cheat_give_usable},
    {CheatItemCategory::kSpellbook, &bd::cvars::Table::cheat_give_spellbook},
    {CheatItemCategory::kArm, &bd::cvars::Table::cheat_give_arm},
    {CheatItemCategory::kFinger, &bd::cvars::Table::cheat_give_finger},
    {CheatItemCategory::kEar, &bd::cvars::Table::cheat_give_ear},
    {CheatItemCategory::kNeck, &bd::cvars::Table::cheat_give_neck},
    {CheatItemCategory::kChest, &bd::cvars::Table::cheat_give_chest},
    {CheatItemCategory::kValuable, &bd::cvars::Table::cheat_give_valuable},
};

// A derived stat, at its offset inside the params block the guest just wrote.
// Reads back what it computed and stores the product.
//
// The ceiling is far above any value the game produces and far below the point
// a u32 wraps, so a stat the menus print as signed can never come out negative
// even if this is handed a block it did not expect.
constexpr u32 kStatCeiling = 999999u;

bool ScaleStat(u32 paramsEA, size_t field, i32 mult) {
  const u32 va = paramsEA + static_cast<u32>(field);
  const u32 cur = mem::try_load<u32>(va);
  if (cur == 0)
    return false;
  const u64 scaled = static_cast<u64>(cur) * static_cast<u64>(mult);
  return mem::try_store<u32>(
      va, static_cast<u32>(std::min<u64>(scaled, u64(kStatCeiling))));
}

// now + (mult-1)*(now-before), saturated. The guest has already paid the
// base award, so only the remainder is owed.
u32 TopUp(u32 before, u32 now, i32 mult, u32 ceiling) {
  if (mult <= 1 || now <= before)
    return now;
  const u64 extra =
      static_cast<u64>(now - before) * static_cast<u64>(mult - 1);
  return static_cast<u32>(std::min<u64>(static_cast<u64>(now) + extra,
                                        static_cast<u64>(ceiling)));
}

} // namespace

bool CheatDiagEnabled() { return bd::cvars::Get().cheat_diag.Get(); }

Cheats &Cheats::Get() {
  static Cheats c;
  return c;
}

// ---- setting adoption ----

void Cheats::AdoptInvincible() {
  invincible_ = bd::cvars::Get().cheat_invincible.Get();
  toldInvincible_ = false;
}
void Cheats::AdoptInfiniteMP() {
  infiniteMP_ = bd::cvars::Get().cheat_infinite_mp.Get();
  toldInfiniteMP_ = false;
}
void Cheats::AdoptInfiniteGold() {
  infiniteGold_ = bd::cvars::Get().cheat_infinite_gold.Get();
  toldInfiniteGold_ = false;
}
void Cheats::AdoptStatusImmune() {
  statusImmune_ = bd::cvars::Get().cheat_status_immune.Get();
  toldStatusImmune_ = false;
}
void Cheats::AdoptUnlockClasses() {
  unlockClasses_ = bd::cvars::Get().cheat_unlock_classes.Get();
  toldUnlockClasses_ = false;
}
void Cheats::AdoptOneHitKill() {
  oneHitKill_ = bd::cvars::Get().cheat_one_hit_kill.Get();
}
void Cheats::AdoptAttackMult() {
  attackMult_ =
      std::clamp(bd::cvars::Get().cheat_attack_mult.Get(), kMultMin, kMultMax);
}
void Cheats::AdoptMagicAttackMult() {
  magicAttackMult_ = std::clamp(
      bd::cvars::Get().cheat_magic_attack_mult.Get(), kMultMin, kMultMax);
}
void Cheats::AdoptDefenceMult() {
  defenceMult_ =
      std::clamp(bd::cvars::Get().cheat_defence_mult.Get(), kMultMin, kMultMax);
}
void Cheats::AdoptMagicDefenceMult() {
  magicDefenceMult_ = std::clamp(
      bd::cvars::Get().cheat_magic_defence_mult.Get(), kMultMin, kMultMax);
}
void Cheats::AdoptAgilityMult() {
  agilityMult_ =
      std::clamp(bd::cvars::Get().cheat_agility_mult.Get(), kMultMin, kMultMax);
}
void Cheats::AdoptStatBonus() {
  statBonus_ =
      std::clamp(bd::cvars::Get().cheat_stat_bonus.Get(), 0, kStatBonusMax);
  toldStatBonus_ = false;
}
void Cheats::AdoptExpMult() {
  expMult_ =
      std::clamp(bd::cvars::Get().cheat_exp_mult.Get(), kMultMin, kMultMax);
}
void Cheats::AdoptSpMult() {
  spMult_ =
      std::clamp(bd::cvars::Get().cheat_sp_mult.Get(), kMultMin, kMultMax);
}
void Cheats::AdoptMedalsMult() {
  medalsMult_ =
      std::clamp(bd::cvars::Get().cheat_medals_mult.Get(), kMultMin, kMultMax);
}
void Cheats::AdoptInfiniteMedals() {
  infiniteMedals_ = bd::cvars::Get().cheat_infinite_medals.Get();
  toldInfiniteMedals_ = false;
}
void Cheats::AdoptInfiniteItems() {
  infiniteItems_ = bd::cvars::Get().cheat_infinite_items.Get();
  toldInfiniteItems_ = false;
}
void Cheats::AdoptGiveAllItems() {
  giveAllItems_ = bd::cvars::Get().cheat_give_all_items.Get();
  // Mirrors the setting rather than only arming on true, so turning it off --
  // by hand or from ResetAll -- cancels a queued fill. A lit bit means the
  // fill is already queued or running and its setting stays on until disarm,
  // so re-mirroring must not queue it again. Armed here, run from Apply: the
  // setting can change at the title, long before there is any save data to
  // write into.
  pendingGiveAll_ = giveAllItems_ && !(litGrants_ & (1u << 31));
}
void Cheats::AdoptGrants() {
  // Mirrors the settings rather than only arming on true, so turning a grant
  // off -- by hand or from ResetAll -- cancels its queued fill. A lit bit
  // means that category already has a fill queued or running and its setting
  // stays on until disarm, so re-mirroring it must not queue the fill again:
  // pressing two rows quickly would otherwise fire the first one twice. Armed
  // here, run from Apply, for the same reason GiveAllItems is: the row can be
  // set at the title with no save data to write into yet.
  auto &cvars = bd::cvars::Get();
  u32 pending = 0;
  for (u32 i = 0; i < std::size(kGrantEntries); ++i) {
    if ((cvars.*kGrantEntries[i].setting).Get())
      pending |= (1u << i);
  }
  pendingGrants_ = pending & ~litGrants_;
}

bool Cheats::Grant(CheatItemCategory c) const {
  auto &cvars = bd::cvars::Get();
  for (const auto &e : kGrantEntries)
    if (e.cat == c)
      return (cvars.*e.setting).Get();
  return false;
}

bool Cheats::SetGrant(CheatItemCategory c, bool v) {
  auto &cvars = bd::cvars::Get();
  for (const auto &e : kGrantEntries)
    if (e.cat == c)
      return (cvars.*e.setting).Set(v).has_value();
  return false;
}

void Cheats::AdoptUnlockAchievements() {
  unlockAchievements_ = bd::cvars::Get().cheat_unlock_achievements.Get();
  // Mirrors the setting so turning it off cancels a queued award; a lit bit
  // means the award is already queued or running and its setting stays on until
  // disarm, so re-mirroring must not queue it again.
  pendingAchievements_ = unlockAchievements_ && !(litGrants_ & (1u << 30));
}

bool Cheats::SetUnlockAchievements(bool v) {
  return bd::cvars::Get().cheat_unlock_achievements.Set(v).has_value();
}

void Cheats::AdoptResetAchievements() {
  resetAchievements_ = bd::cvars::Get().cheat_reset_achievements.Get();
  // Mirrors the setting so turning it off cancels a queued wipe; a lit bit
  // means the wipe is already queued or running and its setting stays on until
  // disarm, so re-mirroring must not queue it again.
  pendingResetAchv_ = resetAchievements_ && !(litGrants_ & (1u << 29));
}

bool Cheats::SetResetAchievements(bool v) {
  return bd::cvars::Get().cheat_reset_achievements.Set(v).has_value();
}

void Cheats::AdoptGoldMult() {
  goldMult_ =
      std::clamp(bd::cvars::Get().cheat_gold_mult.Get(), kMultMin, kMultMax);
}

bool Cheats::SetInvincible(bool v) {
  return bd::cvars::Get().cheat_invincible.Set(v).has_value();
}
bool Cheats::SetInfiniteMP(bool v) {
  return bd::cvars::Get().cheat_infinite_mp.Set(v).has_value();
}
bool Cheats::SetInfiniteGold(bool v) {
  return bd::cvars::Get().cheat_infinite_gold.Set(v).has_value();
}
bool Cheats::SetStatusImmune(bool v) {
  return bd::cvars::Get().cheat_status_immune.Set(v).has_value();
}
bool Cheats::SetUnlockClasses(bool v) {
  return bd::cvars::Get().cheat_unlock_classes.Set(v).has_value();
}
bool Cheats::SetOneHitKill(bool v) {
  return bd::cvars::Get().cheat_one_hit_kill.Set(v).has_value();
}
bool Cheats::SetAttackMult(i32 v) {
  return bd::cvars::Get().cheat_attack_mult.Set(v).has_value();
}
bool Cheats::SetMagicAttackMult(i32 v) {
  return bd::cvars::Get().cheat_magic_attack_mult.Set(v).has_value();
}
bool Cheats::SetDefenceMult(i32 v) {
  return bd::cvars::Get().cheat_defence_mult.Set(v).has_value();
}
bool Cheats::SetMagicDefenceMult(i32 v) {
  return bd::cvars::Get().cheat_magic_defence_mult.Set(v).has_value();
}
bool Cheats::SetAgilityMult(i32 v) {
  return bd::cvars::Get().cheat_agility_mult.Set(v).has_value();
}
bool Cheats::SetStatBonus(i32 v) {
  return bd::cvars::Get().cheat_stat_bonus.Set(v).has_value();
}
bool Cheats::SetExpMult(i32 v) {
  return bd::cvars::Get().cheat_exp_mult.Set(v).has_value();
}
bool Cheats::SetSpMult(i32 v) {
  return bd::cvars::Get().cheat_sp_mult.Set(v).has_value();
}
bool Cheats::SetGoldMult(i32 v) {
  return bd::cvars::Get().cheat_gold_mult.Set(v).has_value();
}
bool Cheats::SetMedalsMult(i32 v) {
  return bd::cvars::Get().cheat_medals_mult.Set(v).has_value();
}
bool Cheats::SetInfiniteMedals(bool v) {
  return bd::cvars::Get().cheat_infinite_medals.Set(v).has_value();
}
bool Cheats::SetInfiniteItems(bool v) {
  return bd::cvars::Get().cheat_infinite_items.Set(v).has_value();
}
bool Cheats::SetGiveAllItems(bool v) {
  return bd::cvars::Get().cheat_give_all_items.Set(v).has_value();
}

void Cheats::AdoptCvars() {
  for (const auto &entry : SettingTables::kBoolSettings)
    (this->*entry.adopt)();
  for (const auto &entry : SettingTables::kIntSettings)
    (this->*entry.adopt)();
  AdoptGrants();
}

void Cheats::ResetAll() {
  // Every cheat setting back to its default, so a value written from the
  // console is cleared along with the menu's. bd.cheat_diag stays put: it logs
  // this reset rather than being part of it.
  auto &cvars = bd::cvars::Get();
  for (const auto &entry : SettingTables::kBoolSettings)
    (void)(cvars.*entry.setting).Reset();
  for (const auto &entry : SettingTables::kIntSettings)
    (void)(cvars.*entry.setting).Reset();
  for (const auto &grant : kGrantEntries)
    (void)(cvars.*grant.setting).Reset();

  // A queued one-shot is cancelled with its setting: the Adopt mirror below
  // clears the pending flags, and a button mid-flash disarms now rather than
  // finishing it after the reset.
  litGrants_ = 0;
  litSteps_ = 0;

  AdoptCvars();
  BD_CHEAT_DIAG("[cheat-diag] reset_all: {} settings back to defaults",
                std::size(SettingTables::kBoolSettings) +
                    std::size(SettingTables::kIntSettings) +
                    std::size(kGrantEntries));
}

void Cheats::Init() {
  AdoptCvars();

  auto &cvars = bd::cvars::Get();
  for (const auto &entry : SettingTables::kBoolSettings) {
    watches_.push_back((cvars.*entry.setting).OnChange(
        [adopt = entry.adopt](const bool &) { (Cheats::Get().*adopt)(); }));
  }
  for (const auto &entry : SettingTables::kIntSettings) {
    watches_.push_back((cvars.*entry.setting).OnChange(
        [adopt = entry.adopt](const i32 &) { (Cheats::Get().*adopt)(); }));
  }
  for (const auto &grant : kGrantEntries) {
    watches_.push_back((cvars.*grant.setting).OnChange(
        [](const bool &) { Cheats::Get().AdoptGrants(); }));
  }

  // Subscriptions are permanent and callback-scoped, so the handles the bus
  // hands over are not kept: the snapshot holds scalars and character
  // addresses.
  Events::Subscribe<BattleStarted>(
      [](const BattleStarted &) { Cheats::Get().OnBattleStarted(); });
  Events::Subscribe<BattleEnded>(
      [](const BattleEnded &) { Cheats::Get().OnBattleEnded(); });
}

void Cheats::Shutdown() { watches_.clear(); }

void Cheats::DetachTitle() {
  preBattle_.clear();
  preGold_ = 0;
  preMedals_ = 0;
  armed_ = false;
  settleSteps_ = 0;
  litGrants_ = 0;
  litSteps_ = 0;
  toldInvincible_ = false;
  toldInfiniteMP_ = false;
  toldStatusImmune_ = false;
  toldUnlockClasses_ = false;
  toldStatBonus_ = false;
  toldInfiniteGold_ = false;
  toldInfiniteMedals_ = false;
  toldInfiniteItems_ = false;
}

// ---- per-step pins ----

bool Cheats::AnyPin() const {
  return invincible_ || infiniteMP_ || infiniteGold_ || statusImmune_ ||
         unlockClasses_ || oneHitKill_ || infiniteMedals_ || infiniteItems_ ||
         statBonus_ > 0;
}

void Cheats::Apply() {
  const auto &g = Game::Get();
  // A loader slot mid-state is a half-built save: the party walk cannot tell a
  // stale node from a live one there, and every accessor below would be
  // reading whatever the heap last held.
  if (!g.IsReady() || g.IsLoading())
    return;

  // The settle window runs even with every pin off, because a reward
  // multiplier is not a pin and owes its remainder regardless. It always runs
  // out rather than stopping at the first payment: EXP, SP and gold can bank
  // on different frames, and each payment moves its own snapshot, so a later
  // one pays from the updated value instead of being missed -- or doubled.
  if (settleSteps_ > 0) {
    --settleSteps_;
    AwardRewards();
    if (settleSteps_ == 0)
      armed_ = false;
  }

  // Ahead of the AnyPin gate: this is a one-shot action, not a pin, so it must
  // still run on a frame where every pin happens to be off. Sitting below that
  // early return is why selecting it alone did nothing and left the row On.
  if (pendingAchievements_) {
    pendingAchievements_ = false;
    Achievements::Get().UnlockAll();
    litGrants_ |= (1u << 30);
    litSteps_ = kGrantLitSteps;
  }

  if (pendingResetAchv_) {
    pendingResetAchv_ = false;
    Achievements::Get().LockAll();
    litGrants_ |= (1u << 29);
    litSteps_ = kGrantLitSteps;
  }

  if (pendingGiveAll_) {
    pendingGiveAll_ = false;
    FillInventory(CheatItemCategory::kNone);
    litGrants_ |= (1u << 31);
    litSteps_ = kGrantLitSteps;
  }

  if (pendingGrants_) {
    const u32 pending = pendingGrants_;
    pendingGrants_ = 0;
    for (u32 i = 0; i < std::size(kGrantEntries); ++i) {
      if (!(pending & (1u << i)))
        continue;
      FillInventory(kGrantEntries[i].cat);
      litGrants_ |= (1u << i);
    }
    litSteps_ = kGrantLitSteps;
  }

  // The disarm the press has been waiting on. Deferred rather than immediate
  // so the button reads as pressed for a beat; still automatic, because a row
  // left on would fire again from the profile on the next launch and overwrite
  // the bag every time the game starts.
  if (litSteps_ > 0 && --litSteps_ == 0 && litGrants_) {
    for (u32 i = 0; i < std::size(kGrantEntries); ++i)
      if (litGrants_ & (1u << i))
        SetGrant(kGrantEntries[i].cat, false);
    if (litGrants_ & (1u << 31))
      SetGiveAllItems(false);
    if (litGrants_ & (1u << 30))
      SetUnlockAchievements(false);
    if (litGrants_ & (1u << 29))
      SetResetAchievements(false);
    // The turn-offs above re-mirror the settings that are still on; drop any
    // bit that is lit so a row that just disarmed cannot queue itself again.
    pendingGrants_ &= ~litGrants_;
    litGrants_ = 0;
  }

  if (!AnyPin())
    return;

  if (invincible_ || infiniteMP_ || statusImmune_) {
    const auto party = g.FieldPlayerEntity().Party();
    if (party) {
      const size_t n = party.Size();
      for (size_t i = 0; i < n; ++i) {
        Player c = party.At(i).Chara();
        // Reviving is the game's own flow. Topping a knocked-out member's HP
        // up from here leaves the KO status bit set behind it, and the two
        // disagreeing is worse than the member staying down.
        if (!c || !c.IsAlive())
          continue;
        if (invincible_ && c.HP() < c.MaxHP()) {
          const u32 from = c.HP();
          if (c.SetHP(c.MaxHP()) && !toldInvincible_) {
            toldInvincible_ = true;
            BD_CHEAT_DIAG("[cheat-diag] invincible: slot {} HP {} -> {}",
                          c.SlotId(), from, c.MaxHP());
          }
        }
        if (infiniteMP_ && c.MP() < c.MaxMP()) {
          const u32 from = c.MP();
          if (c.SetMP(c.MaxMP()) && !toldInfiniteMP_) {
            toldInfiniteMP_ = true;
            BD_CHEAT_DIAG("[cheat-diag] infinite_mp: slot {} MP {} -> {}",
                          c.SlotId(), from, c.MaxMP());
          }
        }
        if (statusImmune_) {
          for (u32 r = 0; r < kCharaResistCount; ++r)
            c.SetStatusResist(static_cast<CharaResist>(r), kResistImmune);
          // Resistance stops the next application; it does nothing about one
          // already on the books, and the two turn counters tick under their
          // own status bits rather than under the flag word.
          if (c.StatusFlags() != 0) {
            const u32 had = c.StatusFlags();
            c.SetStatusFlags(0);
            if (!toldStatusImmune_) {
              toldStatusImmune_ = true;
              BD_CHEAT_DIAG(
                  "[cheat-diag] status_immune: slot {} cleared 0x{:X}",
                  c.SlotId(), had);
            }
          }
          if (c.ParalyzeTurns() != 0)
            c.SetParalyzeTurns(0);
          if (c.StunTurns() != 0)
            c.SetStunTurns(0);
        }
      }
    }
  }

  if (unlockClasses_ || statBonus_ > 0) {
    const auto roster = g.FieldPlayerEntity().Roster();
    if (roster) {
      const size_t n = roster.Size();
      const u32 bonus = static_cast<u32>(statBonus_);
      for (size_t i = 0; i < n; ++i) {
        Player c = roster.At(i).Chara();
        if (!c)
          continue;
        if (unlockClasses_ && c.UnlockedClasses() != kAllClasses) {
          const u32 had = c.UnlockedClasses();
          if (c.SetUnlockedClasses(kAllClasses) && !toldUnlockClasses_) {
            toldUnlockClasses_ = true;
            BD_CHEAT_DIAG(
                "[cheat-diag] unlock_classes: slot {} 0x{:X} -> 0x{:X}",
                c.SlotId(), had, kAllClasses);
          }
        }
        if (statBonus_ > 0) {
          for (u32 b = 0; b < kPermanentBonusCount; ++b) {
            const auto which = static_cast<PermanentBonus>(b);
            if (c.PermanentBonus(which) < bonus) {
              const u32 had = c.PermanentBonus(which);
              if (c.SetPermanentBonus(which, bonus) && !toldStatBonus_) {
                toldStatBonus_ = true;
                BD_CHEAT_DIAG(
                    "[cheat-diag] stat_bonus: slot {} bonus[{}] {} -> {}",
                    c.SlotId(), b, had, bonus);
              }
            }
          }
        }
      }
    }
  }

  if (oneHitKill_) {
    const auto b = g.BattleTask();
    // The manager handle is captured by the battle scene update once per step
    // and only trusted inside the step that produced it.
    if (b) {
      const size_t n = b.EnemyCount();
      for (size_t i = 0; i < n; ++i) {
        Enemy e = b.EnemyAt(i).Chara();
        // 1 rather than 0: the guest's own death path is what clears the
        // actor, awards the battle and ends the encounter, so the kill has to
        // come from a hit landing rather than from this write.
        if (e && e.IsAlive() && e.HP() > 1)
          e.SetHP(1);
      }
    }
  }

  if (infiniteItems_) {
    auto inv = g.ItemSaveData();
    if (inv) {
      // Topped up every step rather than restored on use, so a stack never
      // reaches zero in the first place: the guest clears a slot's id the
      // moment its count runs out, and a cleared slot has nothing left to
      // identify the item by.
      const size_t slots = inv.SlotCount();
      for (size_t s = 0; s < slots; ++s) {
        const auto it = inv.At(s);
        if (it.id == 0 || it.count >= kItemStackMax)
          continue;
        const u32 had = it.count;
        if (inv.SetAt(s, it.id, kItemStackMax) && !toldInfiniteItems_) {
          toldInfiniteItems_ = true;
          BD_CHEAT_DIAG(
              "[cheat-diag] infinite_items: slot {} item {} {} -> {}", s,
              it.id, had, kItemStackMax);
        }
      }
    }
  }

  if (infiniteMedals_) {
    auto inv = g.ItemSaveData();
    if (inv && inv.Medals() < ItemSaveData::kMedalsMax) {
      const u32 from = inv.Medals();
      if (inv.SetMedals(ItemSaveData::kMedalsMax) && !toldInfiniteMedals_) {
        toldInfiniteMedals_ = true;
        BD_CHEAT_DIAG("[cheat-diag] infinite_medals: {} -> {}", from,
                      ItemSaveData::kMedalsMax);
      }
    }
  }

  if (infiniteGold_) {
    auto inv = g.ItemSaveData();
    if (inv && inv.Gold() < kGoldMax) {
      const u32 from = inv.Gold();
      if (inv.SetGold(kGoldMax) && !toldInfiniteGold_) {
        toldInfiniteGold_ = true;
        BD_CHEAT_DIAG("[cheat-diag] infinite_gold: {} -> {}", from, kGoldMax);
      }
    }
  }
}

// ---- derived stats ----

// Walks the id space rather than a list: the record table is the only account
// of which ids exist, and ItemTable().Get(id) answers empty for the gaps. Stops
// at the last slot, so a table larger than the inventory fills it and no more.
void Cheats::FillInventory(CheatItemCategory only) {
  auto inv = Game::Get().ItemSaveData();
  if (!inv)
    return;
  const size_t slots = inv.SlotCount();
  const auto &itemTable = GameTables::ItemTable();

  // Adds rather than replaces. Writing from slot 0 meant a second grant sat on
  // top of the first, which is not what a row that says "+1" should do to a
  // bag you already filled.
  std::vector<bool> present(kCheatItemCategoryMaxId + 2, false);
  std::vector<size_t> freeSlots;
  for (size_t s = 0; s < slots; ++s) {
    const auto held = inv.At(s);
    if (held.id == 0)
      freeSlots.push_back(s);
    else if (held.id <= kCheatItemCategoryMaxId)
      present[held.id] = true;
  }

  size_t next = 0;
  u32 added = 0;
  u32 had = 0;
  bool full = false;
  for (u32 id = 1; id <= kMaxItemId; ++id) {
    if (!itemTable.Get(id))
      continue;
    const CheatItemCategory cat = CheatCategoryOf(id);
    // kNone covers both ids the sheet never classified and the ones it marks
    // abolished, which are the entries that read "Worthless Junk" in game.
    if (cat == CheatItemCategory::kNone)
      continue;
    if (only != CheatItemCategory::kNone && cat != only)
      continue;
    if (id <= kCheatItemCategoryMaxId && present[id]) {
      ++had;
      continue;
    }
    if (next >= freeSlots.size()) {
      full = true;
      break;
    }
    // One each, not a full stack: the row says "+1" and should mean it.
    // Infinite Items is the separate switch for holding stacks at 99.
    if (inv.SetAt(freeSlots[next], id, 1)) {
      ++next;
      ++added;
    }
  }

  BD_CHEAT_DIAG("[cheat-diag] give_items(cat={}): +{} new, {} already held, "
                "{} free slot(s) left{}",
                static_cast<u32>(only), added, had, freeSlots.size() - next,
                full ? " [FULL: no free slots]" : "");
}

void Cheats::ScaleBattleParams(u32 paramsEA) {
  if (!paramsEA)
    return;
  if (attackMult_ > 1)
    ScaleStat(paramsEA, offsetof(CharaBattleParams_t, attack), attackMult_);
  if (magicAttackMult_ > 1)
    ScaleStat(paramsEA, offsetof(CharaBattleParams_t, magicAttack),
              magicAttackMult_);
  if (defenceMult_ > 1)
    ScaleStat(paramsEA, offsetof(CharaBattleParams_t, defense), defenceMult_);
  if (magicDefenceMult_ > 1)
    ScaleStat(paramsEA, offsetof(CharaBattleParams_t, magicDefense),
              magicDefenceMult_);
  if (agilityMult_ > 1)
    ScaleStat(paramsEA, offsetof(CharaBattleParams_t, agility), agilityMult_);
}

// ---- per-fight rewards ----

void Cheats::OnBattleStarted() {
  armed_ = false;
  settleSteps_ = 0;
  preBattle_.clear();

  if (expMult_ <= 1 && spMult_ <= 1 && goldMult_ <= 1 && medalsMult_ <= 1)
    return;

  const auto &g = Game::Get();
  if (!g.IsReady())
    return;

  const auto roster = g.FieldPlayerEntity().Roster();
  if (roster) {
    const size_t n = roster.Size();
    preBattle_.reserve(n);
    for (size_t i = 0; i < n; ++i) {
      const Player c = roster.At(i).Chara();
      if (!c)
        continue;
      MemberSnapshot m;
      m.charaEA = c.Address();
      m.exp = c.Exp();
      // Every class, not just the active one: accessories in this game can
      // spread SP across classes, and a per-class diff catches that for free.
      for (u32 k = 0; k < kCharaClassCount; ++k)
        m.sp[k] = c.ClassSP(static_cast<CharaClass>(k));
      preBattle_.push_back(m);
    }
  }
  preGold_ = g.ItemSaveData().Gold();
  preMedals_ = g.ItemSaveData().Medals();
  armed_ = true;
}

void Cheats::OnBattleEnded() {
  if (!armed_)
    return;
  // The award usually lands before this edge, which publishes from the battle
  // camera destructor. Pay what is already banked and open the settle window
  // either way: EXP, SP and gold can land on different frames, so a payment at
  // the edge must not close it -- each one moves its own snapshot, so nothing
  // gets paid twice.
  AwardRewards();
  settleSteps_ = kSettleSteps;
}

bool Cheats::AwardRewards() {
  if (!armed_)
    return false;

  const auto &g = Game::Get();
  if (!g.IsReady() || g.IsLoading())
    return false;

  bool paid = false;

  if (expMult_ > 1 || spMult_ > 1) {
    const auto roster = g.FieldPlayerEntity().Roster();
    if (roster) {
      const size_t n = roster.Size();
      for (size_t i = 0; i < n; ++i) {
        Player c = roster.At(i).Chara();
        if (!c)
          continue;
        const u32 ea = c.Address();
        // Match on the character handle rather than the index: a battle can
        // add a member, which would shift every position after it.
        const auto it = std::find_if(
            preBattle_.begin(), preBattle_.end(),
            [ea](const MemberSnapshot &m) { return m.charaEA == ea; });
        if (it == preBattle_.end())
          continue;

        if (expMult_ > 1) {
          const u32 now = c.Exp();
          // Only the remainder: the guest has already paid the base award.
          const u64 bonus64 =
              now > it->exp
                  ? static_cast<u64>(now - it->exp) * u64(expMult_ - 1)
                  : 0ull;
          const u32 bonus =
              static_cast<u32>(std::min<u64>(bonus64, u64(kProgressMax)));
          if (bonus > 0) {
            const u32 chara = c.Address();
            const u32 before = now;
            const u32 ret = GuestAddExp(chara, bonus);
            const u32 after = c.Exp();
            BD_CHEAT_DIAG("[cheat-diag] exp slot {} chara=0x{:08X} snap={} "
                          "now={} bonus={} -> after={} ret={}",
                          c.SlotId(), chara, it->exp, before, bonus, after,
                          ret);
            // Re-read rather than assume: the call may have levelled, and the
            // snapshot has to move with it or the settle window pays twice.
            it->exp = after;
            paid = true;
          }
        }
        if (spMult_ > 1) {
          for (u32 k = 0; k < kCharaClassCount; ++k) {
            const auto cls = static_cast<CharaClass>(k);
            const u32 now = c.ClassSP(cls);
            const u32 want = TopUp(it->sp[k], now, spMult_, kProgressMax);
            if (want != now && c.SetClassSP(cls, want)) {
              BD_CHEAT_DIAG(
                  "[cheat-diag] sp slot {} class {} snap={} now={} -> after={}",
                  c.SlotId(), k, it->sp[k], now, want);
              it->sp[k] = want;
              paid = true;
            }
          }
        }
      }
    }
  }

  if (medalsMult_ > 1) {
    auto inv = g.ItemSaveData();
    if (inv) {
      const u32 now = inv.Medals();
      const u32 want =
          TopUp(preMedals_, now, medalsMult_, ItemSaveData::kMedalsMax);
      if (want != now && inv.SetMedals(want)) {
        BD_CHEAT_DIAG("[cheat-diag] medals snap={} now={} -> after={}",
                      preMedals_, now, want);
        preMedals_ = want;
        paid = true;
      }
    }
  }

  if (goldMult_ > 1) {
    auto inv = g.ItemSaveData();
    if (inv) {
      const u32 now = inv.Gold();
      const u32 want = TopUp(preGold_, now, goldMult_, kGoldMax);
      if (want != now && inv.SetGold(want)) {
        BD_CHEAT_DIAG("[cheat-diag] gold snap={} now={} -> after={}", preGold_,
                      now, want);
        preGold_ = want;
        paid = true;
      }
    }
  }

  // armed_ stays set until the settle window runs out in Apply(): a value can
  // still bank on a later frame, and its snapshot has moved with each payment.
  return paid;
}

} // namespace bd::engine
