/**
 * @file    core/cvar_table.h
 * @brief   re:Blue settings, the bd scope owner the registry serves, and the
 *          registry accessors the settings objects write through.
 * @license BSD 3-Clause, see LICENSE
 */
#pragma once

#include <charconv>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include <rex/console_command.h>
#include <rex/utility.h>
#include <rex/result.h>
#include <rex/settings_registry.h>
#include <rex/setting.h>
#include "core/build_info.h"
#include "core/settings.h"

namespace bd {

rex::SettingBase *FindSetting(std::string_view name);

bool CvarSet(std::string_view name, std::string_view value);
std::string CvarGet(std::string_view name);

// True when the player or the command line gave the value, not a title default.
bool CvarIsSet(std::string_view name);

bool CvarReset(std::string_view name);

} // namespace bd

namespace bd::commands {

rex::Result<void> GameMode(std::string_view args);
rex::Result<void> GameStage(std::string_view args);
rex::Result<void> GameCutscene(std::string_view args);
rex::Result<void> GameLanguage(std::string_view args);
rex::Result<void> GameParty(std::string_view args);
rex::Result<void> GameRoster(std::string_view args);
rex::Result<void> GameEffects(std::string_view args);
rex::Result<void> GameTableName(std::string_view args);
rex::Result<void> GameStats(std::string_view args);
rex::Result<void> GameCharacter(std::string_view args);
rex::Result<void> GameGold(std::string_view args);
rex::Result<void> GameInventory(std::string_view args);
rex::Result<void> GameBattle(std::string_view args);
rex::Result<void> GameSetHP(std::string_view args);
rex::Result<void> GameSetMP(std::string_view args);
rex::Result<void> GameSetGold(std::string_view args);
rex::Result<void> GameSetItem(std::string_view args);
rex::Result<void> GameOptionsDump(std::string_view args);
rex::Result<void> GameGimmicks(std::string_view args);
rex::Result<void> GameGimmicksByType(std::string_view args);
rex::Result<void> GameGimmickPoints(std::string_view args);
rex::Result<void> GameEvents(std::string_view args);
rex::Result<void> LuaReload(std::string_view args);
rex::Result<void> LuaStatus(std::string_view args);
rex::Result<void> LuaRun(std::string_view args);
rex::Result<void> LuaStop(std::string_view args);
rex::Result<void> LuaExec(std::string_view args);
rex::Result<void> LuaScratchReset(std::string_view args);
rex::Result<void> LuaDocs(std::string_view args);
rex::Result<void> InputBinds(std::string_view args);
rex::Result<void> InputResetBinds(std::string_view args);
rex::Result<void> InputSourcesDump(std::string_view args);
rex::Result<void> InputActionsDump(std::string_view args);
rex::Result<void> InputMap(std::string_view args);
rex::Result<void> PadLogRecord(std::string_view args);
rex::Result<void> PadLogStop(std::string_view args);
rex::Result<void> PadLogSave(std::string_view args);
rex::Result<void> PadLogLoad(std::string_view args);
rex::Result<void> PadLogPlay(std::string_view args);
rex::Result<void> StageWarp(std::string_view args);
rex::Result<void> TablesReload(std::string_view args);
rex::Result<void> SsScatterReset(std::string_view args);
rex::Result<void> AOReset(std::string_view args);
rex::Result<void> GameCheats(std::string_view args);
rex::Result<void> GameItemTable(std::string_view args);
rex::Result<void> GameItems(std::string_view args);
rex::Result<void> GameOneHitKill(std::string_view args);
rex::Result<void> GameCheatDiag(std::string_view args);
rex::Result<void> GameStatusImmune(std::string_view args);
rex::Result<void> GameUnlockClasses(std::string_view args);
rex::Result<void> GameInvincible(std::string_view args);
rex::Result<void> GameInfiniteMP(std::string_view args);
rex::Result<void> GameInfiniteGold(std::string_view args);

} // namespace bd::commands

namespace bd::cvars {

inline rex::MoveOnlyFunction<rex::Result<void>(std::string_view)>
DevCommand(rex::Result<void> (*fn)(std::string_view));

class Table : public rex::SettingOwner {
public:
  Table() : SettingOwner("bd") {}

  static Table &Get();

