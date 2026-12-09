# reblue Lua API

This page lists every page of the reblue Lua API reference, and the files for code editors.

## Libraries

- [Global functions](libraries/globals.md)
- [battle](libraries/battle.md)
- [bgm](libraries/bgm.md)
- [game](libraries/game.md)
- [hook](libraries/hook.md)
- [inventory](libraries/inventory.md)
- [log](libraries/log.md)
- [map](libraries/map.md)
- [mod](libraries/mod.md)
- [party](libraries/party.md)
- [shop](libraries/shop.md)
- [sound](libraries/sound.md)
- [timer](libraries/timer.md)

## Classes

- [Chara](classes/Chara.md)
- [DBRow](classes/DBRow.md)
- [DamageInfo](classes/DamageInfo.md)
- [Dialog](classes/Dialog.md)
- [Enemy](classes/Enemy.md)
- [Entity](classes/Entity.md)
- [Member](classes/Member.md)
- [Model](classes/Model.md)
- [Team](classes/Team.md)
- [Vector](classes/Vector.md)

## Events

- [Hooks](hooks.md)

## Table types

- [AbilityDefinition](structs/AbilityDefinition.md)
- [CueDefinition](structs/CueDefinition.md)
- [EffectDefinition](structs/EffectDefinition.md)
- [EffectInfo](structs/EffectInfo.md)
- [EnemyDefinition](structs/EnemyDefinition.md)
- [EnemyDefinition](structs/EnemyDefinition.md)
- [EnemyResistance](structs/EnemyResistance.md)
- [EnemyReward](structs/EnemyReward.md)
- [HitEffect](structs/HitEffect.md)
- [ItemDefinition](structs/ItemDefinition.md)
- [ItemLocation](structs/ItemLocation.md)
- [LinkDefinition](structs/LinkDefinition.md)
- [ListOptions](structs/ListOptions.md)
- [MapInfo](structs/MapInfo.md)
- [MovementDefinition](structs/MovementDefinition.md)
- [NPCDefinition](structs/NPCDefinition.md)
- [PlayRecord](structs/PlayRecord.md)
- [PopupOptions](structs/PopupOptions.md)
- [SaveFile](structs/SaveFile.md)
- [SaveInfo](structs/SaveInfo.md)
- [ScriptOp](structs/ScriptOp.md)
- [ShopDefinition](structs/ShopDefinition.md)
- [ShopGood](structs/ShopGood.md)
- [SkillDefinition](structs/SkillDefinition.md)
- [SkillVisual](structs/SkillVisual.md)
- [TeamDefinition](structs/TeamDefinition.md)
- [ZoneDefinition](structs/ZoneDefinition.md)

## db collections

- [db.item](db/item.md)
- [db.skill](db/skill.md)
- [db.effect](db/effect.md)
- [db.ability](db/ability.md)
- [db.class](db/class.md)
- [db.enemy_zako](db/enemy_zako.md)
- [db.enemy_boss](db/enemy_boss.md)
- [db.id_chr_table](db/id_chr_table.md)
- [db.id_chr_model](db/id_chr_model.md)
- [db.namelist_chr](db/namelist_chr.md)
- [db.bgm](db/bgm.md)

## Enum sets

- [SIDE_](enums/side.md)
- [ATTRIBUTE_](enums/attribute.md)
- [GAME_MODE_](enums/game_mode.md)
- [COMMAND_](enums/command.md)
- [USABLE_](enums/usable.md)
- [TARGET_SIDE_](enums/target_side.md)
- [TARGET_SHAPE_](enums/target_shape.md)
- [REACH_](enums/reach.md)
- [EFFECT_STATUS_](enums/effect_status.md)
- [EFFECT_STATE_](enums/effect_state.md)
- [CLASS_](enums/class.md)
- [EFFECT_TYPE_](enums/effect_type.md)
- [EFFECT_MODE_](enums/effect_mode.md)
- [BATTLE_FLAG_](enums/battle_flag.md)
- [REMOVES_](enums/removes.md)
- [SWAP_](enums/swap.md)
- [REMOVAL_](enums/removal.md)
- [ROW_](enums/row.md)
- [COUNTER_](enums/counter.md)
- [RACE_](enums/race.md)
- [ATTACK_KIND_](enums/attack_kind.md)
- [AREA_MODE_](enums/area_mode.md)
- [SKILL_FLAG_](enums/skill_flag.md)
- [TRANCE_](enums/trance.md)
- [DOWBLE_](enums/dowble.md)
- [PROTECTION_](enums/protection.md)
- [CAUTION_](enums/caution.md)
- [INVALID_](enums/invalid.md)
- [SCRIPT_LABEL_](enums/script_label.md)
- [SCRIPT_COMMAND_](enums/script_command.md)
- [SCRIPT_PLACE_](enums/script_place.md)
- [MOTION_](enums/motion.md)
- [SCRIPT_HIT_](enums/script_hit.md)
- [SCRIPT_QUAKE_](enums/script_quake.md)
- [SCRIPT_POSTEFFECT_](enums/script_posteffect.md)
- [FACE_](enums/face.md)
- [SCRIPT_CAMERA_](enums/script_camera.md)
- [SCRIPT_NODE_](enums/script_node.md)
- [SCRIPT_VIBRATION_](enums/script_vibration.md)
- [ABILITY_](enums/ability.md)
- [ENTITY_TYPE_](enums/entity_type.md)
- [ENEMY_](enums/enemy.md)
- [ITEM_](enums/item.md)
- [CHARA_](enums/chara.md)
- [SAVE_START_](enums/save_start.md)
- [SAVE_STATUS_](enums/save_status.md)
- [BATTLE_PHASE_](enums/battle_phase.md)
- [BATTLE_RESULT_](enums/battle_result.md)
- [GLOW_](enums/glow.md)
- [POPUP_COLOR_](enums/popup_color.md)
- [POPUP_PLATE_](enums/popup_plate.md)
- [ITEM_SOURCE_](enums/item_source.md)
- [ITEM_CATEGORY_](enums/item_category.md)
- [SEARCH_KIND_](enums/search_kind.md)

## Editor files

- [reblue.lua](reblue.lua) holds the LuaLS definitions.
- `.luarc.json` sets reblue.lua as a library of the Lua extension (LuaLS) for VS Code. Copy it into the mods folder or into the folder of a mod.
- [lua.reblue.udl.xml](lua.reblue.udl.xml) holds the Notepad++ lua.reblue language. Import it through Language > User Defined Language > Define your language > Import, or copy it into `%AppData%\Notepad++\userDefineLangs`.
- [lua.reblue.xml](lua.reblue.xml) holds the Notepad++ calltips, with the standard Lua functions a mod can call. Copy it into the `autoCompletion` folder of the Notepad++ install.

To use the language, open a mod file and select Language > lua.reblue.

