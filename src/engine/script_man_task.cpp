/**
 * @file    engine/script_man_task.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#include "engine/script_man_task.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <format>
#include <map>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <rex/hash.h>
#include <rex/kernel/types/memory.h>
#include <rex/ppc/hook.h>
#include <rex/ppc/context.h>
#include <rex/ppc/midasm.h>
#include <rex/ppc/stack.h>
#include <rex/string/text.h>

#include "core/cvar_table.h"
#include "core/logging.h"
#include "core/memory_helpers.h"
#include "engine/battle_task.h"
#include "engine/d2anime/anime_input.h"
#include "engine/d2anime/anime_mouse.h"
#include "engine/chara.h"
#include "engine/events.h"
#include "engine/field_player_entity.h"
#include "engine/frame_clock.h"
#include "engine/game.h"
#include "engine/game_tables.h"
#include "engine/input/actions.h"
#include "engine/iss_event.h"
#include "engine/item_save_data.h"
#include "engine/lua/lua_mods.h"
#include "engine/sofdec_player.h"
#include "engine/state_layout.h"
#include "engine/virtual_buttons.h"

REX_IMPORT(__imp__bdScriptOpScreenFade, ScreenFade, void(u32, u32, f64, u32));
REX_IMPORT(__imp__bdFieldSceneLoadMap, FieldSceneLoadMap,
           u32(u32, u32, u32, u32));
REX_IMPORT(__imp__bdFieldPlacePlayerAtSpawn, FieldPlacePlayerAtSpawn,
           void(u32, u32, u32));
REX_IMPORT(__imp__bdScriptLoadAreaSounds, ScriptLoadAreaSounds,
           void(u32, u32));
REX_IMPORT(__imp__ScriptManTask__SetBGM, SetBGM,
           u32(u32, i32, f64, f64, f64, f64));
REX_IMPORT(__imp__ScriptManTask__PlayAreaBGM, PlayAreaBGM, void(u32));
REX_IMPORT(__imp__ImpItemSkill__ctor, ImpItemSkillCtor, u32(u32, u32));
REX_IMPORT(__imp__bdGetDiscForStage, GetDiscForStage, u32(u32, u32));

namespace bd::engine {

namespace addr {
// The rows of default_battlemap.csv, a vector the battle start searches.
inline constexpr u32 kDefaultBattleMaps = 0x82DEB9D8;
} // namespace addr

namespace {

enum class DiscLookup : u32 { kSwapStage = 0, kAnyStage = 1 };

struct DiscStage_t {
  /* 0x00 */ be_u32 category;
  /* 0x04 */ be_u32 combinedNum;
  /* 0x08 */ be_u32 chapter;
};
static_assert(offsetof(DiscStage_t, chapter) == 0x08);
REX_STATIC_ASSERT_SIZE(DiscStage_t, 0x0C);

struct BattleMapRow_t {
  /* 0x00 */ be_u32 category;
  /* 0x04 */ be_i32 combinedNum;
  /* 0x08 */ be_u32 map;
};
REX_STATIC_ASSERT_SIZE(BattleMapRow_t, 0x0C);

static_assert(sizeof(rex::kernel::GuestStdVector<
                     BattleMapRow_t,
                     rex::kernel::GuestStdVectorLayout::kWithAllocator>) ==
              0x10);

constexpr u32 kFallbackBattleMap = 4401;
constexpr u32 kMaxBattleMapRows = 4096;

bool g_battleLost = false;
u32 g_battleReturns = 0;

