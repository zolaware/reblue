/**
 * @file    engine/game.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 * @license   BSD 3-Clause License
 */
#include "engine/game.h"

#include <mutex>
#include <utility>
#include <vector>

#include <rex/kernel/title_runtime.h>

#include "core/guest_global.h"
#include "core/memory_helpers.h"
#include "engine/achievements/achievements.h"
#include "engine/battle/battle_task.h"
#include "engine/gfx/camera_view.h"
#include "engine/chara/chara.h"
#include "engine/cutscene_pause.h"
#include "engine/d2anime/anime_menu.h"
#include "engine/d2anime/anime_mouse.h"
#include "engine/d2anime/d2anime_task.h"
#include "engine/debug_text.h"
#include "engine/field_camera.h"
#include "engine/chara/field_player_entity.h"
#include "engine/frame_clock.h"
#include "engine/frame_interp.h"
#include "engine/gfx/free_dfs_task.h"
#include "engine/game_options.h"
#include "engine/db/game_tables.h"
#include "engine/game_task.h"
#include "engine/gmk/gimmicks.h"
#include "engine/glyph_set.h"
#include "engine/gmk/item_drop.h"
#include "engine/gmk/gmk_window.h"
#include "engine/hud_fade.h"
#include "engine/input/button_map.h"
#include "engine/iss/iss_event.h"
#include "engine/item_save_data.h"
#include "engine/loader.h"
#include "engine/map/compass_task.h"
#include "engine/map/map_task.h"
#include "engine/menus/camp_diary_main_task.h"
#include "engine/menus/camp_main_task.h"
#include "engine/menus/camp_recover_main_task.h"
#include "engine/menus/camp_settings.h"
#include "engine/menus/camp_shadow_main_task.h"
#include "engine/menus/config_menu_data.h"
#include "engine/menus/list_menu.h"
#include "engine/menus/map_markers.h"
#include "engine/menus/mechatt_map_main_task.h"
#include "engine/menus/title_task.h"
#include "engine/menus/update_prompt.h"
#include "engine/map/mini_map_task.h"
#include "engine/mouse_cursor.h"
#include "engine/chara/npc_task.h"
#include "engine/play_record.h"
#include "engine/script/imp_item_skill.h"
#include "engine/script/message_record.h"
#include "engine/chara/player.h"
#include "engine/chara/ply_task.h"
#include "engine/script/script.h"
#include "engine/script/script_man_task.h"
#include "engine/sequence_control.h"
#include "engine/state_layout.h"
#include "engine/gfx/eff_system.h"
#include "engine/gfx/light_system.h"
#include "engine/gfx/scene_node.h"
#include "engine/gfx/ssscattering_object.h"
#include "engine/gfx/visual_object.h"
#include "engine/gfx/visual_render.h"
#include "platform/platform.h"