  REX_SETTING(std::string, profile, "default",
              "Active profile name. Selects <install_root>/profiles/<name> as "
              "the user data location for config, saves, and DLC toggles. Set "
              "by the launcher.",
              rex::kInitOnly, rex::kNoSave);
  REX_SETTING(i32, config_version, 0,
              "Config schema version this file was last written by");
  REX_SETTING(bool, no_installer, false,
              "Skip the first-run installer, error out if no install is "
              "configured");

  REX_SETTING(bool, devmode, false,
              "Developer mode: debug menu boot, Mindows overlay (hidden until "
              "Ctrl+Alt+M) and debug keyboard input.");
  REX_SETTING(std::string, language, "auto",
              "UI text language: auto, us, jp, de, fr, es, it, kr, tw, cn, "
              "po. Applied when the game restarts.");
  REX_SETTING(bool, i18n_keys, false,
              "Show catalog keys instead of translated text, so a string on "
              "screen names the entry that produced it.", rex::kNoSave);
  REX_SETTING(std::string, lang_path, "lang",
              "Folder searched for a localization.toml of UI text overrides. "
              "Relative to the app data folder.");
  REX_SETTING(bool, perf_overlay, false,
              "Show the frame time overlay: FPS, worst frame, CPU main, CPU "
              "render and GPU time.", rex::kNoSave);
  REX_SETTING(bool, update_check, true,
              "Ask the update endpoint at startup: offer a newer re:Blue "
              "release, and fetch the content packs it points at.");
  REX_SETTING(std::string, update_base, REBLUE_UPDATE_BASE,
              "Update endpoint the startup check asks, without a trailing "
              "slash. Empty disables the check.");
  REX_SETTING(std::string, update_channel, REBLUE_UPDATE_CHANNEL,
              "Which builds the check offers: stable or nightly. Names the "
              "manifest read under bd.update_base.",
              rex::Allowed("stable", "nightly"));
  REX_SETTING(std::string, saves_path, "",
              "Save-game directory. Empty = the active profile's saves "
              "folder.");

  REX_SETTING(i32, anisotropy,
              static_cast<i32>(bd::kDefaultSettings.anisotropy),
              "Anisotropic texture filtering level.", rex::Range{0, 16});
  REX_SETTING(i32, supersampling,
              static_cast<i32>(bd::kDefaultSettings.superSampling),
              "Render the scene at 2x the output resolution and downsample. "
              "1 = off, 2 = on.",
              rex::Range{1, 2}, rex::Allowed("1", "2"));
  REX_SETTING(i32, msaa, static_cast<i32>(bd::kDefaultSettings.msaa),
              "MSAA sample count for the 3D scene: 0 = off, 2, 4, 8. Clamped "
              "to device support.",
              rex::Range{0, 8}, rex::Allowed("0", "2", "4", "8"));
  REX_SETTING(i32, bloom_quality,
              static_cast<i32>(bd::kDefaultSettings.bloomQuality),
              "Resolution the bloom chain runs at: 0 = half the size BD "
              "authored, 1 = that size, 2 = twice it.",
              rex::Range{static_cast<f64>(bd::BloomQuality::Low),
                         static_cast<f64>(bd::BloomQuality::High)});
  REX_SETTING(i32, reflection_quality,
              static_cast<i32>(bd::kDefaultSettings.reflectionQuality),
              "Planar reflection width: 0 = the size BD authored, 1 = twice "
              "it, up to the scene's width, 2 = the scene's width for every "
              "reflection, supersampling included.",
              rex::Range{static_cast<f64>(bd::ReflectionQuality::Low),
                         static_cast<f64>(bd::ReflectionQuality::High)});
  REX_SETTING(bool, ntsc_filter, false,
              "Restore BD's analog-TV scanline filter. Every shipped "
              "db_posteffect record disables it, so it only shows up in the "
              "Battle Viewer, where it strobes the whole screen.");
  REX_SETTING(f64, dof_strength, 1.0,
              "Depth-of-field intensity, 1.0 = the game's own blur, 0 = off.",
              rex::Range{0.0, 1.0});
  REX_SETTING(i32, shadow_dimension,
              static_cast<i32>(bd::kDefaultSettings.shadowDimension),
              "Sun shadow-map resolution in pixels. Only "
              "512/1024/2048/4096/8192.",
              rex::Range{512, 8192},
              rex::Allowed("512", "1024", "2048", "4096", "8192"));
  REX_SETTING(i32, enhanced_shadows,
              static_cast<i32>(bd::kDefaultSettings.enhancedShadows),
              "A second, sharper sun shadow map around the player: 0 off, "
              "1 low, 2 medium, 3 high (2, 4 or 8 times sharper than Shadow "
              "Quality 1x). Lowered to what bd.shadow_dimension allows: "
              "1024 low, 2048 medium, 4096 high. Only the sun's shadow "
              "outside event scenes gets it.",
              rex::Range{static_cast<f64>(bd::EnhancedShadows::Off),
                         static_cast<f64>(bd::EnhancedShadows::High)});
  REX_SETTING(f64, shadow_distance,
              static_cast<f64>(bd::kDefaultSettings.shadowDistance),
              "Sun shadow draw-distance multiplier (1.0 = X360 native).",
              rex::Range{1.0, bd::kMaxShadowDistance});
  REX_SETTING(i32, aspect_ratio,
              static_cast<i32>(bd::AspectMode::Auto),
              "Output aspect ratio: 0 = 16:9, 1 = 4:3, 2 = 16:10, 3 = 21:9, 4 "
              "= 32:9, 5 = match the display, 6 = fill the display and "
              "stretch.",
              rex::Range{0, static_cast<f64>(bd::AspectMode::Stretch)});
  REX_SETTING(i32, fov_offset, 0,
              "Horizontal degrees added to the game's own field of view at "
              "16:9, which the menu counts off 45. 0 keeps how the game "
              "frames itself. Battle and event scenes hold the game's own "
              "value, since their effects are drawn to span it.",
              rex::Range{0, 75});