struct ScriptManTask_t {
  /* 0x000 */ u8 _pad000[0x510];
  /* 0x510 */ be_u32 areaState[80];
  /* 0x650 */ u8 _pad650[0x668 - 0x650];
  /* 0x668 */ be_u32 chapter;
  /* 0x66C */ u8 _pad66C[0x680 - 0x66C];
  /* 0x680 */ be_u32 windowOpen;
  /* 0x684 */ u8 _pad684[0x6A0 - 0x684];
  /* 0x6A0 */ be_u32 sceneState;
  /* 0x6A4 */ u8 _pad6A4[0x6F8 - 0x6A4];
  /* 0x6F8 */ be_u32 scriptVars;
  /* 0x6FC */ u8 _pad6FC[0x708 - 0x6FC];
  /* 0x708 */ be_u32 enemyZako;
  /* 0x70C */ be_u32 enemyBoss;
  /* 0x710 */ u8 _pad710[0x71C - 0x710];
  /* 0x71C */ be_u32 itemSkill;
  /* 0x720 */ be_u32 script;
  /* 0x724 */ u8 _pad724[0x77C - 0x724];
  /* 0x77C */ be_u32 miniMapTask;
  /* 0x780 */ u8 _pad780[0x798 - 0x780];
  /* 0x798 */ be_i32 bgmId;
  /* 0x79C */ u8 _pad79C[0x7AC - 0x79C];
  /* 0x7AC */ be_u32 bgmTask;
  /* 0x7B0 */ u8 _pad7B0[0x900 - 0x7B0];
  /* 0x900 */ be_u32 encounterMenuOpen;
  /* 0x904 */ be_f32 unk_0x904;
  /* 0x908 */ be_f32 unk_0x908;
  /* 0x90C */ be_f32 encounterBlend;
  /* 0x910 */ u8 _pad910[0x928 - 0x910];
  /* 0x928 */ be_u32 warpActive;
};
static_assert(offsetof(ScriptManTask_t, areaState) == 0x510);
static_assert(offsetof(ScriptManTask_t, chapter) == 0x668);
static_assert(offsetof(ScriptManTask_t, windowOpen) == 0x680);
static_assert(offsetof(ScriptManTask_t, sceneState) == 0x6A0);
static_assert(offsetof(ScriptManTask_t, scriptVars) == 0x6F8);
static_assert(offsetof(ScriptManTask_t, enemyZako) == 0x708);
static_assert(offsetof(ScriptManTask_t, enemyBoss) == 0x70C);
static_assert(offsetof(ScriptManTask_t, itemSkill) == 0x71C);
static_assert(offsetof(ScriptManTask_t, script) == 0x720);
static_assert(offsetof(ScriptManTask_t, miniMapTask) == 0x77C);
static_assert(offsetof(ScriptManTask_t, bgmId) == 0x798);
static_assert(offsetof(ScriptManTask_t, bgmTask) == 0x7AC);
static_assert(offsetof(ScriptManTask_t, encounterMenuOpen) == 0x900);
static_assert(offsetof(ScriptManTask_t, unk_0x904) == 0x904);
static_assert(offsetof(ScriptManTask_t, unk_0x908) == 0x908);
static_assert(offsetof(ScriptManTask_t, encounterBlend) == 0x90C);
static_assert(offsetof(ScriptManTask_t, warpActive) == 0x928);

struct Import_t {
  /* 0x000 */ u8 _pad000[0x184];
  /* 0x184 */ be_u32 rows;
  /* 0x188 */ u8 _pad188[0x18C - 0x188];
  /* 0x18C */ be_u32 rowCount;
};
static_assert(offsetof(Import_t, rows) == 0x184);
static_assert(offsetof(Import_t, rowCount) == 0x18C);

// The tail of a GameBgmTask that tells whether its sound bank loaded.
struct BGMPlayer_t {
  /* 0x00 */ u8 _pad00[0x6C];
  /* 0x6C */ be_u32 loadFailed;
};
static_assert(offsetof(BGMPlayer_t, loadFailed) == 0x6C);

struct BGMTask_t {
  /* 0x00 */ u8 _pad00[0x70];
  /* 0x70 */ be_u32 player;
};
static_assert(offsetof(BGMTask_t, player) == 0x70);

// The rows of the table that are sound effects stored in a music bank.
constexpr u32 kFirstSoundEffectBGM = 61;
constexpr u32 kLastSoundEffectBGM = 74;

// The frames the stock calls fade for, the gap between the old and the new
// bgm, and the volume.
constexpr f64 kBGMFadeFrames = 30.0;
constexpr f64 kBGMGapFrames = 0.0;
constexpr f64 kBGMVolume = 0.5;

constexpr i32 kBGMFadeOut = -1;
constexpr i32 kBGMCut = -2;

bool IsBGM(u32 id) {
  return id >= 1 && id <= kBGMTableCount &&
         (id < kFirstSoundEffectBGM || id > kLastSoundEffectBGM);
}

std::optional<ScriptManTask::BGM> ReadBGM(u32 id) {
  if (!IsBGM(id))
    return std::nullopt;
  const auto *row = mem::try_at<const BGMRecord_t>(
      GameTables::BGMTable().Get(id).Address());
  if (!row)
    return std::nullopt;
  std::string name = mem::cstr(row->cue);
  if (name.empty())
    return std::nullopt;
  return ScriptManTask::BGM{id, std::move(name)};
}

