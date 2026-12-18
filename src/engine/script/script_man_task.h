/**
 * @file    engine/script/script_man_task.h
 * @brief   The field scene root: the running Script, its variable block, the
 *          minimap task, and the map change the stage_warp command asks for.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#pragma once

#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <rex/types.h>

#include "engine/map/mini_map_task.h"
#include "engine/mirror.h"
#include "engine/script/script.h"
#include "engine/script/script_vars.h"
#include "engine/task.h"

namespace bd::engine {

// Scene states of the one state machine every field and battle transition
// drives.
inline constexpr u32 kSceneStateIdle = 0;
inline constexpr u32 kSceneStateFadeOut = 2;
inline constexpr u32 kSceneStateStageTransition = 5;
inline constexpr u32 kSceneStateGameOver = 9;
inline constexpr u32 kSceneStateFadeOutDone = 11;

// No scene state at all. An unresolved root reads as this.
inline constexpr u32 kSceneStateNone = ~0u;

struct EnemyItemSlot_t {
  /* 0x00 */ be_i32 item;
  /* 0x04 */ be_i32 rate;
};
static_assert(offsetof(EnemyItemSlot_t, item) == 0x00);
static_assert(offsetof(EnemyItemSlot_t, rate) == 0x04);
REX_STATIC_ASSERT_SIZE(EnemyItemSlot_t, 0x08);

inline constexpr std::array<MirrorField, 2> kEnemyItemSlotFields{{
    {"item", offsetof(EnemyItemSlot_t, item), MirrorKind::kI32},
    {"rate", offsetof(EnemyItemSlot_t, rate), MirrorKind::kI32},
}};
inline constexpr MirrorType kEnemyItemSlotType{
    "enemy_item_slot", sizeof(EnemyItemSlot_t), kEnemyItemSlotFields};

inline constexpr u32 kEnemyNameChars = 16;
inline constexpr u32 kEnemyResistCount = 27;
inline constexpr u32 kEnemyItemSlots = 2;

inline constexpr std::array<std::string_view, kEnemyResistCount>
    kEnemyResistNames{
        "non_elemental", "fire",  "water", "wind",     "earth", "light",
        "dark",          "sleep", "kelolon", "dizzy",  "poison", "paralyze",
        "panic",         "stink", "petrify", "stun",   "ko",    "",
        "",              "",      "",      "",         "",      "",
        "",              "",      "",
    };

// The id the engine looks a boss row up by is its number plus this.
inline constexpr u32 kEnemyBossIdBase = 10000;

struct EnemyRow_t {
  /* 0x000 */ be_u32 number;
  /* 0x004 */ be_u32 category;
  /* 0x008 */ be_u32 size;
  /* 0x00C */ be_u32 grid;
  /* 0x010 */ be_u16 name[kEnemyNameChars];
  /* 0x030 */ be_u32 species;
  /* 0x034 */ be_i32 level;
  /* 0x038 */ be_i32 hp;
  /* 0x03C */ be_i32 mp;
  /* 0x040 */ be_i32 attack;
  /* 0x044 */ be_i32 magicAttack;
  /* 0x048 */ be_i32 defense;
  /* 0x04C */ be_i32 magicDefense;
  /* 0x050 */ be_i32 evasion;
  /* 0x054 */ be_i32 recovery;
  /* 0x058 */ be_i32 accuracy;
  /* 0x05C */ be_i32 agility;
  /* 0x060 */ be_i32 cooldown;
  /* 0x064 */ be_i32 resist[kEnemyResistCount];
  /* 0x0D0 */ be_i32 exp;
  /* 0x0D4 */ be_i32 sp;
  /* 0x0D8 */ be_i32 gold;
  /* 0x0DC */ be_i32 medals;
  /* 0x0E0 */ EnemyItemSlot_t drops[kEnemyItemSlots];
  /* 0x0F0 */ EnemyItemSlot_t steals[kEnemyItemSlots];
  /* 0x100 */ be_u32 movement;
};
static_assert(offsetof(EnemyRow_t, number) == 0x000);
static_assert(offsetof(EnemyRow_t, category) == 0x004);
static_assert(offsetof(EnemyRow_t, size) == 0x008);
static_assert(offsetof(EnemyRow_t, grid) == 0x00C);
static_assert(offsetof(EnemyRow_t, name) == 0x010);
static_assert(offsetof(EnemyRow_t, species) == 0x030);
static_assert(offsetof(EnemyRow_t, level) == 0x034);
static_assert(offsetof(EnemyRow_t, hp) == 0x038);
static_assert(offsetof(EnemyRow_t, mp) == 0x03C);
static_assert(offsetof(EnemyRow_t, attack) == 0x040);
static_assert(offsetof(EnemyRow_t, magicAttack) == 0x044);
static_assert(offsetof(EnemyRow_t, defense) == 0x048);
static_assert(offsetof(EnemyRow_t, magicDefense) == 0x04C);
static_assert(offsetof(EnemyRow_t, evasion) == 0x050);
static_assert(offsetof(EnemyRow_t, recovery) == 0x054);
static_assert(offsetof(EnemyRow_t, accuracy) == 0x058);
static_assert(offsetof(EnemyRow_t, agility) == 0x05C);
static_assert(offsetof(EnemyRow_t, cooldown) == 0x060);
static_assert(offsetof(EnemyRow_t, resist) == 0x064);
static_assert(offsetof(EnemyRow_t, exp) == 0x0D0);
static_assert(offsetof(EnemyRow_t, sp) == 0x0D4);
static_assert(offsetof(EnemyRow_t, gold) == 0x0D8);
static_assert(offsetof(EnemyRow_t, medals) == 0x0DC);
static_assert(offsetof(EnemyRow_t, drops) == 0x0E0);
static_assert(offsetof(EnemyRow_t, steals) == 0x0F0);
static_assert(offsetof(EnemyRow_t, movement) == 0x100);
REX_STATIC_ASSERT_SIZE(EnemyRow_t, 0x104);

