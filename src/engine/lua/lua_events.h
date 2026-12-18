/**
 * @file    engine/lua/lua_events.h
 * @brief   What each engine event looks like to a script: the arguments its
 *          hook functions receive.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#pragma once

#include <array>
#include <optional>
#include <span>
#include <string_view>

#include "engine/events.h"
#include "engine/gmk/gimmicks.h"
#include "engine/lua/lua_script_op.h"
#include "engine/lua/lua_state.h"
#include "engine/save/item_save_data.h"
#include "engine/save/save_manager.h"

struct lua_State;

namespace bd::engine {

struct LoadedMap;

// Each pushes the event's arguments and returns how many. The values are
// copied out here because the objects an event carries do not outlive the
// publish, and a script would keep them.
i32 PushArguments(lua_State *L, const BattleStarted &e);
i32 PushArguments(lua_State *L, const BattleEnded &e);
i32 PushArguments(lua_State *L, const EnemySpawned &e);
i32 PushArguments(lua_State *L, const EnemyKO &e);
i32 PushArguments(lua_State *L, const GameOverShown &e);
i32 PushArguments(lua_State *L, const SummonStarted &e);
i32 PushArguments(lua_State *L, const SaveLoaded &e);
i32 PushArguments(lua_State *L, const PostMapLoaded &e);
i32 PushMapTable(lua_State *L, const LoadedMap &map);
i32 PushArguments(lua_State *L, const MemberSpawned &e);
i32 PushArguments(lua_State *L, const MemberKO &e);
i32 PushArguments(lua_State *L, const NothingCollected &e);
i32 PushArguments(lua_State *L, const GoldChanged &e);
i32 PushArguments(lua_State *L, const PostItemAdded &e);
i32 PushArguments(lua_State *L, const ItemRemoved &e);
void PushItemLocation(lua_State *L, const ItemLocationKey &location);
i32 PushArguments(lua_State *L, const MemberAdded &e);
i32 PushArguments(lua_State *L, const PartyLeaderChanged &e);
i32 PushArguments(lua_State *L, const EventStarted &e);
i32 PushArguments(lua_State *L, const EventEnded &e);
i32 PushArguments(lua_State *L, const StaffRollStarted &e);

inline constexpr const char *kLuaTickEvent = "OnTick";
inline constexpr const char *kLuaPreMapLoadedEvent = "OnPreMapLoaded";
i32 PushTickArguments(lua_State *L, u64 tick);

inline constexpr const char *kLuaPreDamageAppliedEvent = "OnPreDamageApplied";
inline constexpr const char *kLuaPostDamageAppliedEvent = "OnPostDamageApplied";
inline constexpr const char *kLuaPreSaveWrittenEvent = "OnPreSaveWritten";
inline constexpr const char *kLuaPreSaveUnloadedEvent = "OnPreSaveUnloaded";
inline constexpr const char *kLuaPreItemAddedEvent = "OnPreItemAdded";
inline constexpr const char *kLuaPreGoldAddedEvent = "OnPreGoldAdded";
inline constexpr const char *kLuaPreMedalsAddedEvent = "OnPreMedalsAdded";
inline constexpr const char *kLuaPreSearchPointExaminedEvent =
    "OnPreSearchPointExamined";

inline constexpr std::array<EnumEntry, 4> kSaveStartEntries{{
    {.name = "new_game",
     .value = static_cast<u32>(SaveStart::kNewGame),
     .text = "A new game from the title menu."},
    {.name = "load_game",
     .value = static_cast<u32>(SaveStart::kLoadGame),
     .text = "A save loaded from the title menu."},
    {.name = "new_game_plus",
     .value = static_cast<u32>(SaveStart::kNewGamePlus),
     .text = "New Game+ from the title menu. The characters come from the "
             "save and the story starts over."},
    {.name = "retry",
     .value = static_cast<u32>(SaveStart::kRetry),
     .text = "A retry after a game over, from the last restart point."},
}};

inline constexpr EnumSet kSaveStartSet{"save_start", kSaveStartEntries};

inline constexpr std::array<EnumEntry, 3> kSaveStatusEntries{{
    {.name = "ok",
     .value = static_cast<u32>(SaveStatus::kOk),
     .text = "The table holds what this mod last wrote for this save, or "
             "play started as a new game."},
    {.name = "missing",
     .value = static_cast<u32>(SaveStatus::kMissing),
     .text = "The save holds no table of this mod, such as a save made "
             "before the mod was added. The table starts empty."},
    {.name = "stale",
     .value = static_cast<u32>(SaveStatus::kStale),
     .text = "The save changed after this mod last wrote its table, such as "
             "a save made while the mod was turned off. The table holds what "
             "the mod last wrote."},
}};

inline constexpr EnumSet kSaveStatusSet{"save_status", kSaveStatusEntries};

inline constexpr std::array<EnumEntry, 12> kItemSourceEntries{{
    {.name = "script",
     .value = static_cast<u32>(ItemSource::kScript),
     .text = "A scene script instruction outside a chest."},
    {.name = "chest",
     .value = static_cast<u32>(ItemSource::kChest),
     .text = "A treasure chest."},
    {.name = "search_point",
     .value = static_cast<u32>(ItemSource::kSearchPoint),
     .text = "A search point on the field."},
    {.name = "victory_drop",
     .value = static_cast<u32>(ItemSource::kVictoryDrop),
     .text = "An item a beaten enemy leaves on the field after a battle."},
    {.name = "shop",
     .value = static_cast<u32>(ItemSource::kShop),
     .text = "A purchase or a sale in a shop."},
    {.name = "steal",
     .value = static_cast<u32>(ItemSource::kSteal),
     .text = "A steal in battle, by the party or by an enemy."},
    {.name = "battle",
     .value = static_cast<u32>(ItemSource::kBattle),
     .text = "An item used in battle, or a stolen item returned when the "
             "enemy that stole it is beaten."},
    {.name = "camp",
     .value = static_cast<u32>(ItemSource::kCamp),
     .text = "An item used from the camp menu."},
    {.name = "equipment",
     .value = static_cast<u32>(ItemSource::kEquipment),
     .text = "An accessory equipped, or one returned to the inventory."},
    {.name = "minigame",
     .value = static_cast<u32>(ItemSource::kMinigame),
     .text = "A minigame prize."},
    {.name = "download",
     .value = static_cast<u32>(ItemSource::kDownload),
     .text = "Downloadable content."},
    {.name = "mod",
     .value = static_cast<u32>(ItemSource::kMod),
     .text = "A mod call to inventory.Add, inventory.Remove or "
             "Dialog:AddItem."},
}};

inline constexpr EnumSet kItemSourceSet{"item_source", kItemSourceEntries};

inline constexpr std::array<EnumEntry, 4> kSearchKindEntries{{
    {.name = "nothing",
     .value = static_cast<u32>(GimmickKind::Nothing),
     .text = "A nothing spot, a search point that gives nothing when "
             "examined."},
    {.name = "item",
     .value = static_cast<u32>(GimmickKind::Item),
     .text = "A search point that holds an item."},
    {.name = "gold",
     .value = static_cast<u32>(GimmickKind::Gold),
     .text = "A search point that holds gold."},
    {.name = "medal",
     .value = static_cast<u32>(GimmickKind::Medal),
     .text = "A search point that holds medals."},
}};

inline constexpr EnumSet kSearchKindSet{"search_kind", kSearchKindEntries};

// One value a hook function receives, in the order PushArguments pushes it.
struct LuaHookArg {
  const char *type;
  const char *name;
  const char *text;
  // The LuaStruct a table argument is.
  std::string_view table = {};
};

// One event a script can hook. A handler's return value is read only for an
// event with returns.
struct LuaHook {
  std::string_view name;
  std::span<const LuaHookArg> args;
  std::span<const LuaReturn> returns;
  const char *text = nullptr;
};

// Every event of AllEvents, then OnTick, OnPreMapLoaded, OnPreScriptOpRun,
// OnPreItemAdded, OnPreGoldAdded, OnPreMedalsAdded, OnPreSearchPointExamined,
// OnPreDamageApplied, OnPostDamageApplied, OnPreSaveWritten and
// OnPreSaveUnloaded.
std::span<const LuaHook> LuaHooks();

// Null for a name that is no event.
const LuaHook *FindLuaHook(std::string_view name);

struct BattleDamage;

// Engine thread. Offers the stages of a hit to every mod and leaves what a
// handler set in damage. Does nothing when no mod handles OnPreDamageApplied.
void RunBattleDamage(BattleDamage &damage);

// Engine thread. Tells every mod what a hit came to.
void RunBattleDamageDealt(const BattleDamage &damage);

// One application of an effect row written in Lua, after the chance roll and
// the mode stage. effect is the file id, source is empty for an item, a
// reactive row or a camp item, and skill and item are 0 when the row comes
// from neither.
struct LuaEffectApply {
  u32 effect = 0;
  Chara target;
  Chara source;
  i32 value = 0;
  i32 duration = 0;
  i32 rate = 0;
  u32 skill = 0;
  u32 item = 0;
  bool inBattle = false;
};

// Engine thread. Calls the function of the row and returns the result code of
// bdSkillEffectApply: 2 for applied, 1 for missed and 0 for no effect. A row
// whose function raised returns 0.
u32 RunLuaEffect(const LuaEffectApply &apply);

struct PreItemAdded {
  u32 itemId = 0;
  u32 count = 0;
  ItemOrigin origin;
};

std::optional<ItemSaveData::Item> RunPreItemAdded(const PreItemAdded &e);

struct PreGoldAdded {
  u32 amount = 0;
  ItemOrigin origin;
};

std::optional<u32> RunPreGoldAdded(const PreGoldAdded &e);

struct PreMedalsAdded {
  u32 count = 0;
  ItemOrigin origin;
};

std::optional<u32> RunPreMedalsAdded(const PreMedalsAdded &e);

struct SearchPointFill {
  GimmickKind kind = GimmickKind::Item;
  u32 item = 0;
  u32 count = 0; // the gold amount for GimmickKind::Gold
};

std::optional<SearchPointFill>
RunPreSearchPointExamined(const ItemLocationKey &location);

} // namespace bd::engine