bool SameName(std::string_view a, std::string_view b) {
  return rex::string::utf8_equal_case(a, b);
}

// Music changes run on the engine thread from a Lua handler, which is the
// thread of ScriptManTask::Update. Only the field has the task live.
bool BGMReady(const ScriptManTask &task) {
  const Game &game = Game::Get();
  return task && game.FieldGameplayActive() && !game.BattleTask();
}

constexpr f64 kFadeFrames = 30.0;
constexpr u32 kFadeColorBlack = 0;
constexpr u32 kFadeTimeoutPolls = 600;

// The fourth argument of bdFieldSceneLoadMap, which places the player itself
// when nonzero. The camp warp places the player in a call of its own.
constexpr u32 kLoadMapNoPlacement = 0;

// The placement type the camp warp passes to bdFieldPlacePlayerAtSpawn.
constexpr u32 kPlaceAtSpawnEntry = 1;

constexpr u32 kAreaSoundsDefault = 0;

constexpr u32 kAreaDivisor = 100;
constexpr u32 kAreaWrap = 10000;

struct WarpTarget {
  std::string stem;
  u32 category = 0;
  u32 combinedNum = 0;
  u32 spawn = 0;
};

enum class WarpPhase : u8 { Idle, Fading };

struct WarpState {
  WarpPhase phase = WarpPhase::Idle;
  WarpTarget active;
  u32 polls = 0;
};

WarpState g_warp;

WarpState &Warp() { return g_warp; }

// The free movement combination from the RE notes: walking around the field
// with no script, scene event, movie, fade or battle running. Empty when free.
std::string FieldBusyReason() {
  const Game &game = Game::Get();
  if (!game.IsReady())
    return "the game is not ready";
  if (game.BattleCameraTask())
    return "a battle is running";
  if (game.IsLoading())
    return "a load is running";
  if (!game.FieldGameplayActive())
    return "not on the field";
  const ScriptManTask sm = game.ScriptManTask();
  if (!sm)
    return "no script task";
  if (sm.SceneState() != kSceneStateIdle)
    return "a scene transition is running";
  if (sm.Script().Busy())
    return "a script is running";
  if (!game.FieldPlayerEntity().HasControl())
    return "the player does not have control";
  if (IssEvent::AnyPlaying())
    return "a scene event is playing";
  if (SofdecPlayer::Playing())
    return "a movie is playing";
  return {};
}

bool AreaChanges(const Script &script, u32 category, u32 combinedNum) {
  return script.Category() != category ||
         (script.CombinedNum() / kAreaDivisor) % kAreaWrap !=
             (combinedNum / kAreaDivisor) % kAreaWrap;
}

void BeginWarp(WarpState &warp, const WarpTarget &target) {
  const ScriptManTask sm = Game::Get().ScriptManTask();
  ScreenFade(sm.Address(), kSceneStateFadeOut, kFadeFrames, kFadeColorBlack);
  warp.active = target;
  warp.polls = 0;
  warp.phase = WarpPhase::Fading;
}

void FinishWarp(WarpState &warp) {
  const auto drop = [&warp](const char *why) {
    REXBD_WARN("stage_warp dropped: {}", why);
    warp.phase = WarpPhase::Idle;
  };

  ScriptManTask sm = Game::Get().ScriptManTask();
  Script script = sm ? sm.Script() : Script();
  if (!sm || !script)
    return drop("the script task is gone");

  if (sm.SceneState() != kSceneStateFadeOutDone) {
    if (++warp.polls >= kFadeTimeoutPolls)
      drop("the fade never finished");
    return;
  }

  const WarpTarget &target = warp.active;
  const u32 task = sm.Address();
  if (AreaChanges(script, target.category, target.combinedNum))
    sm.ClearAreaState();
  script.SetNextStage(target.category, target.combinedNum);
  FieldSceneLoadMap(task, target.category, target.combinedNum,
                    kLoadMapNoPlacement);
  FieldPlacePlayerAtSpawn(task, kPlaceAtSpawnEntry, target.spawn);
  ScriptLoadAreaSounds(task, kAreaSoundsDefault);
  script.EnterWarpedState();
  sm.MarkWarpActive();

  REXBD_DEBUG("stage_warp: {} spawn {}", target.stem, target.spawn);
  warp.phase = WarpPhase::Idle;
}

void AdmitWarp(const WarpTarget &target) {
  WarpState &warp = Warp();
  if (warp.phase != WarpPhase::Idle) {
    REXBD_WARN("stage_warp: a warp is already in progress");
    return;
  }
  const std::string blocker = FieldBusyReason();
  if (!blocker.empty()) {
    REXBD_WARN("stage_warp refused: {}", blocker);
    return;
  }
  BeginWarp(warp, target);
}

