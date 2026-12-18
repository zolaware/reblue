/**
 * @file    engine/script/script_man_task.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#include "engine/script/script_man_task.h"

#include <algorithm>
#include <cstddef>
#include <format>
#include <optional>
#include <string>
#include <vector>

#include <rex/kernel/types/memory.h>
#include <rex/ppc/hook.h>
#include <rex/ppc/context.h>
#include <rex/ppc/midasm.h>
#include <rex/ppc/stack.h>
#include <rex/string/text.h>

#include "core/logging.h"
#include "core/mem.h"
#include "engine/battle/battle_task.h"
#include "engine/chara/field_player_entity.h"
#include "engine/cutscene/sofdec_player.h"
#include "engine/d2anime/anime_input.h"
#include "engine/db/game_tables.h"
#include "engine/events.h"
#include "engine/game/game.h"
#include "engine/input/actions.h"
#include "engine/input/virtual_buttons.h"
#include "engine/iss/iss_event.h"
#include "engine/lua/lua_mods.h"
#include "engine/script/stage_record.h"
#include "engine/state_layout.h"

REX_IMPORT(__imp__bdScriptOpScreenFade, ScriptOpScreenFade,
           void(u32, u32, f64, u32));
REX_IMPORT(__imp__ScriptManTask__CreateScript, CreateScript,
           u32(u32, u32, u32, u32));
REX_IMPORT(__imp__bdFieldPlacePlayerAtSpawn, FieldPlacePlayerAtSpawn,
           void(u32, u32, u32));
REX_IMPORT(__imp__bdScriptLoadAreaSounds, ScriptLoadAreaSounds,
           void(u32, u32));
REX_IMPORT(__imp__ScriptManTask__SetBGM, SetBGM,
           u32(u32, i32, f64, f64, f64, f64));
REX_IMPORT(__imp__ScriptManTask__PlayAreaBGM, PlayAreaBGM, void(u32));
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

// The fourth argument of ScriptManTask__CreateScript, which places the
// player itself when nonzero. The camp warp places the player in a call of
// its own.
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

bool AreaChanges(const Script &script, u32 category, u32 combinedNum) {
  return script.Category() != category ||
         (script.CombinedNum() / kAreaDivisor) % kAreaWrap !=
             (combinedNum / kAreaDivisor) % kAreaWrap;
}

struct WarpState {
  WarpPhase phase = WarpPhase::Idle;
  WarpTarget active;
  u32 polls = 0;

  void Begin(const WarpTarget &target) {
    const ScriptManTask sm = Game::Get().ScriptManTask();
    ScriptOpScreenFade(sm.Address(), kSceneStateFadeOut, kFadeFrames,
                       kFadeColorBlack);
    active = target;
    polls = 0;
    phase = WarpPhase::Fading;
  }

  void Finish() {
    const auto drop = [this](const char *why) {
      REXBD_WARN("stage_warp dropped: {}", why);
      phase = WarpPhase::Idle;
    };

    ScriptManTask sm = Game::Get().ScriptManTask();
    Script script = sm ? sm.Script() : Script();
    if (!sm || !script)
      return drop("the script task is gone");

    if (sm.SceneState() != kSceneStateFadeOutDone) {
      if (++polls >= kFadeTimeoutPolls)
        drop("the fade never finished");
      return;
    }

    const WarpTarget &target = active;
    const u32 task = sm.Address();
    if (AreaChanges(script, target.category, target.combinedNum))
      sm.ClearAreaState();
    script.SetNextStage(target.category, target.combinedNum);
    CreateScript(task, target.category, target.combinedNum,
                 kLoadMapNoPlacement);
    FieldPlacePlayerAtSpawn(task, kPlaceAtSpawnEntry, target.spawn);
    ScriptLoadAreaSounds(task, kAreaSoundsDefault);
    script.EnterWarpedState();
    sm.MarkWarpActive();

    REXBD_DEBUG("stage_warp: {} spawn {}", target.stem, target.spawn);
    phase = WarpPhase::Idle;
  }

  void Admit(const WarpTarget &target) {
    if (phase != WarpPhase::Idle) {
      REXBD_WARN("stage_warp: a warp is already in progress");
      return;
    }
    const std::string blocker = ScriptManTask::FieldBlocker();
    if (!blocker.empty()) {
      REXBD_WARN("stage_warp refused: {}", blocker);
      return;
    }
    Begin(target);
  }
};

// Engine thread only.
struct HostState {
  // Whether the whole party had fallen when the last battle gave the field
  // back, and how many battles have.
  bool battleLost = false;
  u32 battleReturns = 0;
  WarpState warp;
};

std::optional<HostState> g_host;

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

bool ScriptManTask::BattleLost() { return g_host && g_host->battleLost; }

std::string ScriptManTask::FieldBlocker() {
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

bool ScriptManTask::IsFieldFree() {
  if (!FieldBlocker().empty())
    return false;
  const auto *task = mem::try_at<const ScriptManTask_t>(
      Game::Get().ScriptManTask().Address());
  const auto *busy = addr::kGmkWindowBusy.TryGetHost();
  return task && task->windowOpen == 0 && busy && *busy == 0;
}

u32 ScriptManTask::BattleReturns() {
  return g_host ? g_host->battleReturns : 0;
}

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
  switch (StageRecord::ParseName(stem, category, combinedNum)) {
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
                           combinedNum, spawn}] { g_host->warp.Admit(target); },
      StepPhase::Before);
}

Task ScriptManTask::ItemSkill() const {
  const auto *self = Self<ScriptManTask_t>();
  return Task(self ? static_cast<u32>(self->itemSkill) : 0);
}

void ScriptManTask::PollWarp() {
  WarpState &warp = g_host->warp;
  if (warp.phase == WarpPhase::Fading)
    warp.Finish();
}

void ScriptManTask::AttachTitle() { g_host.emplace(); }

void ScriptManTask::DetachTitle() { g_host.reset(); }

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
  bd::engine::g_host->battleLost = static_cast<i32>(standing) <= 0;
  ++bd::engine::g_host->battleReturns;
}
REX_MIDASM_AT(bdBattleReturnHook, kbdBattleReturnHook, before, r3);

// Script prompts poll the menu confirm alone, but the prompt a player is
// answering is one Interact opened, so a key moved from Confirm onto Interact
// has to answer it too.
REX_MIDASM_HOOK(bdScriptConfirmHook, (PPCRegister &r3)) {
  if (!r3.u32 && bd::engine::CheckAction(bd::engine::Action::Interact))
    r3.u64 = 1;
}
REX_MIDASM_AT(bdScriptConfirmHook, kbdScriptConfirmHook_1, before, r3);
REX_MIDASM_AT(bdScriptConfirmHook, kbdScriptConfirmHook_2, before, r3);
REX_MIDASM_AT(bdScriptConfirmHook, kbdScriptConfirmHook_3, before, r3);