  REX_SETTING(i32, audio_debug, 0,
              "Engine cue-monitor overlay: 0 off, 1 all cue slots, 2 active "
              "cues only. Needs bd.devmode.",
              rex::Range{0, 2}, rex::kNoSave);
  REX_SETTING(i32, audio_peak, 0,
              "Engine output peak-meter overlay: 0 off, 1 meters, 2 meters "
              "with dB readout. Needs bd.devmode.",
              rex::Range{0, 2}, rex::kNoSave);
  REX_SETTING(bool, audio_log, false,
              "Log cue playback and voice pitch changes.", rex::kNoSave);

  REX_SETTING(bool, mod_log, false,
              "Log title file accesses to logs/file_access_summary.csv and "
              "per-session logs under logs/mod_access_logs/.", rex::kNoSave);
  REX_SETTING(i32, mod_log_keep, 10,
              "Previous-session mod access logs kept at boot.");
  REX_SETTING(i32, mod_log_max_mb, 64,
              "Per-session mod access log size cap in MB. 0 = unlimited.");
  REX_SETTING(bool, disc_prefetch, true,
              "Open every loose file under pack, snd_memory and snd_memory_jp "
              "once at boot on a background thread so the OS caches their "
              "metadata and the game's first opens do not stall on a cold "
              "disk.");

