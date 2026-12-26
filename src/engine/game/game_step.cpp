/**
 * @file    engine/game/game_step.cpp
 * @brief   The bdMainGameStep hook: one engine logic step, and everything that
 *          has to observe it.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include <rex/ppc/context.h>
#include <rex/ppc/hook.h>
#include <rex/ppc/midasm.h>

#include "core/frame_meter.h"
#include "engine/battle/battle_charge_task.h"
#include "engine/battle/battle_task.h"
#include "engine/cutscene/cutscene_pause.h"
#include "engine/d2anime/anime_mouse.h"
#include "engine/d2anime/d2anime_task.h"
#include "engine/debug/debug_text.h"
#include "engine/game/game.h"
#include "engine/gmk/gmk_window.h"
#include "engine/graphics/frame_clock.h"
#include "engine/graphics/frame_interp.h"
#include "engine/hud/hud_fade.h"
#include "engine/input/dispatch.h"
#include "engine/input/glyph_set.h"
#include "engine/input/mouse_cursor.h"
#include "engine/lua/lua_models.h"
#include "engine/lua/lua_mods.h"
#include "engine/menus/camp_settings.h"
#include "engine/menus/map_markers.h"
#include "engine/script/imp_item_skill.h"
#include "engine/script/script_man_task.h"
#include "engine/task.h"

REX_DETOUR(bdMainGameStep, void, (u32 step)) {
  bd::engine::FrameInterp::Get().OnGameStep();
  bd::engine::BattleTask::OnBattleGameStep();
  bd::engine::BtlChargeTask::OnGameStep();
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
  bd::engine::ImpItemSkill::PollTablesReload();
  bd::engine::ActionDispatch::Get().Run();
}

// r28 holds the dead sentinel the skipped block compares task flags against.
REX_MIDASM_BRANCH(bdLogicTickGateHook, (PPCRegister &deadSentinel)) {
  if (bd::engine::TickDue()) {
    bd::engine::DebugText::Get().BeginTick();
    bd::engine::BeginTickUpdate();
    return false;
  }
  bd::engine::DebugText::Get().ReplayTick();
  deadSentinel.u64 = bd::engine::kTaskDeadSentinel;
  return true;
}
REX_MIDASM_AT(bdLogicTickGateHook, kbdLogicTickGateHook, before,
              kbdLogicTickGateHook_Target, r28);

REX_MIDASM_HOOK(bdLogicTickEndHook, ()) {
  bd::engine::EndTickUpdate();
  bd::engine::DebugText::Get().EndTick();
}
REX_MIDASM_AT(bdLogicTickEndHook, kbdLogicTickEndHook, before);

REX_MIDASM_RETURN_IF(bdInputSystemUpdateSkip, ()) {
  if (!bd::engine::TickDue())
    return !bd::engine::CutscenePause::Get().Frozen();
  bd::engine::MenuMouse::Get().BeginFrame();
  bd::engine::MenuMouse::Get().UpdateMouseLook();
  bd::engine::MouseCursorTick();
  bd::engine::Glyphs::Get().Tick();
  bd::engine::D2AnimeTask::Tick();
  bd::engine::CampSettings::Get().Tick();
  bd::engine::MapIcons::Get().Tick();
  return false;
}
REX_MIDASM_AT(bdInputSystemUpdateSkip, kbdInputSystemUpdateSkip, before);
