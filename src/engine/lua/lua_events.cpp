/**
 * @file    engine/lua/lua_events.cpp
 * @brief   What each engine event looks like to a script: the arguments its
 *          hook functions receive.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#include "engine/lua/lua_events.h"

#include <array>
#include <cstdint>
#include <format>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include <sol/sol.hpp>

#include "engine/db/game_tables.h"
#include "engine/lua/lua_mods.h"
#include "engine/lua/lua_state.h"

namespace bd::engine {

namespace {

i32 PushInteger(lua_State *L, lua_Integer value) {
  lua_pushinteger(L, value);
  return 1;
}

void PushItemSource(lua_State *L, std::optional<ItemSource> source) {
  const EnumEntry *entry =
      source ? kItemSourceSet.Holding(static_cast<u32>(*source)) : nullptr;
  if (entry)
    sol::stack::push(L, EnumMember::Of(kItemSourceSet, *entry));
  else
    lua_pushnil(L);
}

i32 PushItemChange(lua_State *L, u32 itemId, u32 count,
                   std::optional<ItemSource> source) {
  if (MirrorRecord row = GameTables::ItemTable().Get(itemId))
    sol::stack::push(L, std::move(row));
  else
    lua_pushnil(L);
  PushInteger(L, static_cast<lua_Integer>(count));
  PushItemSource(L, source);
  return 3;
}

constexpr std::array<LuaHookArg, 1> kSaveLoadedArgs{{
    {"table", "save",
     "How play started, the status of this mod's save table, and what the "
     "save holds.",
     "SaveInfo"},
}};
constexpr std::array<LuaHookArg, 1> kEnemySpawnedArgs{{
    {"Enemy?", "enemy",
     "The enemy that spawned, or nil when it has no character."},
}};
constexpr std::array<LuaHookArg, 1> kEnemyKOArgs{{
    {"Enemy?", "enemy",
     "The enemy that was knocked out, or nil when it has no character."},
}};
constexpr std::array<LuaHookArg, 1> kPostMapLoadedArgs{{
    {"table", "map", "The map.", "MapInfo"},
}};
constexpr std::array<LuaHookArg, 1> kMapArgs{{
    {"table", "map", "The map that loads.", "MapInfo"},
}};
constexpr std::array<LuaHookArg, 1> kMemberSpawnedArgs{{
    {"Member?", "member",
     "The member that spawned, or nil when it has no character."},
}};
constexpr std::array<LuaHookArg, 1> kMemberKOArgs{{
    {"Member?", "member",
     "The member that was knocked out, or nil when it has no character."},
}};
constexpr std::array<LuaHookArg, 1> kNothingCollectedArgs{{
    {"number", "total",
     "The new count of search points that held nothing."},
}};
constexpr std::array<LuaHookArg, 2> kGoldChangedArgs{{
    {"number", "previous", "The gold before the change."},
    {"number", "current", "The gold after the change."},
}};
constexpr std::array<LuaHookArg, 4> kPostItemAddedArgs{{
    {"DBRow?", "item", "The db.item row, or nil when the item has no row."},
    {"number", "count", "The number added."},
    {"ITEM_SOURCE?", "source",
     "Where the items came from. nil for a source with no ITEM_SOURCE_ "
     "member, such as the game's debug screens."},
    {"ItemLocation?", "location",
     "The pickup point the items came from, or nil when the source has none.",
     "ItemLocation"},
}};
constexpr std::array<LuaHookArg, 3> kItemRemovedArgs{{
    {"DBRow?", "item", "The db.item row, or nil when the item has no row."},
    {"number", "count", "The number removed."},
    {"ITEM_SOURCE?", "source",
     "What removed the items. nil for a source with no ITEM_SOURCE_ member, "
     "such as the game's debug screens."},
}};
constexpr std::array<LuaHookArg, 1> kMemberAddedArgs{{
    {"Member?", "member",
     "The member that joined, or nil when it has no character."},
}};
constexpr std::array<LuaHookArg, 1> kPartyLeaderChangedArgs{{
    {"Member?", "leader",
     "The new leader, or nil when it has no character."},
}};
constexpr std::array<LuaHookArg, 1> kEventStartedArgs{{
    {"number", "event_id", "The event id."},
}};
constexpr std::array<LuaHookArg, 1> kEventEndedArgs{{
    {"number", "event_id", "The event id."},
}};
constexpr std::array<LuaHookArg, 1> kTickArgs{{
    {"number", "tick", "The game tick count."},
}};
constexpr std::array<LuaHookArg, 1> kScriptOpArgs{{
    {"table", "op", "The instruction about to run.", "ScriptOp"},
}};
constexpr std::array<LuaHookArg, 2> kBattleDamageArgs{{
    {"Chara?", "target",
     "The Member or Enemy that was hit. nil for any other target."},
    {"DamageInfo", "damage",
     "The hit. A handler can change its stages. The value is valid only "
     "during the call."},
}};
constexpr std::array<LuaHookArg, 2> kBattleDamageDealtArgs{{
    {"Chara?", "target",
     "The Member or Enemy that was hit. nil for any other target."},
    {"DamageInfo", "damage",
     "The hit with its final amount. The value is valid only during the "
     "call."},
}};

constexpr std::array<LuaHookArg, 4> kPreItemAddedArgs{{
    {"DBRow?", "item", "The db.item row, or nil when the item has no row."},
    {"number", "count", "The number the source adds."},
    {"ITEM_SOURCE", "source", "Where the items come from."},
    {"ItemLocation?", "location",
     "The pickup point the items come from, or nil when the source has none.",
     "ItemLocation"},
}};

constexpr std::array<LuaHookArg, 3> kPreGoldAddedArgs{{
    {"number", "amount", "The gold the source adds."},
    {"ITEM_SOURCE", "source", "Where the gold comes from."},
    {"ItemLocation?", "location",
     "The pickup point the gold comes from, or nil when the source has none.",
     "ItemLocation"},
}};

constexpr std::array<LuaHookArg, 3> kPreMedalsAddedArgs{{
    {"number", "count", "The medals the source adds."},
    {"ITEM_SOURCE", "source", "Where the medals come from."},
    {"ItemLocation?", "location",
     "The pickup point the medals come from, or nil when the source has "
     "none.",
     "ItemLocation"},
}};

constexpr std::array<LuaHookArg, 1> kPreSearchPointExaminedArgs{{
    {"ItemLocation", "location",
     "The search point, as map.GetLocations lists it. Its item is nil for a "
     "point that holds gold, medals or nothing.",
     "ItemLocation"},
}};

constexpr std::array<LuaReturn, 2> kPreItemAddedReturns{{
    {"boolean|ITEM|DBRow|integer?",
     "False stops the add. True lets the add go on unchanged. An ITEM_ "
     "member, a db.item row or an item id adds that item in place of the "
     "original item."},
    {"integer?",
     "The number of the replacement item to add. 1 to 99. nil adds the "
     "original count."},
}};

constexpr std::array<LuaReturn, 1> kPreGoldAddedReturns{{
    {"boolean|integer?",
     "False stops the add. True lets the add go on unchanged. An integer "
     "from 1 to 99999999 adds that much gold in place of the original amount. "
     "The gold held is at most 99999999."},
}};

constexpr std::array<LuaReturn, 1> kPreMedalsAddedReturns{{
    {"boolean|integer?",
     "False stops the add. True lets the add go on unchanged. An integer "
     "from 1 to 9999 adds that many medals in place of the original count. "
     "The medals held are at most 9999."},
}};

constexpr std::array<LuaReturn, 2> kPreSearchPointExaminedReturns{{
    {"boolean|ITEM|DBRow|integer|SEARCH_KIND?",
     "An ITEM_ member, a db.item row or an item id puts that item in the "
     "point in place of what it holds. SEARCH_KIND_GOLD puts gold in it. True "
     "leaves the point as it is. False and the other SEARCH_KIND_ members are "
     "not accepted."},
    {"integer?",
     "The item count or the gold amount. With an item, 1 to 99, and nil is "
     "1. With SEARCH_KIND_GOLD, 1 to 99999999, and nil is not accepted."},
}};

constexpr LuaField kPreGoldAddedReturnField{
    .name = "amount", .low = 1, .high = 99999999};
constexpr LuaField kPreMedalsAddedReturnField{
    .name = "count", .low = 1, .high = 9999};

constexpr std::string_view kPreItemAddedReturn = "the OnPreItemAdded return";

const std::array<LuaField, 2> kPreItemAddedReturnFields{{
    {.name = "item",
     .type = FieldType::kRow,
     .set = &kItemSet,
     .low = 1,
     .high = UINT32_MAX,
     .rows = &GameTables::ItemTable()},
    {.name = "count", .low = 1, .high = 99},
}};

constexpr std::string_view kPreSearchPointExaminedReturn =
    "the OnPreSearchPointExamined return";
constexpr std::string_view kSearchPointFillWhat =
    "a member of ITEM_, a db.item row, the id of a db.item row, "
    "SEARCH_KIND_GOLD or true";
constexpr u32 kFillCountDefault = 1;

constexpr std::array<LuaReturn, 1> kScriptOpReturns{{
    {"boolean", "True skips the instruction."},
}};

constexpr std::array<LuaHook, 31> kLuaHooks{{
    {.name = BattleStarted::kName, .text = "Runs when a battle starts."},
    {.name = BattleEnded::kName, .text = "Runs when a battle ends."},
    {.name = EnemySpawned::kName,
     .args = kEnemySpawnedArgs,
     .text = "Runs when an enemy spawns."},
    {.name = EnemyKO::kName,
     .args = kEnemyKOArgs,
     .text = "Runs when an enemy is knocked out."},
    {.name = GameOverShown::kName,
     .text = "Runs when the game over screen shows."},
    {.name = SummonStarted::kName, .text = "Runs when a summon starts."},
    {.name = SaveLoaded::kName,
     .args = kSaveLoadedArgs,
     .text = "Runs once when play starts, before any other hook of that play. "
             "A retry after a game over counts as a start. The game state and "
             "the save table of every mod are loaded from the save. The first "
             "map is not "
             "loaded yet. Member:GetPos returns nil until OnPostMapLoaded, and "
             "save.map names the map that loads next."},
    {.name = PostMapLoaded::kName,
     .args = kPostMapLoadedArgs,
     .text = "Runs after a map loads. OnPreMapUnloaded of the map it replaces "
             "runs first."},
    {.name = PreMapUnloaded::kName,
     .args = kPostMapLoadedArgs,
     .text = "Runs when a map unloads, before OnPostMapLoaded of the map that "
             "replaces it. When play ends, it runs for every loaded map before "
             "OnPreSaveUnloaded, and the map functions fail inside it."},
    {.name = MemberSpawned::kName,
     .args = kMemberSpawnedArgs,
     .text = "Runs when a party member spawns."},
    {.name = MemberKO::kName,
     .args = kMemberKOArgs,
     .text = "Runs when a party member is knocked out."},
    {.name = NothingCollected::kName,
     .args = kNothingCollectedArgs,
     .text = "Runs when an examined search point holds nothing."},
    {.name = GoldChanged::kName,
     .args = kGoldChangedArgs,
     .text = "Runs when a scene script changes the gold the party holds."},
    {.name = PostItemAdded::kName,
     .args = kPostItemAddedArgs,
     .text = "Runs after items are added to the inventory, from any source. "
             "Does not run while a save restores."},
    {.name = ItemRemoved::kName,
     .args = kItemRemovedArgs,
     .text = "Runs after items are removed from the inventory. Does not run "
             "while a save restores."},
    {.name = MemberAdded::kName,
     .args = kMemberAddedArgs,
     .text = "Runs when a member joins the party."},
    {.name = PartyLeaderChanged::kName,
     .args = kPartyLeaderChangedArgs,
     .text = "Runs when the party leader changes."},
    {.name = EventStarted::kName,
     .args = kEventStartedArgs,
     .text = "Runs when an event scene starts."},
    {.name = EventEnded::kName,
     .args = kEventEndedArgs,
     .text = "Runs when an event scene ends."},
    {.name = StaffRollStarted::kName,
     .text = "Runs when the ending staff roll starts."},
    {.name = kLuaTickEvent,
     .args = kTickArgs,
     .text = "Runs once per game tick."},
    {.name = kLuaPreMapLoadedEvent,
     .args = kMapArgs,
     .text = "Runs while a map loads, before its entries are built. The map "
             "functions that add entries work inside it."},
    {.name = kLuaPreScriptOpRunEvent,
     .args = kScriptOpArgs,
     .returns = kScriptOpReturns,
     .text = "Runs before a scene script instruction runs."},
    {.name = kLuaPreItemAddedEvent,
     .args = kPreItemAddedArgs,
     .returns = kPreItemAddedReturns,
     .text = "Runs before items are added to the inventory, for every "
             "ITEM_SOURCE_ member except ITEM_SOURCE_BATTLE, ITEM_SOURCE_CAMP "
             "and ITEM_SOURCE_EQUIPMENT. Does not run while a save restores. "
             "For a shop it runs for each entry of the cart before the "
             "payment. A stopped entry costs nothing, and a replaced entry "
             "costs the listed price."},
    {.name = kLuaPreGoldAddedEvent,
     .args = kPreGoldAddedArgs,
     .returns = kPreGoldAddedReturns,
     .text = "Runs before a chest, a scene script or a search point adds "
             "gold. No other source runs it. A stopped chest or scene script "
             "skips its instruction. A stopped search point adds nothing and "
             "counts as taken."},
    {.name = kLuaPreMedalsAddedEvent,
     .args = kPreMedalsAddedArgs,
     .returns = kPreMedalsAddedReturns,
     .text = "Runs before a chest, a scene script or a search point adds "
             "medals. No other source runs it. A stopped chest or scene "
             "script skips its instruction. A stopped search point adds "
             "nothing and counts as taken."},
    {.name = kLuaPreSearchPointExaminedEvent,
     .args = kPreSearchPointExaminedArgs,
     .returns = kPreSearchPointExaminedReturns,
     .text = "Runs when the user examines a search point that "
             "map.GetLocations lists, nothing spots included, before the game "
             "gives what the point holds. A handler can put an item or gold in "
             "the point in place of what it holds. The game gives it as from a "
             "point that holds it, and sets the flag of the point when the add "
             "succeeds. OnPreItemAdded or OnPreGoldAdded then runs with "
             "ITEM_SOURCE_SEARCH_POINT and the same location. Does not run "
             "while the point is locked."},
    {.name = kLuaPreDamageAppliedEvent,
     .args = kBattleDamageArgs,
     .text = "Runs for each hit before its damage applies."},
    {.name = kLuaPostDamageAppliedEvent,
     .args = kBattleDamageDealtArgs,
     .text = "Runs for each hit after its damage applies."},
    {.name = kLuaPreSaveWrittenEvent,
     .text = "Runs before the game captures its state for a save, or for the "
             "restart point of a game over. The save goes on after an "
             "error."},
    {.name = kLuaPreSaveUnloadedEvent,
     .text = "Runs when play of a save ends, on a return to the title and "
             "before a retry after a game over. Later changes to the save "
             "table are not saved."},
}};

constexpr size_t kHostHooks = 11;

constexpr bool HasRow(std::string_view name) {
  for (const LuaHook &hook : kLuaHooks)
    if (hook.name == name)
      return true;
  return false;
}

template <class... E> constexpr bool EveryEventHasRow(EventList<E...>) {
  return (HasRow(E::kName) && ...);
}

template <class... E> constexpr size_t EventCount(EventList<E...>) {
  return sizeof...(E);
}

static_assert(EveryEventHasRow(AllEvents{}),
              "an event of AllEvents has no row in kLuaHooks");
static_assert(kLuaHooks.size() == EventCount(AllEvents{}) + kHostHooks,
              "kLuaHooks holds a row that is no event");

} // namespace

std::span<const LuaHook> LuaHooks() { return kLuaHooks; }

const LuaHook *FindLuaHook(std::string_view name) {
  for (const LuaHook &hook : kLuaHooks)
    if (hook.name == name)
      return &hook;
  return nullptr;
}

i32 PushArguments(lua_State *, const BattleStarted &) { return 0; }
i32 PushArguments(lua_State *, const BattleEnded &) { return 0; }
i32 PushArguments(lua_State *, const GameOverShown &) { return 0; }
i32 PushArguments(lua_State *, const StaffRollStarted &) { return 0; }
i32 PushArguments(lua_State *, const SummonStarted &) { return 0; }
i32 PushArguments(lua_State *L, const SaveLoaded &) {
  PushSaveInfo(L);
  return 1;
}

i32 PushArguments(lua_State *L, const EnemySpawned &e) {
  PushEnemy(L, e.enemy);
  return 1;
}

i32 PushArguments(lua_State *L, const EnemyKO &e) {
  PushEnemy(L, e.enemy);
  return 1;
}

i32 PushArguments(lua_State *L, const PostMapLoaded &e) {
  sol::table t = MapTable(sol::state_view(L), e.script);
  t["display_name"] = e.script.DisplayName();
  t.push(L);
  return 1;
}

i32 PushMapTable(lua_State *L, const LoadedMap &map) {
  sol::table t =
      MapTable(sol::state_view(L), map.category, map.area * 100u + map.sub);
  t["display_name"] = map.displayName;
  t.push(L);
  return 1;
}

i32 PushArguments(lua_State *L, const MemberSpawned &e) {
  PushMember(L, e.member);
  return 1;
}

i32 PushArguments(lua_State *L, const MemberKO &e) {
  PushMember(L, e.member);
  return 1;
}

i32 PushArguments(lua_State *L, const MemberAdded &e) {
  PushMember(L, e.member);
  return 1;
}

i32 PushArguments(lua_State *L, const PartyLeaderChanged &e) {
  PushMember(L, e.leader);
  return 1;
}

i32 PushArguments(lua_State *L, const NothingCollected &e) {
  return PushInteger(L, static_cast<lua_Integer>(e.total));
}

i32 PushArguments(lua_State *L, const GoldChanged &e) {
  PushInteger(L, static_cast<lua_Integer>(e.previous));
  PushInteger(L, static_cast<lua_Integer>(e.current));
  return 2;
}

i32 PushArguments(lua_State *L, const PostItemAdded &e) {
  PushItemChange(L, e.itemId, e.count, e.source);
  if (e.location)
    PushItemLocation(L, *e.location);
  else
    lua_pushnil(L);
  return 4;
}

void PushItemLocation(lua_State *L, const ItemLocationKey &location) {
  sol::table t = sol::state_view(L).create_table();
  t["key"] = location.key;
  PushItemSource(L, location.source);
  t["source"] = sol::stack::pop<sol::object>(L);
  t["map"] = location.map;
  const auto set = [&t](const char *name, std::optional<u32> value) {
    if (value)
      t[name] = static_cast<lua_Integer>(*value);
  };
  set("entry", location.entry);
  set("enemy", location.enemy);
  set("var", location.var);
  set("value", location.value);
  set("flag", location.flag);
  set("shop", location.shop);
  if (location.item)
    if (MirrorRecord row = GameTables::ItemTable().Get(*location.item))
      t["item"] = std::move(row);
  if (const EnumEntry *kind =
          location.kind ? kSearchKindSet.Holding(*location.kind) : nullptr)
    t["kind"] = EnumMember::Of(kSearchKindSet, *kind);
  t.push(L);
}

i32 PushArguments(lua_State *L, const ItemRemoved &e) {
  return PushItemChange(L, e.itemId, e.count, e.source);
}

i32 PushArguments(lua_State *L, const EventStarted &e) {
  return PushInteger(L, static_cast<lua_Integer>(e.eventId));
}

i32 PushArguments(lua_State *L, const EventEnded &e) {
  return PushInteger(L, static_cast<lua_Integer>(e.eventId));
}

namespace {

std::optional<u32> RunAmountAdded(std::string_view event, u32 offered,
                                  const LuaField &field,
                                  const std::function<i32(lua_State *)> &fill) {
  LuaMods &mods = LuaMods::Get();
  if (!mods.HasHandlers(event))
    return offered;
  const std::string call = std::format("the {} return", event);
  u32 added = offered;
  bool stopped = false;
  mods.Forward(event, fill, {},
               [&](lua_State *L) -> std::optional<std::string> {
                 if (lua_isboolean(L, -1) && !lua_toboolean(L, -1)) {
                   stopped = true;
                   return std::nullopt;
                 }
                 if (lua_isboolean(L, -1))
                   return std::nullopt;
                 int whole = 0;
                 const lua_Integer n = lua_type(L, -1) == LUA_TNUMBER
                                           ? lua_tointegerx(L, -1, &whole)
                                           : 0;
                 if (!whole)
                   return field.Message(call);
                 if (std::optional<std::string> refused =
                         field.CheckWhole(call, n))
                   return refused;
                 added = static_cast<u32>(n);
                 return std::nullopt;
               });
  if (stopped)
    return std::nullopt;
  return added;
}

std::optional<u32> ReturnedItem(lua_State *L) {
  const LuaField &itemField = kPreItemAddedReturnFields[0];
  const std::optional<lua_Integer> id = ItemIdAt(L, -2);
  if (!id || *id < itemField.low || *id > itemField.high ||
      !GameTables::ItemTable().Get(static_cast<u32>(*id)))
    return std::nullopt;
  return static_cast<u32>(*id);
}

std::optional<std::string> ReadReturnedWhole(lua_State *L,
                                             std::string_view call,
                                             const LuaField &field,
                                             u32 &value) {
  int whole = 0;
  const lua_Integer n =
      lua_type(L, -1) == LUA_TNUMBER ? lua_tointegerx(L, -1, &whole) : 0;
  if (!whole)
    return field.Message(call);
  if (std::optional<std::string> refused = field.CheckWhole(call, n))
    return refused;
  value = static_cast<u32>(n);
  return std::nullopt;
}

std::optional<std::string> ReadReplacement(lua_State *L, u32 offered,
                                           ItemSaveData::Item &added) {
  const std::optional<u32> id = ReturnedItem(L);
  if (!id)
    return kPreItemAddedReturnFields[0].Message(kPreItemAddedReturn);
  u32 count = offered;
  if (!lua_isnil(L, -1)) {
    if (std::optional<std::string> refused = ReadReturnedWhole(
            L, kPreItemAddedReturn, kPreItemAddedReturnFields[1], count))
      return refused;
  }
  added = {*id, count};
  return std::nullopt;
}

std::optional<std::string>
ReadSearchPointFill(lua_State *L, std::optional<SearchPointFill> &fill) {
  if (lua_isboolean(L, -2) && lua_toboolean(L, -2))
    return std::nullopt;
  const auto kind = sol::stack::check_get<EnumMember *>(L, -2);
  if (kind && *kind && (*kind)->set == kSearchKindSet.name &&
      (*kind)->value == static_cast<u32>(GimmickKind::Gold)) {
    u32 amount = 0;
    if (std::optional<std::string> refused =
            ReadReturnedWhole(L, kPreSearchPointExaminedReturn,
                              kPreGoldAddedReturnField, amount))
      return refused;
    fill = SearchPointFill{.kind = GimmickKind::Gold, .count = amount};
    return std::nullopt;
  }
  const std::optional<u32> id = ReturnedItem(L);
  if (!id)
    return LuaField::Is(kPreSearchPointExaminedReturn,
                        kPreItemAddedReturnFields[0].name,
                        kSearchPointFillWhat);
  u32 count = kFillCountDefault;
  if (!lua_isnil(L, -1)) {
    if (std::optional<std::string> refused =
            ReadReturnedWhole(L, kPreSearchPointExaminedReturn,
                              kPreItemAddedReturnFields[1], count))
      return refused;
  }
  fill =
      SearchPointFill{.kind = GimmickKind::Item, .item = *id, .count = count};
  return std::nullopt;
}

void PushOptionalLocation(lua_State *L, const ItemOrigin &origin) {
  if (origin.location)
    PushItemLocation(L, *origin.location);
  else
    lua_pushnil(L);
}

i32 PushAmountAdded(lua_State *L, u32 amount, const ItemOrigin &origin) {
  PushInteger(L, static_cast<lua_Integer>(amount));
  PushItemSource(L, origin.source);
  PushOptionalLocation(L, origin);
  return 3;
}

} // namespace

std::optional<ItemSaveData::Item> RunPreItemAdded(const PreItemAdded &e) {
  ItemSaveData::Item added{e.itemId, e.count};
  LuaMods &mods = LuaMods::Get();
  if (!mods.HasHandlers(kLuaPreItemAddedEvent))
    return added;
  bool stopped = false;
  mods.Forward(
      kLuaPreItemAddedEvent,
      [&e](lua_State *L) {
        PushItemChange(L, e.itemId, e.count, e.origin.source);
        PushOptionalLocation(L, e.origin);
        return i32{4};
      },
      {},
      [&e, &added, &stopped](lua_State *L) -> std::optional<std::string> {
        if (lua_isboolean(L, -2) && !lua_toboolean(L, -2)) {
          stopped = true;
          return std::nullopt;
        }
        if (lua_isboolean(L, -2))
          return std::nullopt;
        return ReadReplacement(L, e.count, added);
      });
  if (stopped)
    return std::nullopt;
  return added;
}

std::optional<u32> RunPreGoldAdded(const PreGoldAdded &e) {
  return RunAmountAdded(kLuaPreGoldAddedEvent, e.amount,
                        kPreGoldAddedReturnField, [&e](lua_State *L) {
                          return PushAmountAdded(L, e.amount, e.origin);
                        });
}

std::optional<u32> RunPreMedalsAdded(const PreMedalsAdded &e) {
  return RunAmountAdded(kLuaPreMedalsAddedEvent, e.count,
                        kPreMedalsAddedReturnField, [&e](lua_State *L) {
                          return PushAmountAdded(L, e.count, e.origin);
                        });
}

std::optional<SearchPointFill>
RunPreSearchPointExamined(const ItemLocationKey &location) {
  LuaMods &mods = LuaMods::Get();
  if (!mods.HasHandlers(kLuaPreSearchPointExaminedEvent))
    return std::nullopt;
  std::optional<SearchPointFill> fill;
  mods.Forward(
      kLuaPreSearchPointExaminedEvent,
      [&location](lua_State *L) {
        PushItemLocation(L, location);
        return i32{1};
      },
      {},
      [&fill](lua_State *L) { return ReadSearchPointFill(L, fill); });
  return fill;
}

i32 PushTickArguments(lua_State *L, u64 tick) {
  return PushInteger(L, static_cast<lua_Integer>(tick));
}

} // namespace bd::engine