  REX_SETTING(bool, save_anywhere, false,
              "Keep the camp menu's Save entry usable away from save points. "
              "May cause softlocks and other oddities.");
  REX_SETTING(bool, disable_tutorials, false,
              "Skip the tutorial pages. The story letters, the warp map and "
              "the loading animation still play.");
  REX_SETTING(bool, map_gimmick_markers, false,
              "Mark the area map with the search points, chests and barriers "
              "the current map still has untouched.");
  REX_SETTING(bool, map_exit_markers, true,
              "Mark the compass and the area map with the exits the current "
              "map has open.");
  REX_SETTING(bool, show_custom_minimaps, true,
              "Show generated field minimaps in towns and indoor areas.");
  REX_SETTING(i32, hud_mode, 0,
              "Field HUD: 0 always on, 1 fades out while idle and returns on "
              "any face or shoulder button, 2 never drawn.",
              rex::Range{0, static_cast<f64>(bd::HudMode::Hidden)});
  REX_SETTING(f64, hud_fade_delay, 5.0,
              "Seconds of no button before the idle field HUD starts fading.",
              rex::Range{bd::kHudFadeDelayMin, bd::kHudFadeDelayMax});
  REX_SETTING(bool, mouse_input, true,
              "Mouse input: raw mouse look in the field with the pointer "
              "locked, and the drawn cursor in menus.");
  REX_SETTING(bool, keyboard_input, true,
              "Keyboard input: keys drive every bind outside the System "
              "section.");
  REX_SETTING(bool, mouse_cursor_sfx, true,
              "Play the cursor-move sound effect on a mouse-driven row "
              "change.");
  REX_SETTING(bool, mouse_edge_scroll, true,
              "Scroll a menu list when the pointer rests near its top or "
              "bottom edge.");
  REX_SETTING(i32, mouse_cursor_opacity, 80,
              "Opacity of the drawn mouse pointer, in percent.",
              rex::Range{static_cast<f64>(bd::kMouseCursorOpacityMin),
                         static_cast<f64>(bd::kMouseCursorOpacityMax)});
  REX_SETTING(i32, glyph_set, 0,
              "Button prompt glyphs: 0 = follow the input device, 1 = "
              "controller, 2 = keyboard.", rex::Range{0, 2});
  REX_SETTING(i32, glyph_pad, -1,
              "Controller the prompt glyphs draw: -1 = follow the connected "
              "pad, 0 = Xbox 360, 1 = Xbox, 2 = PlayStation, 3 = Switch, 4 = "
              "Steam Deck.", rex::Range{-1, 4});
  REX_SETTING(f64, camera_speed, 1.2,
              "Field camera stick speed, scaling both axes. 1.2 is the value "
              "the disc ships.",
              rex::Range{bd::kCameraSpeedMin, bd::kCameraSpeedMax});
  REX_SETTING(bool, camera_invert_x, false,
              "Reverse horizontal field camera turning, on the stick and the "
              "mouse.");
  REX_SETTING(bool, camera_invert_y, false,
              "Reverse vertical field camera turning, on the stick and the "
              "mouse.");
  REX_SETTING(bool, camera_recenter, true,
              "Tilt the field camera back to its default angle when the stick "
              "is released, as the disc does.");

  REX_SETTING(i32, opt_msg_speed, 2,
              "Text display speed: 0 slow, 1 normal, 2 fast, 3 very fast.");
  REX_SETTING(i32, opt_msg_size, 0,
              "Text size: 0 small, 1 normal, 2 large. Absent on discs that "
              "drop the row.");
  REX_SETTING(i32, opt_voice_type, 1,
              "Voice track, 1-based into the disc's voice language list. "
              "Absent on discs that drop the row.");
  REX_SETTING(i32, opt_ruby, 1,
              "Furigana over kanji. Absent outside Japanese.");
  REX_SETTING(i32, opt_subtitles, 1, "Event subtitles: 1 on, 0 off.");
  REX_SETTING(i32, opt_audio_hints, 1, "Audio hints: 1 on, 0 off.");
  REX_SETTING(i32, opt_battle_hints, 1, "Battle hints: 1 on, 0 off.");
  REX_SETTING(i32, opt_skip_events, 1, "Let events be skipped: 1 on, 0 off.");
  REX_SETTING(i32, opt_camera, 0,
              "Camera: 0 standard, 1 inverted. The field camera follows "
              "bd.camera_invert_x and bd.camera_invert_y, not this.");
  REX_SETTING(i32, opt_target_first, 0,
              "Battle target priority: 0 lowest HP, 1 left, 2 center, 3 "
              "right.");
  REX_SETTING(i32, opt_ctl_normal_type, 0,
              "Field controller layout: 0 through 3 for types A to D.");
  REX_SETTING(f64, opt_music_volume, 1.0,
              "Music volume, -1 silent through 1 full.");
  REX_SETTING(f64, opt_se_volume, 1.0,
              "Sound effect volume, -1 silent through 1 full. Drives the "
              "voice bus alongside the effect bus.");
  REX_SETTING(f64, opt_brightness, 0.0,
              "Screen brightness, -1 through 1 with 0 untouched.");
  REX_SETTING(f64, opt_screen_pos_x, 0.0,
              "Screen position left to right, -1 through 1 with 0 centered.");
  REX_SETTING(f64, opt_screen_pos_y, 0.0,
              "Screen position up and down, -1 through 1 with 0 centered.");

  REX_SETTING(bool, input_bindings, true,
              "Route input through reblue's binding layer", rex::kNoSave);

