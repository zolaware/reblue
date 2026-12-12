/**
 * @file    engine/script/script_opcodes.h
 * @brief   BDSL names of the scene script opcodes 5001 to 5100, as
 *          ShadowForge's OpcodeTable.cs lists them.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#pragma once

#include <array>

#include <rex/types.h>

namespace bd::engine {

inline constexpr u32 kScriptOpFirst = 5001;
inline constexpr u32 kScriptOpCount = 100;
inline constexpr u32 kScriptOpDisabledBit = 0x80000000;

inline constexpr std::array<const char *, kScriptOpCount> kScriptOpNames = {
    "show_message", // 5001
    "op_5002", // 5002
    "set_variable", // 5003
    "give_item", // 5004
    "give_gold", // 5005
    "set_ailment", // 5006
    "op_5007", // 5007
    "heal", // 5008
    "op_5009", // 5009
    "formation", // 5010
    "op_5011", // 5011
    "if_extended", // 5012
    "goto_label", // 5013
    "shop_open", // 5014
    "op_5015", // 5015
    "battle", // 5016
    "play_bgm", // 5017
    "play_se", // 5018
    "op_5019", // 5019
    "wait", // 5020
    "map_change", // 5021
    "game_over", // 5022
    "end_script", // 5023
    "set_chapter_flag", // 5024
    "transition2", // 5025
    "screen_fade", // 5026
    "npc_action", // 5027
    "move_character", // 5028
    "player_teleport", // 5029
    "battle_damage", // 5030
    "fade_transition", // 5031
    "event_scene", // 5032
    "character_walk", // 5033
    "give_medal", // 5034
    "character_setup", // 5035
    "dismiss_party", // 5036
    "character_equip", // 5037
    "op_5038", // 5038
    "character_position", // 5039
    "set_field_state", // 5040
    "character_visible", // 5041
    "if_overflow", // 5042
    "visual_effect", // 5043
    "special_op", // 5044
    "close_dialogue", // 5045
    "checkpoint", // 5046
    "warp_activate", // 5047
    "render_state", // 5048
    "camera_point", // 5049
    "comment", // 5050
    "minigame_start", // 5051
    "camera_target", // 5052
    "scene_script", // 5053
    "goto_title", // 5054
    "shadow_toggle", // 5055
    "party_shadow_class", // 5056
    "init_begin", // 5057
    "init_end", // 5058
    "character_effect", // 5059
    "effect", // 5060
    "animation_trigger", // 5061
    "camera_control", // 5062
    "flag_get_set", // 5063
    "start_qte", // 5064
    "check_animation", // 5065
    "shop_inn", // 5066
    "show_message_b", // 5067
    "transition2_b", // 5068
    "op_5069", // 5069
    "fade_transition_b", // 5070
    "set_field_script", // 5071
    "set_abilities", // 5072
    "lookup_map", // 5073
    "equip_skill", // 5074
    "open_save_menu", // 5075
    "character_shadow", // 5076
    "character_speed", // 5077
    "npc_walk_speed", // 5078
    "face_target", // 5079
    "effect_spawn", // 5080
    "camera_shake", // 5081
    "op_5082", // 5082
    "party_gather", // 5083
    "quest_patch", // 5084
    "set_battle_result", // 5085
    "give_item_special", // 5086
    "movie_play", // 5087
    "save_position", // 5088
    "load_event_pack", // 5089
    "npc_walk_state", // 5090
    "shadow_state", // 5091
    "op_5092", // 5092
    "get_variable", // 5093
    "select_menu", // 5094
    "treasure_chest", // 5095
    "if_chest", // 5096
    "set_variable_chest", // 5097
    "special_query", // 5098
    "op_5099", // 5099
    "open_book", // 5100
};

} // namespace bd::engine
