/**
 * @file    engine/engine.h
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include "engine/achievements/achievements.h"
#include "engine/battle/battle_camera_task.h"
#include "engine/gfx/camera_view.h"
#include "engine/config.h"
#include "engine/cutscene_pause.h"
#include "engine/events.h"
#include "engine/frame_interp.h"
#include "engine/gfx/free_dfs_task.h"
#include "engine/game.h"
#include "engine/game_options.h"
#include "engine/db/game_tables.h"
#include "engine/gmk/gimmicks.h"
#include "engine/gmk/gmk_window.h"
#include "engine/input/actions.h"
#include "engine/input/binding_registry.h"
#include "engine/input/input_sources.h"
#include "engine/iss/iss_event.h"
#include "engine/language.h"
#include "engine/lua/lua_mods.h"
#include "engine/menus/settings_model.h"
#include "engine/menus/update_prompt.h"
#include "engine/mirror.h"
#include "engine/chara/player.h"
#include "engine/save/save_manager.h"
#include "engine/settings.h"
#include "engine/sofdec_player.h"
#include "engine/virtual_buttons.h"
#include "engine/gfx/visual_object.h"
#include "engine/gfx/visual_render.h"