  REX_SETTING(bool, cheat_diag, false,
              "Log a line whenever a cheat acts, naming what it changed. "
              "For checking a cheat fires; off by default.");
  REX_SETTING(bool, cheat_invincible, false,
              "Refill every living party member's HP each logic step. A "
              "member already knocked out stays down.");
  REX_SETTING(bool, cheat_infinite_mp, false,
              "Refill every living party member's MP each logic step.");
  REX_SETTING(bool, cheat_infinite_gold, false,
              "Hold gold at the 99,999,999 ceiling the game clamps to.");
  REX_SETTING(bool, cheat_status_immune, false,
              "Hold every status resistance at the immune threshold and "
              "clear any ailment already applied.");
  REX_SETTING(bool, cheat_unlock_classes, false,
              "Keep all nine classes unlocked on every roster member.");
  REX_SETTING(bool, cheat_one_hit_kill, false,
              "Hold every living enemy at 1 HP while a battle is up, so "
              "the next hit that lands kills it.");
  REX_SETTING(i32, cheat_attack_mult, 1,
              "Multiply physical attack as the guest finishes each stat "
              "recompute. 1 leaves it alone.",
              rex::Range{1, 99});
  REX_SETTING(i32, cheat_magic_attack_mult, 1,
              "Multiply magic attack as the guest finishes each stat "
              "recompute. 1 leaves it alone.",
              rex::Range{1, 99});
  REX_SETTING(i32, cheat_defence_mult, 1,
              "Multiply physical defense as the guest finishes each stat "
              "recompute. 1 leaves it alone.",
              rex::Range{1, 99});
  REX_SETTING(i32, cheat_magic_defence_mult, 1,
              "Multiply magic defense as the guest finishes each stat "
              "recompute. 1 leaves it alone.",
              rex::Range{1, 99});
  REX_SETTING(i32, cheat_agility_mult, 1,
              "Multiply agility, which drives turn order, as the guest "
              "finishes each stat recompute. 1 leaves it alone.",
              rex::Range{1, 99});
  REX_SETTING(i32, cheat_stat_bonus, 0,
              "Flat addition held in every permanent stat bonus slot: "
              "max HP/MP, attack, magic attack, defense, magic defense "
              "and agility. 0 is off.",
              rex::Range{0, 99999});
  REX_SETTING(i32, cheat_exp_mult, 1,
              "Multiply the EXP a battle awards. 1 leaves it alone.",
              rex::Range{1, 99});
  REX_SETTING(i32, cheat_sp_mult, 1,
              "Multiply the class SP a battle awards. 1 leaves it alone.",
              rex::Range{1, 99});
  REX_SETTING(i32, cheat_gold_mult, 1,
              "Multiply the gold a battle awards. 1 leaves it alone.",
              rex::Range{1, 99});
  REX_SETTING(i32, cheat_medals_mult, 1,
              "Multiply the ancient medals a battle awards. 1 leaves them alone.",
              rex::Range{1, 99});
  REX_SETTING(bool, cheat_infinite_medals, false,
              "Hold ancient medals at the 9999 ceiling the game clamps to.");
  REX_SETTING(bool, cheat_infinite_items, false,
              "Hold every occupied inventory slot at a full stack, so "
              "nothing is spent by using or selling it.");
  REX_SETTING(bool, cheat_give_all_items, false,
              "Fill the inventory with one of every item the record table "
              "knows. Runs once, then clears itself.",
              rex::kNoSave);
  REX_SETTING(bool, cheat_unlock_achievements, false,
              "Award every re:Blue achievement through the same path a "
              "condition would. Runs once, then clears itself.",
              rex::kNoSave);
  REX_SETTING(bool, cheat_reset_achievements, false,
              "Re-lock every achievement by clearing the profile's unlock "
              "store. Runs once, then clears itself.",
              rex::kNoSave);
  REX_SETTING(bool, cheat_give_heal, false,
              "Grant one of every heal record. Runs once, then clears itself.",
              rex::kNoSave);
  REX_SETTING(bool, cheat_give_usable, false,
              "Grant one of every usable record. Runs once, then clears itself.",
              rex::kNoSave);
  REX_SETTING(bool, cheat_give_spellbook, false,
              "Grant one of every spellbook record. Runs once, then clears "
              "itself.",
              rex::kNoSave);
  REX_SETTING(bool, cheat_give_arm, false,
              "Grant one of every arm record. Runs once, then clears itself.",
              rex::kNoSave);
  REX_SETTING(bool, cheat_give_finger, false,
              "Grant one of every finger record. Runs once, then clears itself.",
              rex::kNoSave);
  REX_SETTING(bool, cheat_give_ear, false,
              "Grant one of every ear record. Runs once, then clears itself.",
              rex::kNoSave);
  REX_SETTING(bool, cheat_give_neck, false,
              "Grant one of every neck record. Runs once, then clears itself.",
              rex::kNoSave);
  REX_SETTING(bool, cheat_give_chest, false,
              "Grant one of every chest record. Runs once, then clears itself.",
              rex::kNoSave);
  REX_SETTING(bool, cheat_give_valuable, false,
              "Grant one of every valuable record. Runs once, then clears "
              "itself.",
              rex::kNoSave);