inline constexpr std::array<MirrorField, 26> kEnemyFields{{
    {"number", offsetof(EnemyRow_t, number), MirrorKind::kU32},
    {"category", offsetof(EnemyRow_t, category), MirrorKind::kU32},
    {"size", offsetof(EnemyRow_t, size), MirrorKind::kU32},
    {"grid", offsetof(EnemyRow_t, grid), MirrorKind::kU32},
    {"name", offsetof(EnemyRow_t, name), MirrorKind::kText16, 1,
     kEnemyNameChars},
    {"species", offsetof(EnemyRow_t, species), MirrorKind::kU32},
    {"level", offsetof(EnemyRow_t, level), MirrorKind::kI32},
    {"hp", offsetof(EnemyRow_t, hp), MirrorKind::kI32},
    {"mp", offsetof(EnemyRow_t, mp), MirrorKind::kI32},
    {"attack", offsetof(EnemyRow_t, attack), MirrorKind::kI32},
    {"magic_attack", offsetof(EnemyRow_t, magicAttack), MirrorKind::kI32},
    {"defense", offsetof(EnemyRow_t, defense), MirrorKind::kI32},
    {"magic_defense", offsetof(EnemyRow_t, magicDefense), MirrorKind::kI32},
    {"evasion", offsetof(EnemyRow_t, evasion), MirrorKind::kI32},
    {"recovery", offsetof(EnemyRow_t, recovery), MirrorKind::kI32},
    {"accuracy", offsetof(EnemyRow_t, accuracy), MirrorKind::kI32},
    {"agility", offsetof(EnemyRow_t, agility), MirrorKind::kI32},
    {"cooldown", offsetof(EnemyRow_t, cooldown), MirrorKind::kI32},
    {"resistance", offsetof(EnemyRow_t, resist), MirrorKind::kI32,
     kEnemyResistCount, 0, nullptr, nullptr, kEnemyResistNames.data()},
    {"exp", offsetof(EnemyRow_t, exp), MirrorKind::kI32},
    {"sp", offsetof(EnemyRow_t, sp), MirrorKind::kI32},
    {"gold", offsetof(EnemyRow_t, gold), MirrorKind::kI32},
    {"medals", offsetof(EnemyRow_t, medals), MirrorKind::kI32},
    {"drops", offsetof(EnemyRow_t, drops), MirrorKind::kStruct,
     kEnemyItemSlots, 0, &kEnemyItemSlotType},
    {"steals", offsetof(EnemyRow_t, steals), MirrorKind::kStruct,
     kEnemyItemSlots, 0, &kEnemyItemSlotType},
    {"movement", offsetof(EnemyRow_t, movement), MirrorKind::kU32},
}};
inline constexpr MirrorType kEnemyType{"enemy", sizeof(EnemyRow_t),
                                       kEnemyFields};

