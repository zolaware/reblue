/**
 * @file    engine/game_step.cpp
 * @brief   The bdMainGameStep hook: one engine logic step, and everything that
 *          has to observe it.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include <rex/ppc/hook.h>

#include "core/frame_meter.h"
#include "engine/battle_task.h"
#include "engine/cutscene_pause.h"
#include "engine/frame_clock.h"
#include "engine/frame_interp.h"
#include "engine/game.h"
#include "engine/gmk_window.h"
#include "engine/hud_fade.h"
#include "engine/input/dispatch.h"
#include "engine/lua/lua_models.h"
#include "engine/lua/lua_mods.h"
#include "engine/script_man_task.h"

REX_DETOUR(bdMainGameStep, void, (u32 step)) {
  bd::engine::OnGameStep();
  bd::engine::BattleTask::OnBattleGameStep();
  bd::engine::HudFade::Get().Poll();
  bd::engine::CutscenePause::Get().Poll();
  bd::engine::Game::Get().RunTasks(bd::engine::StepPhase::Before);
  bd::engine::ScriptManTask::PollWarp();
  bd::engine::LuaModels::Get().Step();
  if (bd::engine::TickDue())
    bd::FrameMeter::Get().TickBegin();
  original(step);
  bd::engine::Script::PollWalks();
  bd::engine::Script::PollAdded();
  bd::engine::LuaMods::Get().Step();
  bd::engine::GmkWindow::Get().Step();
  bd::engine::Game::Get().RunTasks(bd::engine::StepPhase::After);
  bd::engine::ScriptManTask::PollTablesReload();
  bd::engine::RunDispatch();
}