  REX_COMMAND(game_mode, "Dump engine-state predicates + current stage",
              &bd::commands::GameMode);
  REX_COMMAND(game_stage, "Print the current stage name, category and id",
              &bd::commands::GameStage);
  REX_COMMAND(game_cutscene,
              "Report engine event (.evt) and Sofdec movie (.sfd) playback",
              &bd::commands::GameCutscene);
  REX_COMMAND(game_language,
              "Print the installed UI languages and the latched locale",
              &bd::commands::GameLanguage);
  REX_COMMAND(game_party, "List active party members and their stats",
              &bd::commands::GameParty);
  REX_COMMAND(game_roster, "List the full character roster incl. reserves",
              &bd::commands::GameRoster);
  REX_COMMAND(game_effects,
              "Effect lists and status timers: game_effects [index]",
              &bd::commands::GameEffects);
  REX_COMMAND(game_tablename, "Look an id up in the item and skill tables",
              &bd::commands::GameTableName);
  REX_COMMAND(game_stats, "Stat contribution breakdown: game_stats [index]",
              &bd::commands::GameStats);
  REX_COMMAND(game_character,
              "Dump one active character: derived stats and unlocked classes",
              &bd::commands::GameCharacter);
  REX_COMMAND(game_gold, "Print current gold", &bd::commands::GameGold);
  REX_COMMAND(game_inventory, "Dump gold and every non-empty inventory slot",
              &bd::commands::GameInventory);
  REX_COMMAND(game_battle,
              "Battle overview: active flag, counters, party/enemy counts, "
              "phase",
              &bd::commands::GameBattle);
  REX_COMMAND(game_set_hp,
              "Set an active character's current HP (clamped to maxHP). Needs "
              "bd.devmode.",
              DevCommand(bd::commands::GameSetHP));
  REX_COMMAND(game_set_mp,
              "Set an active character's current MP (clamped to maxMP). Needs "
              "bd.devmode.",
              DevCommand(bd::commands::GameSetMP));
  REX_COMMAND(game_set_gold,
              "Set gold (clamped 0..99999999). Needs bd.devmode.",
              DevCommand(bd::commands::GameSetGold));
  REX_COMMAND(game_set_item,
              "Set an inventory slot's itemId/qty (qty clamped to 99). Needs "
              "bd.devmode.",
              DevCommand(bd::commands::GameSetItem));
  REX_COMMAND(game_options, "Dump the stock game options",
              &bd::commands::GameOptionsDump);
  REX_COMMAND(game_gimmicks,
              "Gimmicks found. Takes a map stem, or nothing for the current "
              "map",
              &bd::commands::GameGimmicks);
  REX_COMMAND(game_gimmicks_by_type,
              "Gimmicks found, split by kind and barrier color",
              &bd::commands::GameGimmicksByType);
  REX_COMMAND(game_gimmick_points,
              "List one map's gimmicks, chests and barriers with positions "
              "and state",
              &bd::commands::GameGimmickPoints);
  REX_COMMAND(game_events, "Print the most recently published engine events",
              &bd::commands::GameEvents);
  REX_COMMAND(lua_reload,
              "Reload Lua scripts. Takes a mod folder, or nothing for every "
              "mod",
              &bd::commands::LuaReload);
  REX_COMMAND(lua_run,
              "Run a Lua file once in the scratch state: lua_run <path>. A "
              "relative path is under the scripts folder beside mods "
              "(devmode)",
              &bd::commands::LuaRun);
  REX_COMMAND(lua_stop,
              "Remove the handlers and models a Lua file created in the "
              "scratch state, without running it: lua_stop <path> (devmode)",
              &bd::commands::LuaStop);
  REX_COMMAND(lua_exec,
              "Run the rest of the line as Lua in the scratch state: lua_exec "
              "<code> (devmode)",
              &bd::commands::LuaExec);
  REX_COMMAND(lua_scratch_reset,
              "Close the scratch Lua state, dropping its handlers and models (devmode)",
              &bd::commands::LuaScratchReset);
  REX_COMMAND(lua_docs,
              "Write the Lua API reference as Markdown, LuaLS and "
              "Notepad++ files. Takes an output folder, or nothing for docs "
              "in the scripts folder (devmode)",
              &bd::commands::LuaDocs);
  REX_COMMAND(lua_status, "List loaded Lua mods with their handlers and memory",
              &bd::commands::LuaStatus);
  REX_COMMAND(input_binds, "Dump every action and the inputs bound to it",
              &bd::commands::InputBinds);
  REX_COMMAND(input_reset_binds, "Reset every input bind to its default",
              &bd::commands::InputResetBinds);
  REX_COMMAND(input_sources, "Dump the sampled physical input state",
              &bd::commands::InputSourcesDump);
  REX_COMMAND(input_actions, "Dump the resolved action state",
              &bd::commands::InputActionsDump);
  REX_COMMAND(input_map, "Dump the derived button map",
              &bd::commands::InputMap);
  REX_COMMAND(pad_log_record,
              "Clear the pad log and start recording pad input (devmode)",
              &bd::commands::PadLogRecord);
  REX_COMMAND(pad_log_stop, "Stop pad log recording or playback (devmode)",
              &bd::commands::PadLogStop);
  REX_COMMAND(pad_log_save, "Save the pad log: pad_log_save [slot] (devmode)",
              &bd::commands::PadLogSave);
  REX_COMMAND(pad_log_load,
              "Load a saved pad log: pad_log_load [slot] (devmode)",
              &bd::commands::PadLogLoad);
  REX_COMMAND(pad_log_play, "Play back the loaded pad log (devmode)",
              &bd::commands::PadLogPlay);
  REX_COMMAND(stage_warp,
              "Warp to a stage: stage_warp <stem> <spawn>, such as stage_warp "
              "bg99_01 3 (devmode)",
              &bd::commands::StageWarp);
  REX_COMMAND(tables_reload,
              "Experimental: destroy and rebuild the skill, item and effect "
              "tables in place, on an idle field (devmode)",
              &bd::commands::TablesReload);
  REX_COMMAND(game_cheats, "Print every cheat setting",
              &bd::commands::GameCheats);
  REX_COMMAND(game_item_table,
              "Dump item/skill ids and names: game_item_table [lo] [hi]",
              &bd::commands::GameItemTable);
  REX_COMMAND(game_items,
              "Same dump as game_item_table, under a shorter name",
              &bd::commands::GameItems);
  REX_COMMAND(game_one_hit_kill,
              "Hold living enemies at 1 HP: [on|off]",
              &bd::commands::GameOneHitKill);
  REX_COMMAND(game_cheat_diag,
              "Log a line whenever a cheat acts: [on|off]",
              &bd::commands::GameCheatDiag);
  REX_COMMAND(game_status_immune,
              "Hold status resistances at immune: [on|off]",
              &bd::commands::GameStatusImmune);
  REX_COMMAND(game_unlock_classes,
              "Keep all nine classes unlocked: [on|off]",
              &bd::commands::GameUnlockClasses);
  REX_COMMAND(game_invincible,
              "Refill living party HP each step: game_invincible [on|off]",
              &bd::commands::GameInvincible);
  REX_COMMAND(game_infinite_mp,
              "Refill living party MP each step: game_infinite_mp [on|off]",
              &bd::commands::GameInfiniteMP);
  REX_COMMAND(game_infinite_gold,
              "Hold gold at its ceiling: game_infinite_gold [on|off]",
              &bd::commands::GameInfiniteGold);