MirrorRange EnemyRows(be_u32 ScriptManTask_t::*import) {
  const auto *task = mem::try_at<const ScriptManTask_t>(
      Game::Get().ScriptManTask().Address());
  const u32 table = task ? static_cast<u32>(task->*import) : 0;
  if (!table)
    return {};
  const auto *rows = mem::try_at<const be_u32>(
      table + static_cast<u32>(offsetof(Import_t, rows)));
  const auto *count = mem::try_at<const be_u32>(
      table + static_cast<u32>(offsetof(Import_t, rowCount)));
  if (!rows || !count)
    return {};
  return {static_cast<u32>(*rows), static_cast<u32>(*count)};
}

MirrorRange EnemyZakoRows() { return EnemyRows(&ScriptManTask_t::enemyZako); }
MirrorRange EnemyBossRows() { return EnemyRows(&ScriptManTask_t::enemyBoss); }

std::optional<std::string> EnemyDisplayName(const MirrorRecord &row) {
  const u32 id = row.Id();
  return GameTables::DisplayName(
      id >= kEnemyBossIdBase ? std::format("bs{:02}", id - kEnemyBossIdBase)
                             : std::format("em{:03}", id));
}

constexpr MirrorComputed kEnemyDisplayName{"display_name", EnemyDisplayName};

constexpr MirrorCollection kEnemyZako{"enemy_zako", kEnemyType, EnemyZakoRows,
                                      "number", "name", 0, kEnemyDisplayName};
constexpr MirrorCollection kEnemyBoss{"enemy_boss", kEnemyType, EnemyBossRows,
                                      "number", "name", kEnemyBossIdBase,
                                      kEnemyDisplayName};

constexpr u32 kImpItemSkillVtable = 0x8206DFCC;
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
};

enum class ReloadPhase : u8 { Idle, WaitDestroy, WaitReady };

constexpr size_t kOutcomesKept = 16;

struct ReloadState {
  std::mutex mutex; // serials, outcomes and blocker only
  u64 lastRequest = 0;
  std::map<u64, ScriptManTask::TablesReloadOutcome> outcomes;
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
};

ReloadState g_reload;

void PublishOutcome(u64 serial, ScriptManTask::TablesReloadOutcome::State state,
                    std::string text) {
  std::scoped_lock lock(g_reload.mutex);
  g_reload.outcomes[serial] = {state, std::move(text)};
  while (g_reload.outcomes.size() > kOutcomesKept)
    g_reload.outcomes.erase(g_reload.outcomes.begin());
}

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

Picture TakePicture() {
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
    picture.party.push_back({member.SlotId(), member.MaxHP(), member.MaxMP(),
                             member.Stats(), member.PassiveEffects().size()});
  }
  return picture;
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

void LogPicture(const char *when, const Picture &p) {
  LogWords(when, p.words);
  REXBD_DEBUG("tables_reload: {} rows skill={} item={} effect={}", when,
              p.skills, p.items, p.effects);
  REXBD_DEBUG("tables_reload: {} skill lookups {}", when,
              ProbeText(p.skillProbes));
  REXBD_DEBUG("tables_reload: {} item lookups {}", when,
              ProbeText(p.itemProbes));
  REXBD_DEBUG("tables_reload: {} mod skill ids {}", when,
              ProbeText(p.addedSkills));
  REXBD_DEBUG("tables_reload: {} mod effect ids {}", when,
              ProbeText(p.addedEffects));
  REXBD_DEBUG("tables_reload: {} inventory hash 0x{:016X} used slots {}", when,
              p.inventoryHash, p.inventoryUsed);
  for (const MemberPicture &m : p.party)
    REXBD_DEBUG("tables_reload: {} member slot {} maxHP {} maxMP {} {} "
                "passives {}",
                when, m.slot, m.maxHP, m.maxMP, StatsText(m.stats),
                m.passives);
}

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
  if (std::string busy = FieldBusyReason(); !busy.empty())
    return busy;

  const ScriptManTask sm = game.ScriptManTask();
  const Task child = sm.ItemSkill();
  if (!child)
    return "the table task is missing or already marked dead";
  if (child.Vtable() != kImpItemSkillVtable)
    return std::format("the table task vtable is 0x{:08X}, not 0x{:08X}",
                       child.Vtable(), kImpItemSkillVtable);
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

