/**
 * @file    engine/script_man_task.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#include "engine/script_man_task.h"

#include <cstddef>
#include <string>

#include <rex/ppc/hook.h>
#include <rex/ppc/context.h>
#include <rex/ppc/midasm.h>

#include "core/logging.h"
#include "core/memory_helpers.h"
#include "engine/d2anime/anime_input.h"
#include "engine/events.h"
#include "engine/field_player_entity.h"
#include "engine/game.h"
#include "engine/input/actions.h"
#include "engine/iss_event.h"
#include "engine/sofdec_player.h"

REX_IMPORT(__imp__bdScriptOpScreenFade, ScreenFade, void(u32, u32, f64, u32));
REX_IMPORT(__imp__bdFieldSceneLoadMap, FieldSceneLoadMap,
           u32(u32, u32, u32, u32));
REX_IMPORT(__imp__bdFieldPlacePlayerAtSpawn, FieldPlacePlayerAtSpawn,
           void(u32, u32, u32));
REX_IMPORT(__imp__bdScriptLoadAreaSounds, ScriptLoadAreaSounds,
           void(u32, u32));

namespace bd::engine {

namespace {

constexpr u32 kAreaStateWords = 0x140 / sizeof(u32);

struct ScriptManTask_t {
  /* 0x000 */ u8 _pad000[0x510];
  /* 0x510 */ be_u32 areaState[kAreaStateWords];
  /* 0x650 */ u8 _pad650[0x668 - 0x650];
  /* 0x668 */ be_u32 chapter;
  /* 0x66C */ u8 _pad66C[0x6A0 - 0x66C];
  /* 0x6A0 */ be_u32 sceneState;
  /* 0x6A4 */ u8 _pad6A4[0x6F8 - 0x6A4];
  /* 0x6F8 */ be_u32 scriptVars;
  /* 0x6FC */ u8 _pad6FC[0x720 - 0x6FC];
  /* 0x720 */ be_u32 script;
  /* 0x724 */ u8 _pad724[0x77C - 0x724];
  /* 0x77C */ be_u32 miniMapTask;
  /* 0x780 */ u8 _pad780[0x900 - 0x780];
  /* 0x900 */ be_u32 encounterMenuOpen;
  /* 0x904 */ be_f32 unk_0x904;
  /* 0x908 */ be_f32 unk_0x908;
  /* 0x90C */ be_f32 encounterBlend;
  /* 0x910 */ u8 _pad910[0x928 - 0x910];
  /* 0x928 */ be_u32 warpActive;
};
static_assert(offsetof(ScriptManTask_t, areaState) == 0x510);
static_assert(offsetof(ScriptManTask_t, chapter) == 0x668);
static_assert(offsetof(ScriptManTask_t, sceneState) == 0x6A0);
static_assert(offsetof(ScriptManTask_t, scriptVars) == 0x6F8);
static_assert(offsetof(ScriptManTask_t, script) == 0x720);
static_assert(offsetof(ScriptManTask_t, miniMapTask) == 0x77C);
static_assert(offsetof(ScriptManTask_t, encounterMenuOpen) == 0x900);
static_assert(offsetof(ScriptManTask_t, unk_0x904) == 0x904);
static_assert(offsetof(ScriptManTask_t, unk_0x908) == 0x908);
static_assert(offsetof(ScriptManTask_t, encounterBlend) == 0x90C);
static_assert(offsetof(ScriptManTask_t, warpActive) == 0x928);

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

WarpState &Warp() {
  static WarpState state;
  return state;
}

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

} // namespace

u32 ScriptManTask::Chapter() const {
  const auto *self = Self<ScriptManTask_t>();
  return self ? static_cast<u32>(self->chapter) : 0;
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

void ScriptManTask::PollWarp() {
  WarpState &warp = Warp();
  if (warp.phase == WarpPhase::Fading)
    FinishWarp(warp);
}

} // namespace bd::engine

// Slot 1 of ??_7ScriptManTask@@6B@. Its own steps are what put the save block
// into live state: the script variable block first, the inventory and gold two
// steps later, the party after that. The task dispatcher latches a task as
// initialized on the first non-zero answer from slot 1 and never calls it
// again, so the non-zero return is one edge per session, taken by a continue
// and by a new game alike.
REX_DETOUR(ScriptManTask__Init, u32, (u32 task)) {
  const u32 result = original(task);
  if (result)
    bd::engine::Events::Publish(bd::engine::SaveLoaded{});
  return result;
}

REX_DETOUR(bdFieldAreaLoadStep, u32, (u32 script)) {
  const u32 result = original(script);
  if (result)
    bd::engine::Events::Publish(
        bd::engine::StageLoaded{bd::engine::Script(script)});
  return result;
}

// ScriptManTask::UnloadScript, the only place a Script leaves the chain, rather
// than Script::~Script: publishing ahead of the call still sees the stage's
// entities and resources live. The outgoing Script is the second parameter.
REX_DETOUR(ScriptManTask__UnloadScript, void, (u32 task, u32 script)) {
  if (script)
    bd::engine::Events::Publish(
        bd::engine::StageUnloading{bd::engine::Script(script)});
  original(task, script);
}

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