namespace bd::engine {

namespace {

constexpr u32 kShutdownFieldActive = 0;

} // namespace

Game &Game::Get() {
  static Game instance;
  return instance;
}

std::vector<rex::MoveOnlyFunction<void()>> &Game::Tasks(StepPhase phase) {
  return phase == StepPhase::Before ? before_tasks_ : after_tasks_;
}

void Game::PostTask(rex::MoveOnlyFunction<void()> task, StepPhase phase) {
  std::lock_guard lock(tasks_mutex_);
  Tasks(phase).push_back(std::move(task));
}

void Game::RunTasks(StepPhase phase) {
  std::vector<rex::MoveOnlyFunction<void()>> tasks;
  {
    std::lock_guard lock(tasks_mutex_);
    tasks.swap(Tasks(phase));
  }
  for (rex::MoveOnlyFunction<void()> &task : tasks)
    task();
}

void Game::ClearTasks() {
  std::vector<rex::MoveOnlyFunction<void()>> before;
  std::vector<rex::MoveOnlyFunction<void()>> after;
  {
    std::lock_guard lock(tasks_mutex_);
    before.swap(before_tasks_);
    after.swap(after_tasks_);
  }
}

void Game::AttachTitle() {
  CampShadowMainTask::AttachTitle();
  CampRecoverMainTask::AttachTitle();
  CampMainTask::AttachTitle();
  TitleTask::AttachTitle();
  CompassTask::AttachTitle();
  ItemDrop::AttachTitle();
  FreeDfsTask::AttachTitle();
  VisualRender::AttachTitle();
  VisualObject::AttachTitle();
  CameraViewParams::AttachTitle();
  SceneNode::AttachTitle();
  LightSystem::AttachTitle();
  EffSystem::AttachTitle();
  PlyTask::AttachTitle();
  D2AnimeTask::AttachTitle();
  AnimeMenu::AttachTitle();
  MiniMapTask::AttachTitle();
  PartsLocate::AttachTitle();
  SofdecPlayer::AttachTitle();
  IssEvent::AttachTitle();
  ItemSaveData::AttachTitle();
  BattleTask::AttachTitle();
  ImpItemSkill::AttachTitle();
  ScriptManTask::AttachTitle();
  MessageRecord::AttachTitle();
  Script::AttachTitle();
  SsScatteringObject::AttachTitle();
  NpcTask::AttachTitle();
  Player::AttachTitle();
  Chara::AttachTitle();
}

void Game::DetachTitle() {
  ClearTasks();
  GameOptions::Get().ResetPending();

  Chara::DetachTitle();
  Player::DetachTitle();
  NpcTask::DetachTitle();
  SsScatteringObject::DetachTitle();
  Script::DetachTitle();
  MessageRecord::DetachTitle();
  ScriptManTask::DetachTitle();
  ImpItemSkill::DetachTitle();
  BattleTask::DetachTitle();
  ItemSaveData::DetachTitle();
  IssEvent::DetachTitle();
  SofdecPlayer::DetachTitle();
  PartsLocate::DetachTitle();
  MiniMapTask::DetachTitle();
  AnimeMenu::DetachTitle();
  D2AnimeTask::DetachTitle();
  CutscenePause::Get().Reset();
  FrameInterp::Get().Reset();
  PlyTask::DetachTitle();
  EffSystem::DetachTitle();
  LightSystem::DetachTitle();
  SceneNode::DetachTitle();
  CameraViewParams::DetachTitle();
  VisualObject::DetachTitle();
  VisualRender::DetachTitle();
  FreeDfsTask::DetachTitle();
  ItemDrop::DetachTitle();
  CompassTask::DetachTitle();
  DebugText::Get().Reset();
  ResetFieldCamera();
  ResetMouseCursor();
  MenuMouse::Get().Reset();
  GmkWindow::Get().Reset();
  Gimmicks::Get().Reset();
  GameTables::Get().Reset();
  Glyphs::Get().Reset();
  ButtonMap::Get().Reset();
  Achievements::Get().Reset();
  HudFade::Get().Reset();

  TitleTask::DetachTitle();
  CampSettings::Get().Reset();
  CampMainTask::DetachTitle();
  CampDiaryMainTask::DetachTitle();
  CampRecoverMainTask::DetachTitle();
  CampShadowMainTask::DetachTitle();
  MechattMapMainTask::DetachTitle();
  MapIcons::Get().Reset();
  ListMenu::Get().Reset();
  UpdatePrompt::Get().Reset();
  ResetContentChanges();
}

const char *ToString(EngineMode mode) {
  switch (mode) {
  case EngineMode::TitleOrMenu:
    return "TitleOrMenu";
  case EngineMode::FieldActive:
    return "FieldActive";
  case EngineMode::FieldTransition:
    return "FieldTransition";
  case EngineMode::Battle:
    return "Battle";
  case EngineMode::Loading:
    return "Loading";
  case EngineMode::Unknown:
  default:
    return "Unknown";
  }
}

bool Game::IsReady() const {
  const rex::kernel::TitleRuntime *title = REX_RUNTIME();
  return title && title->IsRunning();
}

bool Game::FieldGameplayActive() const {
  const engine::GameTask task = GameTask();
  return task && task.ShutdownFlag() == kShutdownFieldActive;
}

bool Game::IsLoading() const { return Loader().AnySlotLoading(); }

bool Game::LoadingScreenUp() const { return Loader().NowLoading(); }

bool Game::MindowsPanelActive() const {
  return bd::mem::global_load(addr::kMindowsActivePanel) != 0;
}

bool Game::MindowsHidden() const {
  return bd::mem::global_load(addr::kMindowsHidden) != 0;
}

void Game::SetMindowsHidden(bool hidden) {
  bd::mem::global_store(addr::kMindowsHidden, hidden ? 1u : 0u);
}

engine::ScriptManTask Game::ScriptManTask() const {
  return engine::ScriptManTask(bd::mem::global_load(addr::kScriptManTask));
}

engine::FieldPlayerEntity Game::FieldPlayerEntity() const {
  return engine::FieldPlayerEntity(
      bd::mem::global_load(addr::kFieldPlayerEntity));
}

engine::GameTask Game::GameTask() const {
  return engine::GameTask(bd::mem::global_load(addr::kGameTask));
}

engine::Loader Game::Loader() const {
  return engine::Loader(bd::mem::global_load(addr::kLoaderTask));
}

engine::SequenceControl Game::SequenceControl() const {
  return engine::SequenceControl(
      bd::mem::global_load(addr::kSequenceControl));
}

engine::ItemSaveData Game::ItemSaveData() const {
  return engine::ItemSaveData(bd::mem::global_load(addr::kItemSaveData));
}

engine::BattleCameraTask Game::BattleCameraTask() const {
  return engine::BattleCameraTask(
      bd::mem::global_load(addr::kBattleCameraCtl));
}

engine::IssEvent Game::IssEvent() const { return engine::IssEvent::LiveAt(0); }

engine::PlayRecord Game::PlayRecord() const {
  return engine::PlayRecord(bd::mem::global_load(addr::kPlayRecord));
}

EngineMode Game::Mode() const {
  if (!IsReady())
    return EngineMode::Unknown;
  if (BattleCameraTask())
    return EngineMode::Battle;
  if (IsLoading() || LoadingScreenUp())
    return EngineMode::Loading;
  if (FieldGameplayActive())
    return ScriptManTask().SceneState() == kSceneStateStageTransition
               ? EngineMode::FieldTransition
               : EngineMode::FieldActive;
  return EngineMode::TitleOrMenu;
}

} // namespace bd::engine
