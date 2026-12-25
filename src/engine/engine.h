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
#include "engine/chara/player.h"
#include "engine/cutscene/cutscene_pause.h"
#include "engine/cutscene/sofdec_player.h"
#include "engine/db/game_tables.h"
#include "engine/debug/mindows.h"
#include "engine/events.h"
#include "engine/game/game.h"
#include "engine/gmk/gimmicks.h"
#include "engine/gmk/gmk_window.h"
#include "engine/graphics/camera_view.h"
#include "engine/graphics/frame_interp.h"
#include "engine/graphics/free_dfs_task.h"
#include "engine/graphics/shader_system.h"
#include "engine/graphics/shadow_map_info.h"
#include "engine/graphics/visual_object.h"
#include "engine/graphics/visual_render.h"
#include "engine/input/actions.h"
#include "engine/input/binding_registry.h"
#include "engine/input/dispatch.h"
#include "engine/input/input_sources.h"
#include "engine/input/virtual_buttons.h"
#include "engine/iss/iss_event.h"
#include "engine/lua/lua_mods.h"
#include "engine/menus/screen_fade.h"
#include "engine/menus/settings_model.h"
#include "engine/menus/update_prompt.h"
#include "engine/mirror.h"
#include "engine/save/save_manager.h"
#include "engine/settings/config.h"
#include "engine/settings/game_options.h"
#include "engine/settings/settings.h"
#include "engine/text/game_text.h"
#include "engine/text/language.h"