void StopReload(ReloadState &reload, const std::string &why) {
  REXBD_ERROR("tables_reload: STOPPED: {}", why);
  PublishOutcome(reload.serial, ScriptManTask::TablesReloadOutcome::State::Failed,
                 why);
  reload.phase = ReloadPhase::Idle;
}

void BeginReload(ReloadState &reload, u64 serial) {
  const std::string blocker = ReloadBlocker();
  if (!blocker.empty()) {
    REXBD_WARN("tables_reload: refused: {}", blocker);
    PublishOutcome(serial, ScriptManTask::TablesReloadOutcome::State::Refused,
                   blocker);
    return;
  }
  reload.serial = serial;
  PublishOutcome(serial, ScriptManTask::TablesReloadOutcome::State::Running,
                 {});

  const ScriptManTask sm = Game::Get().ScriptManTask();
  Task child = sm.ItemSkill();
  reload.manager = sm.Address();
  reload.managerUID = sm.UID();
  reload.oldTask = child.Address();
  reload.phaseTick = TickCount();
  reload.steps = 0;
  reload.before = TakePicture();

  REXBD_DEBUG("tables_reload: begin, script task 0x{:08X} table task 0x{:08X} "
              "flags 0x{:08X} tick {}",
              reload.manager, reload.oldTask, child.Flags(), reload.phaseTick);
  LogPicture("before", reload.before);

  child.Kill();
  REXBD_DEBUG("tables_reload: marked 0x{:08X} dead, the reaper destroys it in "
              "the next logic tick",
              reload.oldTask);
  reload.phase = ReloadPhase::WaitDestroy;
}

void AdmitReload(u64 serial) {
  if (g_reload.phase != ReloadPhase::Idle) {
    REXBD_WARN("tables_reload: refused: a reload is already running");
    PublishOutcome(serial, ScriptManTask::TablesReloadOutcome::State::Refused,
                   "a reload is already running");
    return;
  }
  BeginReload(g_reload, serial);
}

bool ConstructTask(ReloadState &reload, const ScriptManTask &sm) {
  const u32 memory = mem::TitleAlloc(kImpItemSkillBytes);
  if (!memory || !mem::try_at<u8>(memory) ||
      !mem::try_at<u8>(memory + kImpItemSkillBytes - 1)) {
    StopReload(reload, "the heap gave no usable memory for the table task");
    return false;
  }
  const u32 made = ImpItemSkillCtor(memory, sm.Address());
  if (!made) {
    StopReload(reload, std::format("the constructor returned 0 for memory "
                                   "0x{:08X}",
                                   memory));
    return false;
  }
  auto *self = mem::try_at<ScriptManTask_t>(sm.Address());
  if (!self) {
    StopReload(reload, "the script task is no longer mapped");
    return false;
  }
  self->itemSkill = made;

  Task child(made);
  child.SetNotifyParent(sm);
  REXBD_DEBUG("tables_reload: constructed table task 0x{:08X} from memory "
              "0x{:08X}, size 0x{:X}, parent 0x{:08X}, owner 0x{:08X} serial "
              "0x{:016X}, vtable 0x{:08X}, flags 0x{:08X}",
              made, memory, kImpItemSkillBytes, child.Parent().Address(),
              child.NotifyParent().Address(), child.NotifyParentUID(),
              child.Vtable(), child.Flags());
  if (child.Parent().Address() != sm.Address() ||
      child.Vtable() != kImpItemSkillVtable ||
      child.NotifyParent().Address() != sm.Address() ||
      child.NotifyParentUID() != sm.UID()) {
    StopReload(reload, "the new table task does not read back as linked to "
                       "the script task");
    return false;
  }

  reload.newTask = made;
  reload.phaseTick = TickCount();
  reload.lastFlags = ~0u;
  reload.lastWords = {};
  reload.phase = ReloadPhase::WaitReady;
  return true;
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

void FinishReload(ReloadState &reload, u64 waited) {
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

  const Picture &before = reload.before;
  const Picture after = TakePicture();
  LogPicture("after", after);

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
    PublishOutcome(reload.serial,
                   ScriptManTask::TablesReloadOutcome::State::Applied,
                   std::format("tables rebuilt after {} ticks, skill rows {} "
                               "-> {}, effect rows {} -> {}",
                               waited, before.skills, after.skills,
                               before.effects, after.effects));
  } else {
    REXBD_ERROR("tables_reload: RESULT did not match expectations, {} "
                "check(s) failed",
                failed);
    PublishOutcome(reload.serial,
                   ScriptManTask::TablesReloadOutcome::State::Failed,
                   std::format("the tables were rebuilt but {} check(s) "
                               "failed, see the log lines tables_reload: "
                               "check FAILED",
                               failed));
  }
  reload.phase = ReloadPhase::Idle;
}