  void SetProfile(std::filesystem::path config_file);
  void Flush();

private:
  std::filesystem::path config_file_;
};

// The values are the subsurface scattering material parameters, under the
// names the engine gives them.
class SsScatterTable : public rex::SettingOwner {
public:
  SsScatterTable() : SettingOwner("bd.ssscatter") {}

  static SsScatterTable &Get();

  REX_SETTING(bool, chara, false,
              "Draw party members and NPCs in the field with the subsurface "
              "scattering material instead of toon shading. Enemies keep toon "
              "shading.", rex::kNoSave);
  REX_SETTING(f64, tex_marge_k, 1.0,
              "TexMargeK of the subsurface scattering material.", rex::kNoSave);
  REX_SETTING(i32, reflect_mode, 0,
              "ReflectMode of the subsurface scattering material.",
              rex::kNoSave);
  REX_SETTING(f64, reflect_k, 0.0,
              "ReflectK of the subsurface scattering material.", rex::kNoSave);
  REX_SETTING(f64, light_pow_k, 0.0,
              "LightPowK of the subsurface scattering material.", rex::kNoSave);
  REX_SETTING(f64, dif_r, 1.0,
              "Red component of the subsurface scattering material's ScatDif "
              "color.", rex::kNoSave);
  REX_SETTING(f64, dif_g, 0.5,
              "Green component of the subsurface scattering material's ScatDif "
              "color.", rex::kNoSave);
  REX_SETTING(f64, dif_b, 0.4,
              "Blue component of the subsurface scattering material's ScatDif "
              "color.", rex::kNoSave);
  REX_SETTING(f64, amb_r, 0.0,
              "Red component of the subsurface scattering material's ScatAmb "
              "color.", rex::kNoSave);
  REX_SETTING(f64, amb_g, 0.0,
              "Green component of the subsurface scattering material's ScatAmb "
              "color.", rex::kNoSave);
  REX_SETTING(f64, amb_b, 0.0,
              "Blue component of the subsurface scattering material's ScatAmb "
              "color.", rex::kNoSave);
  REX_SETTING(f64, depth_k, 10.0,
              "ScatDepthK of the subsurface scattering material.",
              rex::kNoSave);
  REX_SETTING(f64, depth_pow, 1.0,
              "ScatDepthPow of the subsurface scattering material.",
              rex::kNoSave);
  REX_SETTING(f64, backlight, 0.5,
              "Strength of the light behind objects in the subsurface "
              "scattering pass.", rex::kNoSave);