struct ScriptManTask_t {
  /* 0x000 */ u8 _pad000[0x510];
  /* 0x510 */ be_u32 areaState[80];
  /* 0x650 */ u8 _pad650[0x668 - 0x650];
  /* 0x668 */ be_u32 chapter;
  /* 0x66C */ u8 _pad66C[0x680 - 0x66C];
  /* 0x680 */ be_u32 windowOpen;
  /* 0x684 */ u8 _pad684[0x6A0 - 0x684];
  /* 0x6A0 */ be_u32 sceneState;
  /* 0x6A4 */ u8 _pad6A4[0x6F8 - 0x6A4];
  /* 0x6F8 */ be_u32 scriptVars;
  /* 0x6FC */ u8 _pad6FC[0x708 - 0x6FC];
  /* 0x708 */ be_u32 enemyZako;
  /* 0x70C */ be_u32 enemyBoss;
  /* 0x710 */ u8 _pad710[0x71C - 0x710];
  /* 0x71C */ be_u32 itemSkill;
  /* 0x720 */ be_u32 script;
  /* 0x724 */ u8 _pad724[0x77C - 0x724];
  /* 0x77C */ be_u32 miniMapTask;
  /* 0x780 */ u8 _pad780[0x798 - 0x780];
  /* 0x798 */ be_i32 bgmId;
  /* 0x79C */ u8 _pad79C[0x7AC - 0x79C];
  /* 0x7AC */ be_u32 bgmTask;
  /* 0x7B0 */ u8 _pad7B0[0x900 - 0x7B0];
  /* 0x900 */ be_u32 encounterMenuOpen;
  /* 0x904 */ be_f32 unk_0x904;
  /* 0x908 */ be_f32 unk_0x908;
  /* 0x90C */ be_f32 encounterBlend;
  /* 0x910 */ u8 _pad910[0x928 - 0x910];
  /* 0x928 */ be_u32 warpActive;
};
static_assert(offsetof(ScriptManTask_t, areaState) == 0x510);
static_assert(offsetof(ScriptManTask_t, chapter) == 0x668);
static_assert(offsetof(ScriptManTask_t, windowOpen) == 0x680);
static_assert(offsetof(ScriptManTask_t, sceneState) == 0x6A0);
static_assert(offsetof(ScriptManTask_t, scriptVars) == 0x6F8);
static_assert(offsetof(ScriptManTask_t, enemyZako) == 0x708);
static_assert(offsetof(ScriptManTask_t, enemyBoss) == 0x70C);
static_assert(offsetof(ScriptManTask_t, itemSkill) == 0x71C);
static_assert(offsetof(ScriptManTask_t, script) == 0x720);
static_assert(offsetof(ScriptManTask_t, miniMapTask) == 0x77C);
static_assert(offsetof(ScriptManTask_t, bgmId) == 0x798);
static_assert(offsetof(ScriptManTask_t, bgmTask) == 0x7AC);
static_assert(offsetof(ScriptManTask_t, encounterMenuOpen) == 0x900);
static_assert(offsetof(ScriptManTask_t, unk_0x904) == 0x904);
static_assert(offsetof(ScriptManTask_t, unk_0x908) == 0x908);
static_assert(offsetof(ScriptManTask_t, encounterBlend) == 0x90C);
static_assert(offsetof(ScriptManTask_t, warpActive) == 0x928);

class ScriptManTask : public Task {
public:
  ScriptManTask() = default;
  explicit ScriptManTask(u32 address) : Task(address) {}

  u32 Chapter() const;
  u32 Disc() const;
  static u32 DiscAt(u32 category, u32 combinedNum, u32 chapter);
  u32 SceneState() const;

  engine::Script Script() const;
  engine::ScriptVars Vars() const;
  engine::MiniMapTask MiniMap() const;

  // One piece of music of the game's own table. id is the one based number the
  // play_bgm opcode names.
  struct BGM {
    u32 id = 0;
    std::string name; // the cue name, such as BG_CITY001
  };

  // The sound effects the table also holds are not music and are left out of
  // every lookup.
  static std::optional<BGM> BGMById(u32 id);
  static std::optional<BGM> BGMNamed(std::string_view name);

  // The bgm the last change started, empty when the music is stopped or
  // fading out.
  std::optional<BGM> CurrentBGM() const;

  // The bgm the loaded map names as its own, empty when it names none.
  std::optional<BGM> MapBGM() const;

  // Each is false when the game is not on the field or the request names no
  // music.
  bool PlayBGM(u32 id);
  bool StopBGM(bool immediately);
  bool RestoreBGM();

  // The enemy tables of the live task, empty while there is none. Find
  // matches the developer name the row carries. Get takes
  // the id the engine looks up: the row number for EnemyZako, and the number
  // plus kEnemyBossIdBase for EnemyBoss.
  static const MirrorCollection &EnemyZako();
  static const MirrorCollection &EnemyBoss();

  // The battle map a fight on the loaded stage uses when its script names
  // none: the stage's row of default_battlemap.csv, or the engine's fallback.
  u32 BattleMap() const;

  // Whether the whole party had fallen when the last battle gave the field
  // back, and how many battles have. Engine thread only.
  static bool BattleLost();
  static u32 BattleReturns();

  static bool IsFieldFree();

  // The reason the game is not in free movement on the field, with no script,
  // scene event, movie, fade or battle running. Empty when it is.
  static std::string FieldBlocker();

  // The per-area block a map change clears when the area part of the stage
  // changes.
  void ClearAreaState();

  // What the camp warp writes on the task after it queues the load.
  void MarkWarpActive();

  // Warps to the stage a stem names, placing the party at a spawn entry. Any
  // thread. It parses the stem and posts the request to the engine thread,
  // which fades out and refuses anywhere but free movement on the field.
  static void RequestWarp(std::string_view stem, u32 spawn);

  // Engine thread only, from the bdMainGameStep detour ahead of the step.
  // While a warp fades, queues the load the way the camp warp does once the
  // fade is done.
  static void PollWarp();

  // The ImpItemSkill task, the child that builds the item table, the skill
  // table and the effect pool from their files. Empty while there is none.
  Task ItemSkill() const;

  // Before the title launches.
  static void AttachTitle();

  // After the title unloaded. Clears the battle tally and a warp under way
  // without touching game memory.
  static void DetachTitle();
};

} // namespace bd::engine