void StepReload(ReloadState &reload) {
  if (!TickDue())
    return;
  const u64 waited = TickCount() - reload.phaseTick;
  const ScriptManTask sm = Game::Get().ScriptManTask();
  if (sm.Address() != reload.manager || sm.UID() != reload.managerUID) {
    StopReload(reload, "the script task changed during the reload");
    return;
  }

  if (reload.phase == ReloadPhase::WaitDestroy) {
    const u32 linked = ItemSkillWord(sm);
    if (linked) {
      if (waited >= kDestroyTimeoutTicks)
        StopReload(reload,
                   std::format("task 0x{:08X} is still linked after {} "
                               "ticks, nothing was built",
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
      StopReload(reload, "the link is 0 but the table words are not, nothing "
                         "was built");
      return;
    }
    ConstructTask(reload, sm);
    return;
  }

  const Task child = sm.ItemSkill();
  if (child.Address() != reload.newTask) {
    StopReload(reload, std::format("the link reads 0x{:08X}, not the new "
                                   "task 0x{:08X}",
                                   ItemSkillWord(sm), reload.newTask));
    return;
  }
  const u32 flags = child.Flags();
  const GameTables::TableWords words = GameTables::Get().Words();
  if (flags != reload.lastFlags || !(words == reload.lastWords) ||
      waited % kProgressLogTicks == 0) {
    REXBD_DEBUG("tables_reload: waiting for the new task, tick {} flags "
                "0x{:08X}",
                waited, flags);
    LogWords("waiting", words);
  }
  reload.lastFlags = flags;
  reload.lastWords = words;

  if ((flags & kTaskReadyFlags) == kTaskReadyFlags) {
    FinishReload(reload, waited);
    return;
  }
  if (waited >= kReadyTimeoutTicks)
    StopReload(reload, std::format("the new task is not ready after {} ticks, "
                                   "flags 0x{:08X}. The tables stay empty "
                                   "until the next load from the title",
                                   waited, flags));
}

} // namespace

const MirrorCollection &ScriptManTask::EnemyZako() { return kEnemyZako; }
const MirrorCollection &ScriptManTask::EnemyBoss() { return kEnemyBoss; }

u32 ScriptManTask::Chapter() const {
  const auto *self = Self<ScriptManTask_t>();
  return self ? static_cast<u32>(self->chapter) : 0;
}

u32 ScriptManTask::DiscAt(u32 category, u32 combinedNum, u32 chapter) {
  rex::ppc::StackFrame frame;
  const auto stage = frame.Push<DiscStage_t>();
  stage->category = category;
  stage->combinedNum = combinedNum;
  stage->chapter = chapter;
  return GetDiscForStage(static_cast<u32>(DiscLookup::kAnyStage),
                         stage.GetGuestAddress());
}

u32 ScriptManTask::Disc() const {
  if (!*this)
    return 0;
  const engine::Script script = Script();
  return DiscAt(script.Category(), script.CombinedNum(), Chapter());
}

u32 ScriptManTask::SceneState() const {
  const auto *self = Self<ScriptManTask_t>();
  return self ? static_cast<u32>(self->sceneState) : kSceneStateNone;
}

engine::Script ScriptManTask::Script() const {
  const auto *self = Self<ScriptManTask_t>();
  return engine::Script(self ? static_cast<u32>(self->script) : 0);
}

engine::ScriptVars ScriptManTask::Vars() const {
  const auto *self = Self<ScriptManTask_t>();
  return engine::ScriptVars(self ? static_cast<u32>(self->scriptVars) : 0);
}

engine::MiniMapTask ScriptManTask::MiniMap() const {
  const auto *self = Self<ScriptManTask_t>();
  return engine::MiniMapTask(self ? static_cast<u32>(self->miniMapTask) : 0);
}

std::optional<ScriptManTask::BGM> ScriptManTask::BGMById(u32 id) {
  return ReadBGM(id);
}

std::optional<ScriptManTask::BGM>
ScriptManTask::BGMNamed(std::string_view name) {
  for (u32 id = 1; id <= kBGMTableCount; ++id) {
    std::optional<BGM> bgm = ReadBGM(id);
    if (bgm && SameName(bgm->name, name))
      return bgm;
  }
  return std::nullopt;
}

std::optional<ScriptManTask::BGM> ScriptManTask::CurrentBGM() const {
  const auto *self = Self<ScriptManTask_t>();
  if (!self)
    return std::nullopt;
  const i32 bgmId = self->bgmId;
  if (bgmId < 0 || !self->bgmTask)
    return std::nullopt;
  const auto *task = mem::try_at<const BGMTask_t>(self->bgmTask);
  const auto *player =
      task ? mem::try_at<const BGMPlayer_t>(task->player) : nullptr;
  if (!player || player->loadFailed)
    return std::nullopt;
  return ReadBGM(static_cast<u32>(bgmId) + 1);
}

std::optional<ScriptManTask::BGM> ScriptManTask::MapBGM() const {
  return ReadBGM(Script().AreaBGM());
}

bool ScriptManTask::PlayBGM(u32 id) {
  if (!BGMReady(*this) || !IsBGM(id))
    return false;
  SetBGM(Address(), static_cast<i32>(id - 1), kBGMFadeFrames, kBGMFadeFrames,
         kBGMGapFrames, kBGMVolume);
  return true;
}

bool ScriptManTask::StopBGM(bool immediately) {
  if (!BGMReady(*this))
    return false;
  SetBGM(Address(), immediately ? kBGMCut : kBGMFadeOut, kBGMFadeFrames,
         kBGMFadeFrames, kBGMGapFrames, kBGMVolume);
  return true;
}

bool ScriptManTask::RestoreBGM() {
  if (!BGMReady(*this))
    return false;
  PlayAreaBGM(Address());
  return true;
}

u32 ScriptManTask::BattleMap() const {
  const engine::Script script = Script();
  const auto *rows = mem::try_at<const rex::kernel::GuestStdVector<
      BattleMapRow_t, rex::kernel::GuestStdVectorLayout::kWithAllocator>>(
      addr::kDefaultBattleMaps);
  if (!script || !rows || !rows->first.GetAddress())
    return kFallbackBattleMap;
  const u32 category = script.Category();
  const u32 combinedNum = script.CombinedNum();
  const size_t count = std::min<size_t>(rows->size(), kMaxBattleMapRows);
  for (size_t n = 0; n < count; ++n) {
    const auto *row = rows->TryAt(n);
    if (!row)
      break;
    if (static_cast<u32>(row->category) == category &&
        static_cast<u32>(row->combinedNum) == combinedNum)
      return row->map;
  }
  return kFallbackBattleMap;
}

bool ScriptManTask::BattleLost() { return g_battleLost; }

bool ScriptManTask::IsFieldFree() {
  if (!FieldBusyReason().empty())
    return false;
  const auto *task = mem::try_at<const ScriptManTask_t>(
      Game::Get().ScriptManTask().Address());
  const auto *busy = addr::kGmkWindowBusy.TryGetHost();
  return task && task->windowOpen == 0 && busy && *busy == 0;
}

u32 ScriptManTask::BattleReturns() { return g_battleReturns; }

void ScriptManTask::ClearAreaState() {
  auto *self = Self<ScriptManTask_t>();
  if (!self)
    return;
  for (be_u32 &word : self->areaState)
    word = 0u;
}

void ScriptManTask::MarkWarpActive() {
  auto *self = Self<ScriptManTask_t>();
  if (!self)
    return;
  self->warpActive = 1u;
  self->encounterMenuOpen = 0u;
  self->unk_0x904 = 0.0f;
  self->unk_0x908 = 0.0f;
  self->encounterBlend = 0.0f;
}

void ScriptManTask::RequestWarp(std::string_view stem, u32 spawn) {
  AreaCategory category = AreaCategory::Bg;
  u32 combinedNum = 0;
  switch (Script::ParseName(stem, category, combinedNum)) {
  case StemResult::Ok:
    break;
  case StemResult::Unsupported:
    REXBD_WARN("stage_warp: '{}' is a cube, world, event or battle stage and "
               "is not supported yet",
               stem);
    return;
  case StemResult::Malformed:
    REXBD_WARN("stage_warp: '{}' is not a stem. Use bgNN_NN, dgNN_NN or "
               "biNNxNN",
               stem);
    return;
  }

  Game::Get().PostTask(
      [target = WarpTarget{std::string(stem), static_cast<u32>(category),
                           combinedNum, spawn}] { AdmitWarp(target); },
      StepPhase::Before);
}

Task ScriptManTask::ItemSkill() const { return Task(ItemSkillWord(*this)); }

u64 ScriptManTask::ReloadTables() {
  u64 serial = 0;
  {
    std::scoped_lock lock(g_reload.mutex);
    serial = ++g_reload.lastRequest;
  }
  Game::Get().PostTask([serial] { AdmitReload(serial); }, StepPhase::After);
  REXBD_INFO("tables_reload: requested");
  return serial;
}

ScriptManTask::TablesReloadOutcome ScriptManTask::TablesReload(u64 request) {
  std::scoped_lock lock(g_reload.mutex);
  const auto found = g_reload.outcomes.find(request);
  return found == g_reload.outcomes.end() ? TablesReloadOutcome()
                                          : found->second;
}

std::string ScriptManTask::TablesReloadBlocker() {
  std::scoped_lock lock(g_reload.mutex);
  return g_reload.blocker;
}

void ScriptManTask::WatchTablesReload(bool on) {
  g_reload.watching.store(on);
  if (on)
    return;
  std::scoped_lock lock(g_reload.mutex);
  g_reload.blocker.clear();
}

void ScriptManTask::PollTablesReload() {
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
    StopReload(reload, "no logic tick ran in time");
    return;
  }
  StepReload(reload);
}