  REX_COMMAND(reset, "Reset every bd.ssscatter setting to its default",
              &bd::commands::SsScatterReset);
};

class AOTable : public rex::SettingOwner {
public:
  AOTable() : SettingOwner("bd.ao") {}

  static AOTable &Get();

  REX_SETTING(bool, scene, false,
              "Darken creases and contact areas of the main view with screen "
              "space ambient occlusion. Experimental.", rex::kNoSave);
  REX_SETTING(bool, gtao, false,
              "Use GTAO for scene ambient occlusion. Off uses the original "
              "SSAO estimator. Can be changed while playing.", rex::kNoSave);
  REX_SETTING(bool, full_res, false,
              "Render ambient occlusion at scene resolution. Off uses half "
              "resolution. Can be changed while playing.", rex::kNoSave);
  REX_SETTING(i32, quality, 1,
              "Ambient occlusion sample quality for SSAO and GTAO. "
              "0 = low (12 samples), 1 = standard (24), 2 = high (48).",
              rex::Range{0, 2}, rex::kNoSave);
  REX_SETTING(f64, strength, 1.0, "Strength of the ambient occlusion.",
              rex::Range{0.0, 1.0}, rex::kNoSave);
  REX_SETTING(f64, radius, 5.0,
              "Radius of the ambient occlusion in world units.", rex::kNoSave);
  REX_SETTING(f64, fade_start, 5000.0,
              "View distance at which the ambient occlusion starts to fade "
              "out.", rex::kNoSave);
  REX_SETTING(f64, fade_end, 10000.0,
              "View distance at which the ambient occlusion is gone.",
              rex::kNoSave);
  REX_SETTING(bool, view, false,
              "Show the ambient occlusion term in place of the scene. Needs "
              "bd.devmode.", rex::kNoSave);

  REX_COMMAND(reset, "Reset every bd.ao setting to its default",
              &bd::commands::AOReset);
};

inline Table &Get() { return Table::Get(); }

inline rex::MoveOnlyFunction<rex::Result<void>(std::string_view)>
DevCommand(rex::Result<void> (*fn)(std::string_view)) {
  return [fn](std::string_view args) -> rex::Result<void> {
    if (!Get().devmode.Get())
      return rex::Err(rex::ErrorCategory::kValidation, "Needs bd.devmode.");
    return fn(args);
  };
}

} // namespace bd::cvars
