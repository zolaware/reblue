/**
 * @file    engine/script/imp_item_skill.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "engine/script/imp_item_skill.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <format>
#include <map>
#include <mutex>
#include <span>
#include <string>
#include <vector>

#include <rex/hash.h>
#include <rex/ppc/hook.h>

#include "core/cvar_table.h"
#include "core/logging.h"
#include "core/memory_helpers.h"
#include "engine/chara/field_player_entity.h"
#include "engine/chara/player.h"
#include "engine/d2anime/anime_mouse.h"
#include "engine/events.h"
#include "engine/frame_clock.h"
#include "engine/game.h"
#include "engine/db/game_tables.h"
#include "engine/item_save_data.h"
#include "engine/script/script_man_task.h"

REX_IMPORT(__imp__ImpItemSkill__ctor, ImpItemSkillCtor, u32(u32, u32));

namespace bd::engine {

namespace {

namespace addr {
constexpr u32 kImpItemSkillVtable = 0x8206DFCC;
} // namespace addr
constexpr u32 kImpItemSkillBytes = 0x140;
constexpr u32 kTaskReadyFlags = kTaskFlagInitialized | kTaskFlagHidden;

constexpr u64 kDestroyTimeoutTicks = 60;
constexpr u64 kReadyTimeoutTicks = 600;
constexpr u64 kStepLimit = 8000;
constexpr u64 kProgressLogTicks = 30;

constexpr std::array<u32, 4> kProbeSkills{1, 500, kBuiltinSkillFirst,
                                          kBuiltinSkillLast};
constexpr std::array<u32, 1> kProbeItems{1};

u32 ItemSkillWord(const ScriptManTask &task) {
  const auto *self = mem::try_at<const ScriptManTask_t>(task.Address());
  return self ? static_cast<u32>(self->itemSkill) : 0;
}

struct Probe {
  u32 id = 0;
  bool found = false;
};

struct MemberPicture {
  u32 slot = 0;
  u32 maxHP = 0;
  u32 maxMP = 0;
  CharaStats stats{};
  size_t passives = 0;
};

bool Found(const MirrorCollection &table, u32 id) {
  return static_cast<bool>(table.Get(id));
}

std::vector<Probe> Probes(const MirrorCollection &table,
                          std::span<const u32> ids) {
  std::vector<Probe> out;
  for (const u32 id : ids)
    out.push_back({id, Found(table, id)});
  return out;
}

std::string ProbeText(const std::vector<Probe> &probes) {
  std::string out;
  for (const Probe &probe : probes)
    out += std::format("{}{}={}", out.empty() ? "" : " ", probe.id,
                       probe.found ? "found" : "absent");
  return out.empty() ? std::string("none") : out;
}

std::string StatsText(const CharaStats &s) {
  return std::format("atk {} def {} hit {} matk {} mdef {} agi {}", s.attack,
                     s.defense, s.hitRate, s.magicAttack, s.magicDefense,
                     s.agility);
}

bool SameStats(const CharaStats &a, const CharaStats &b) {
  return a.attack == b.attack && a.defense == b.defense &&
         a.hitRate == b.hitRate && a.magicAttack == b.magicAttack &&
         a.magicDefense == b.magicDefense && a.agility == b.agility;
}

void LogWords(const char *when, const GameTables::TableWords &w) {
  REXBD_DEBUG("tables_reload: {} words item array=0x{:08X} fill={} "
              "capacity={} | skill array=0x{:08X} fill={} capacity={} | "
              "effect pool=0x{:08X} fill={}",
              when, w.itemArray, w.itemFill, w.itemCapacity, w.skillArray,
              w.skillFill, w.skillCapacity, w.effectPool, w.effectFill);
}

// The tables, the inventory and the party as one reload found them.
struct Picture {
  GameTables::TableWords words;
  size_t skills = 0;
  size_t items = 0;
  size_t effects = 0;
  std::vector<Probe> skillProbes;
  std::vector<Probe> itemProbes;
  std::vector<Probe> addedSkills;
  std::vector<Probe> addedEffects;
  u64 inventoryHash = 0;
  size_t inventoryUsed = 0;
  std::vector<MemberPicture> party;

  static Picture Take() {
    Picture picture;
    const GameTables &tables = GameTables::Get();
    picture.words = tables.Words();
    picture.skills = GameTables::SkillTable().Size();
    picture.items = GameTables::ItemTable().Size();
    picture.effects = GameTables::EffectTable().Size();
    picture.skillProbes = Probes(GameTables::SkillTable(), kProbeSkills);
    picture.itemProbes = Probes(GameTables::ItemTable(), kProbeItems);
    const std::vector<u32> addedSkills = tables.AddedSkillIds();
    const std::vector<u32> addedEffects = tables.AddedEffectIds();
    picture.addedSkills = Probes(GameTables::SkillTable(), addedSkills);
    picture.addedEffects = Probes(GameTables::EffectTable(), addedEffects);

    const ItemSaveData inventory = Game::Get().ItemSaveData();
    for (size_t slot = 0; slot < inventory.SlotCount(); ++slot) {
      const ItemSaveData::Item item = inventory.At(slot);
      picture.inventoryHash =
          rex::hash_combine(picture.inventoryHash, item.id, item.count);
      if (item.id)
        ++picture.inventoryUsed;
    }

    for (const PlyTask &ply : Game::Get().FieldPlayerEntity().Party()) {
      const Player member = ply.Chara();
      if (!member)
        continue;
      picture.party.push_back({member.SlotId(), member.MaxHP(),
                               member.MaxMP(), member.Stats(),
                               member.PassiveEffects().size()});
    }
    return picture;
  }

  void Log(const char *when) const {
    LogWords(when, words);
    REXBD_DEBUG("tables_reload: {} rows skill={} item={} effect={}", when,
                skills, items, effects);
    REXBD_DEBUG("tables_reload: {} skill lookups {}", when,
                ProbeText(skillProbes));
    REXBD_DEBUG("tables_reload: {} item lookups {}", when,
                ProbeText(itemProbes));
    REXBD_DEBUG("tables_reload: {} mod skill ids {}", when,
                ProbeText(addedSkills));
    REXBD_DEBUG("tables_reload: {} mod effect ids {}", when,
                ProbeText(addedEffects));
    REXBD_DEBUG("tables_reload: {} inventory hash 0x{:016X} used slots {}",
                when, inventoryHash, inventoryUsed);
    for (const MemberPicture &m : party)
      REXBD_DEBUG("tables_reload: {} member slot {} maxHP {} maxMP {} {} "
                  "passives {}",
                  when, m.slot, m.maxHP, m.maxMP, StatsText(m.stats),
                  m.passives);
  }
};

std::string ReloadBlocker() {
  if (!bd::cvars::Get().devmode.Get())
    return "devmode is off";
  const Game &game = Game::Get();
  if (game.Mode() != EngineMode::FieldActive)
    return std::format("the engine mode is {}, not FieldActive",
                       ToString(game.Mode()));
  if (game.BattleTask())
    return "a battle is running";
  if (MenuMouse::Get().MenuOwnsInput())
    return "a menu is open";
  if (std::string busy = ScriptManTask::FieldBlocker(); !busy.empty())
    return busy;

  const ScriptManTask sm = game.ScriptManTask();
  const Task child = sm.ItemSkill();
  if (!child)
    return "the table task is missing or already marked dead";
  if (child.Vtable() != addr::kImpItemSkillVtable)
    return std::format("the table task vtable is 0x{:08X}, not 0x{:08X}",
                       child.Vtable(), addr::kImpItemSkillVtable);
  const u32 flags = child.Flags();
  if ((flags & kTaskReadyFlags) != kTaskReadyFlags)
    return std::format("the table task is not ready, flags 0x{:08X}", flags);
  if (flags & kTaskDeadSentinel)
    return std::format("the table task carries dead bits, flags 0x{:08X}",
                       flags);
  if (child.NotifyParent().Address() != sm.Address())
    return "the table task owner word is not the script task";
  if (child.NotifyParentUID() != sm.UID())
    return "the table task owner serial is not the script task serial";
  if (!GameTables::Get().Words().Built())
    return "the table words are not all built";
  return {};
}

void ReloadGameTables() {
  GameTables::Get().Reload();
  Events::Publish(TablesReloaded{});
  REXBD_DEBUG("tables_reload: refreshed GameTables read state. The mirror "
              "collections read the live words and the patch layer was "
              "already current");
}

size_t Gained(const std::vector<Probe> &was, const std::vector<Probe> &now) {
  size_t count = 0;
  for (size_t i = 0; i < was.size() && i < now.size(); ++i)
    if (!was[i].found && now[i].found)
      ++count;
  return count;
}

size_t Unresolved(const std::vector<Probe> &now) {
  return static_cast<size_t>(std::count_if(
      now.begin(), now.end(), [](const Probe &p) { return !p.found; }));
}

bool SameProbes(const std::vector<Probe> &a, const std::vector<Probe> &b) {
  if (a.size() != b.size())
    return false;
  for (size_t i = 0; i < a.size(); ++i)
    if (a[i].id != b[i].id || a[i].found != b[i].found)
      return false;
  return true;
}

enum class ReloadPhase : u8 { Idle, WaitDestroy, WaitReady };

constexpr size_t kOutcomesKept = 16;

using Outcome = ImpItemSkill::TablesReloadOutcome;

struct ReloadState {
  std::mutex mutex; // serials, outcomes and blocker only
  u64 lastRequest = 0;
  std::map<u64, Outcome> outcomes;
  std::string blocker;
  std::atomic<bool> watching{false};
  ReloadPhase phase = ReloadPhase::Idle;
  u64 serial = 0;
  u32 manager = 0;
  u64 managerUID = 0;
  u32 oldTask = 0;
  u32 newTask = 0;
  u64 phaseTick = 0;
  u64 steps = 0;
  u32 lastFlags = 0;
  GameTables::TableWords lastWords;
  Picture before;

  void Publish(u64 request, Outcome::State state, std::string text) {
    std::scoped_lock lock(mutex);
    outcomes[request] = {state, std::move(text)};
    while (outcomes.size() > kOutcomesKept)
      outcomes.erase(outcomes.begin());
  }

  void Stop(const std::string &why) {
    REXBD_ERROR("tables_reload: STOPPED: {}", why);
    Publish(serial, Outcome::State::Failed, why);
    phase = ReloadPhase::Idle;
  }

  void Begin(u64 request) {
    const std::string refusal = ReloadBlocker();
    if (!refusal.empty()) {
      REXBD_WARN("tables_reload: refused: {}", refusal);
      Publish(request, Outcome::State::Refused, refusal);
      return;
    }
    serial = request;
    Publish(request, Outcome::State::Running, {});

    const ScriptManTask sm = Game::Get().ScriptManTask();
    Task child = sm.ItemSkill();
    manager = sm.Address();
    managerUID = sm.UID();
    oldTask = child.Address();
    phaseTick = TickCount();
    steps = 0;
    before = Picture::Take();

    REXBD_DEBUG("tables_reload: begin, script task 0x{:08X} table task "
                "0x{:08X} flags 0x{:08X} tick {}",
                manager, oldTask, child.Flags(), phaseTick);
    before.Log("before");

    child.Kill();
    REXBD_DEBUG("tables_reload: marked 0x{:08X} dead, the reaper destroys it "
                "in the next logic tick",
                oldTask);
    phase = ReloadPhase::WaitDestroy;
  }

  void Admit(u64 request) {
    if (phase != ReloadPhase::Idle) {
      REXBD_WARN("tables_reload: refused: a reload is already running");
      Publish(request, Outcome::State::Refused, "a reload is already running");
      return;
    }
    Begin(request);
  }

  bool ConstructTask(const ScriptManTask &sm) {
    const u32 memory = mem::TitleAlloc(kImpItemSkillBytes);
    if (!memory || !mem::readable(memory, kImpItemSkillBytes)) {
      Stop("the heap gave no usable memory for the table task");
      return false;
    }
    const u32 made = ImpItemSkillCtor(memory, sm.Address());
    if (!made) {
      Stop(std::format("the constructor returned 0 for memory 0x{:08X}",
                       memory));
      return false;
    }
    auto *self = mem::try_at<ScriptManTask_t>(sm.Address());
    if (!self) {
      Stop("the script task is no longer mapped");
      return false;
    }
    self->itemSkill = made;

    Task child(made);
    child.SetNotifyParent(sm);
    REXBD_DEBUG("tables_reload: constructed table task 0x{:08X} from memory "
                "0x{:08X}, size 0x{:X}, parent 0x{:08X}, owner 0x{:08X} "
                "serial 0x{:016X}, vtable 0x{:08X}, flags 0x{:08X}",
                made, memory, kImpItemSkillBytes, child.Parent().Address(),
                child.NotifyParent().Address(), child.NotifyParentUID(),
                child.Vtable(), child.Flags());
    if (child.Parent().Address() != sm.Address() ||
        child.Vtable() != addr::kImpItemSkillVtable ||
        child.NotifyParent().Address() != sm.Address() ||
        child.NotifyParentUID() != sm.UID()) {
      Stop("the new table task does not read back as linked to the script "
           "task");
      return false;
    }

    newTask = made;
    phaseTick = TickCount();
    lastFlags = ~0u;
    lastWords = {};
    phase = ReloadPhase::WaitReady;
    return true;
  }

  void Finish(u64 waited) {
    REXBD_DEBUG("tables_reload: table task ready after {} ticks", waited);

    size_t recalculated = 0;
    for (const PlyTask &ply : Game::Get().FieldPlayerEntity().Party()) {
      Player member = ply.Chara();
      if (!member)
        continue;
      member.Recalc();
      ++recalculated;
    }
    REXBD_DEBUG("tables_reload: recalculated {} party members", recalculated);

    ReloadGameTables();

    const Picture after = Picture::Take();
    after.Log("after");

    u32 failed = 0;
    const auto expect = [&failed](bool matched, const std::string &line) {
      if (matched) {
        REXBD_DEBUG("tables_reload: check ok: {}", line);
        return;
      }
      ++failed;
      REXBD_WARN("tables_reload: check FAILED: {}", line);
    };

    const size_t newSkills = Gained(before.addedSkills, after.addedSkills);
    const size_t newEffects = Gained(before.addedEffects, after.addedEffects);
    expect(after.words.Built(), "the table words are all built again");
    expect(after.skills == before.skills + newSkills,
           std::format("skill rows {} -> {}, expected {} with {} newly "
                       "resolved mod ids",
                       before.skills, after.skills, before.skills + newSkills,
                       newSkills));
    expect(after.items == before.items,
           std::format("item rows {} -> {}", before.items, after.items));
    expect(after.effects == before.effects + newEffects,
           std::format("effect rows {} -> {}, expected {} with {} newly "
                       "resolved mod ids",
                       before.effects, after.effects,
                       before.effects + newEffects, newEffects));
    expect(Unresolved(after.addedSkills) == 0,
           std::format("{} mod skill ids do not resolve",
                       Unresolved(after.addedSkills)));
    expect(Unresolved(after.addedEffects) == 0,
           std::format("{} mod effect ids do not resolve",
                       Unresolved(after.addedEffects)));
    expect(SameProbes(before.skillProbes, after.skillProbes),
           "built-in skill lookups agree with before");
    expect(SameProbes(before.itemProbes, after.itemProbes),
           "item lookups agree with before");
    expect(before.inventoryHash == after.inventoryHash &&
               before.inventoryUsed == after.inventoryUsed,
           std::format("inventory hash 0x{:016X} -> 0x{:016X}",
                       before.inventoryHash, after.inventoryHash));
    expect(before.party.size() == after.party.size(),
           std::format("party size {} -> {}", before.party.size(),
                       after.party.size()));
    for (const MemberPicture &was : before.party) {
      const auto now = std::find_if(
          after.party.begin(), after.party.end(),
          [&was](const MemberPicture &m) { return m.slot == was.slot; });
      if (now == after.party.end()) {
        expect(false, std::format("member slot {} is gone", was.slot));
        continue;
      }
      expect(was.maxHP == now->maxHP && was.maxMP == now->maxMP &&
                 SameStats(was.stats, now->stats) &&
                 was.passives == now->passives,
             std::format("member slot {} maxHP {} -> {} maxMP {} -> {} stats "
                         "[{}] -> [{}] passives {} -> {}",
                         was.slot, was.maxHP, now->maxHP, was.maxMP,
                         now->maxMP, StatsText(was.stats),
                         StatsText(now->stats), was.passives, now->passives));
    }

    if (failed == 0) {
      REXBD_INFO("tables_reload: RESULT matched expectations");
      Publish(serial, Outcome::State::Applied,
              std::format("tables rebuilt after {} ticks, skill rows {} -> "
                          "{}, effect rows {} -> {}",
                          waited, before.skills, after.skills, before.effects,
                          after.effects));
    } else {
      REXBD_ERROR("tables_reload: RESULT did not match expectations, {} "
                  "check(s) failed",
                  failed);
      Publish(serial, Outcome::State::Failed,
              std::format("the tables were rebuilt but {} check(s) failed, "
                          "see the log lines tables_reload: check FAILED",
                          failed));
    }
    phase = ReloadPhase::Idle;
  }

  void Step() {
    if (!TickDue())
      return;
    const u64 waited = TickCount() - phaseTick;
    const ScriptManTask sm = Game::Get().ScriptManTask();
    if (sm.Address() != manager || sm.UID() != managerUID) {
      Stop("the script task changed during the reload");
      return;
    }

    if (phase == ReloadPhase::WaitDestroy) {
      const u32 linked = ItemSkillWord(sm);
      if (linked) {
        if (waited >= kDestroyTimeoutTicks)
          Stop(std::format("task 0x{:08X} is still linked after {} ticks, "
                           "nothing was built",
                           linked, waited));
        else if (waited % kProgressLogTicks == 0)
          REXBD_DEBUG("tables_reload: waiting for the destroy, tick {}, link "
                      "0x{:08X}",
                      waited, linked);
        return;
      }
      const GameTables::TableWords words = GameTables::Get().Words();
      REXBD_DEBUG("tables_reload: destroyed after {} ticks, the link reads 0",
                  waited);
      LogWords("destroyed", words);
      if (!words.Empty()) {
        Stop("the link is 0 but the table words are not, nothing was built");
        return;
      }
      ConstructTask(sm);
      return;
    }

    const Task child = sm.ItemSkill();
    if (child.Address() != newTask) {
      Stop(std::format("the link reads 0x{:08X}, not the new task 0x{:08X}",
                       ItemSkillWord(sm), newTask));
      return;
    }
    const u32 flags = child.Flags();
    const GameTables::TableWords words = GameTables::Get().Words();
    if (flags != lastFlags || !(words == lastWords) ||
        waited % kProgressLogTicks == 0) {
      REXBD_DEBUG("tables_reload: waiting for the new task, tick {} flags "
                  "0x{:08X}",
                  waited, flags);
      LogWords("waiting", words);
    }
    lastFlags = flags;
    lastWords = words;

    if ((flags & kTaskReadyFlags) == kTaskReadyFlags) {
      Finish(waited);
      return;
    }
    if (waited >= kReadyTimeoutTicks)
      Stop(std::format("the new task is not ready after {} ticks, flags "
                       "0x{:08X}. The tables stay empty until the next load "
                       "from the title",
                       waited, flags));
  }
};

ReloadState g_reload;

} // namespace

u64 ImpItemSkill::ReloadTables() {
  u64 serial = 0;
  {
    std::scoped_lock lock(g_reload.mutex);
    serial = ++g_reload.lastRequest;
  }
  Game::Get().PostTask([serial] { g_reload.Admit(serial); }, StepPhase::After);
  REXBD_INFO("tables_reload: requested");
  return serial;
}

ImpItemSkill::TablesReloadOutcome ImpItemSkill::TablesReload(u64 request) {
  std::scoped_lock lock(g_reload.mutex);
  const auto found = g_reload.outcomes.find(request);
  return found == g_reload.outcomes.end() ? TablesReloadOutcome()
                                          : found->second;
}

std::string ImpItemSkill::TablesReloadBlocker() {
  std::scoped_lock lock(g_reload.mutex);
  return g_reload.blocker;
}

void ImpItemSkill::WatchTablesReload(bool on) {
  g_reload.watching.store(on);
  if (on)
    return;
  std::scoped_lock lock(g_reload.mutex);
  g_reload.blocker.clear();
}

void ImpItemSkill::PollTablesReload() {
  ReloadState &reload = g_reload;
  if (reload.phase == ReloadPhase::Idle) {
    if (reload.watching.load()) {
      std::string blocker = ReloadBlocker();
      std::scoped_lock lock(reload.mutex);
      reload.blocker = std::move(blocker);
    }
    return;
  }
  if (++reload.steps > kStepLimit) {
    reload.Stop("no logic tick ran in time");
    return;
  }
  reload.Step();
}

void ImpItemSkill::ResetHostState() {
  ReloadState &reload = g_reload;
  {
    std::scoped_lock lock(reload.mutex);
    reload.outcomes.clear();
    reload.blocker.clear();
  }
  reload.phase = ReloadPhase::Idle;
  reload.serial = 0;
  reload.manager = 0;
  reload.managerUID = 0;
  reload.oldTask = 0;
  reload.newTask = 0;
  reload.phaseTick = 0;
  reload.steps = 0;
  reload.lastFlags = 0;
  reload.lastWords = {};
  reload.before = Picture{};
}

} // namespace bd::engine