void ScriptManTask::PollWarp() {
  WarpState &warp = Warp();
  if (warp.phase == WarpPhase::Fading)
    FinishWarp(warp);
}

void ScriptManTask::ResetHostState() {
  g_battleLost = false;
  g_battleReturns = 0;
  g_warp = WarpState{};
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

// Slot 1 of ??_7ScriptManTask@@6B@. Its own steps are what put the save block
// into live state: the script variable block first, the inventory and gold two
// steps later, the party after that. The task dispatcher latches a task as
// initialized on the first non-zero answer from slot 1 and never calls it
// again, so the non-zero return is one edge per session, taken by a continue,
// a new game and a game over retry alike. The restore flags of ContentTask are
// cleared soon after that edge, so they are read on the first call.
REX_DETOUR(ScriptManTask__Init, u32, (u32 task)) {
  bd::engine::LuaMods &mods = bd::engine::LuaMods::Get();
  mods.BeginSaveSession(task);
  const u32 result = original(task);
  if (result)
    bd::engine::Events::Publish(mods.EndSaveSession());
  return result;
}

REX_DETOUR(ScriptManTask__dtor, u32, (u32 task)) {
  bd::engine::LuaMods::Get().CloseSaveSession(task);
  return original(task);
}

REX_DETOUR(bdFieldAreaLoadStep, u32, (u32 script)) {
  const u32 result = original(script);
  if (result) {
    bd::engine::Script::MarkLoaded(bd::engine::Script(script));
    bd::engine::Events::Publish(
        bd::engine::PostMapLoaded{bd::engine::Script(script)});
  }
  return result;
}

// ScriptManTask::UnloadScript, the only place a Script leaves the chain, rather
// than Script::~Script: publishing ahead of the call still sees the stage's
// entities and resources live. The outgoing Script is the second parameter.
REX_DETOUR(ScriptManTask__UnloadScript, void, (u32 task, u32 script)) {
  if (script)
    bd::engine::Events::Publish(
        bd::engine::PreMapUnloaded{bd::engine::Script(script)});
  original(task, script);
}

// The count of party members still standing, as ScriptManTask::OnChildComplete
// has just read it to tell a lost battle from a won one.
REX_MIDASM_HOOK(bdBattleReturnHook, (u32 standing)) {
  bd::engine::g_battleLost = static_cast<i32>(standing) <= 0;
  ++bd::engine::g_battleReturns;
}
REX_MIDASM_AT(bdBattleReturnHook, 0x821A2CDC, before, r3);

// Script prompts poll the menu confirm alone, but the prompt a player is
// answering is one Interact opened, so a key moved from Confirm onto Interact
// has to answer it too.
REX_MIDASM_HOOK(bdScriptConfirmHook, (PPCRegister &r3)) {
  if (!r3.u32 && bd::engine::CheckAction(bd::engine::Action::Interact))
    r3.u64 = 1;
}
REX_MIDASM_AT(bdScriptConfirmHook, 0x821A6374, before, r3);
REX_MIDASM_AT(bdScriptConfirmHook, 0x821A63EC, before, r3);
REX_MIDASM_AT(bdScriptConfirmHook, 0x821A0398, before, r3);
