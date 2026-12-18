/**
 * @file    engine/lua/lua_state.cpp
 * @brief   The state libraries a mod's script sees: party, battle,
 *          inventory, bgm, sound, game and the enum constants, each returning
 *          handles or plain values copied at the call.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#include "engine/lua/lua_state.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <format>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include <rex/ppc/hook.h>

#include "core/logging.h"
#include "engine/battle/battle_task.h"
#include "engine/battle/ene_task.h"
#include "engine/chara/field_player_entity.h"
#include "engine/chara/player.h"
#include "engine/chara/ply_task.h"
#include "engine/db/game_tables.h"
#include "engine/game/game.h"
#include "engine/lua/lua_events.h"
#include "engine/lua/lua_map.h"
#include "engine/lua/lua_mirror.h"
#include "engine/lua/lua_mod.h"
#include "engine/lua/lua_models.h"
#include "engine/lua/lua_mods.h"
#include "engine/lua/lua_runner.h"
#include "engine/lua/lua_script_op.h"
#include "engine/save/play_record.h"
#include "engine/save/save.h"
#include "engine/script/script_man_task.h"
#include "engine/script/stage_record.h"
#include "engine/sound/sfx.h"
#include "engine/task.h"

REX_IMPORT(__imp__bdInventoryAddItem, InventoryAddItem, i32(u32, i32, i32));
REX_IMPORT(__imp__bdInventoryRemoveItem, InventoryRemoveItem,
           i32(u32, i32, i32));

namespace bd::engine {

EnumMember EnumMember::Of(const EnumSet &set, const EnumEntry &entry) {
  return {std::string(set.name), entry.value, std::string(entry.name)};
}

namespace {

using Int = lua_Integer;
using OptInt = sol::optional<Int>;
using OptTable = sol::optional<sol::table>;

constexpr Int kWordMin = -(Int{1} << 31);
constexpr Int kWordMax = (Int{1} << 32) - 1;

// Script variable numbers below this are scene locals, from here up they are
// globals.
constexpr u32 kFirstGlobalVar = 256;

constexpr double kDamageMax = 2147483647.0;

Int Value(u32 v) { return static_cast<Int>(v); }

// Below 2^53, where a double still holds every whole number.
constexpr i64 kWholeMax = 9'000'000'000'000'000;

constexpr u32 kAbilityTrance = 16;
constexpr u32 kAbilityDowble = 40;
constexpr u32 kAbilityProtection = 44;
constexpr u32 kAbilityCaution = 69;
constexpr u32 kAbilityInvalid = 77;

constexpr std::array<EffectType, 28> kEffectTypesTimed{
    EffectType::kSleepResistance,     EffectType::kKelolonResistance,
    EffectType::kDizzyResistance,     EffectType::kPoisonResistance,
    EffectType::kParalysisResistance, EffectType::kPanicResistance,
    EffectType::kStinkResistance,     EffectType::kPetrifyResistance,
    EffectType::kStunResistance,      EffectType::kCancelResistance,
    EffectType::kNonElementalResistance, EffectType::kFireResistance,
    EffectType::kWaterResistance,     EffectType::kEarthResistance,
    EffectType::kWindResistance,      EffectType::kPhysicalAttack,
    EffectType::kPhysicalDefense,     EffectType::kPhysicalAccuracy,
    EffectType::kPhysicalEvasion,     EffectType::kMagicAttack,
    EffectType::kMagicDefense,        EffectType::kRecovery,
    EffectType::kAgility,             EffectType::kKOResistance,
    EffectType::kSlowResistance,      EffectType::kEraseResistance,
    EffectType::kLightResistance,     EffectType::kDarkResistance,
};

struct EffectModeRange {
  EffectType type;
  i64 high;
};

// The types bdSkillEffectApply returns from before its mode stage.
constexpr std::array<EffectType, 5> kEffectTypesWithoutMode{
    EffectType::kAbility, EffectType::kFormChange, EffectType::kBattleMessage,
    EffectType::kSteal, EffectType::kNoEffect};

// The types bdSkillEffectApply applies a mode rule to, and their highest mode.
// Any other type it reaches the mode stage with reads 0 to 4.
constexpr std::array<EffectModeRange, 35> kEffectModeRanges{{
    {EffectType::kHPChange, 4},
    {EffectType::kMPChange, 4},
    {EffectType::kSleepResistance, 3},
    {EffectType::kKelolonResistance, 3},
    {EffectType::kDizzyResistance, 3},
    {EffectType::kPoisonResistance, 3},
    {EffectType::kParalysisResistance, 3},
    {EffectType::kPanicResistance, 3},
    {EffectType::kStinkResistance, 3},
    {EffectType::kPetrifyResistance, 3},
    {EffectType::kStunResistance, 3},
    {EffectType::kKOResistance, 3},
    {EffectType::kCancelResistance, 3},
    {EffectType::kSlowResistance, 3},
    {EffectType::kEraseResistance, 3},
    {EffectType::kNonElementalResistance, 3},
    {EffectType::kFireResistance, 3},
    {EffectType::kWaterResistance, 3},
    {EffectType::kEarthResistance, 3},
    {EffectType::kWindResistance, 3},
    {EffectType::kLightResistance, 3},
    {EffectType::kDarkResistance, 3},
    {EffectType::kPhysicalAttack, 3},
    {EffectType::kPhysicalDefense, 3},
    {EffectType::kPhysicalAccuracy, 3},
    {EffectType::kPhysicalEvasion, 3},
    {EffectType::kMagicAttack, 3},
    {EffectType::kMagicDefense, 3},
    {EffectType::kRecovery, 3},
    {EffectType::kAgility, 3},
    {EffectType::kMaxHP, 3},
    {EffectType::kMaxMP, 3},
    {EffectType::kTurnOrder, 2},
    {EffectType::kOverheatGauge, 2},
    {EffectType::kShadowClassLevel, 2},
}};

EnumMember SideMember(bool enemy) {
  return EnumMember::Of(kSideSet, kSideEntries[enemy ? 1 : 0]);
}

EnumMember AttributeMember(u32 bit) {
  return EnumMember::Of(kAttributeSet, kAttributeEntries[bit]);
}

EnumMember GameModeMember(EngineMode mode) {
  const EnumEntry *entry = kGameModeSet.Holding(static_cast<u32>(mode));
  return EnumMember::Of(kGameModeSet,
                        entry ? *entry : kGameModeEntries.front());
}

// The value of a member of the set, empty for anything else.
std::optional<u32> EnumValue(const sol::object &x, const EnumSet &set) {
  if (!x.is<EnumMember>())
    return std::nullopt;
  const EnumMember &member = x.as<EnumMember &>();
  if (member.set != set.name)
    return std::nullopt;
  return member.value;
}

// The name of a member of the set, empty for anything else.
std::string EnumName(const sol::object &x, const EnumSet &set) {
  if (!x.is<EnumMember>())
    return {};
  const EnumMember &member = x.as<EnumMember &>();
  return member.set == set.name ? member.name : std::string();
}

const EnumSet *EnumSetNamed(std::string_view name) {
  for (const EnumSet *set : LuaMods::EnumSets())
    if (set->name == name)
      return set;
  return nullptr;
}

sol::object MissingGlobal(sol::this_state ts, sol::object, sol::object key) {
  if (key.get_type() != sol::type::string)
    return Nil(ts.L);
  const std::string name = key.as<std::string>();
  for (const EnumSet *set : LuaMods::EnumSets()) {
    const std::string prefix = set->Prefix();
    if (!name.starts_with(prefix))
      continue;
    Raise(ts.L, std::format("'{}' is not a member of {}", name, prefix));
  }
  return Nil(ts.L);
}

void BindEnum(sol::state_view state) {
  state.new_usertype<EnumMember>(
      "Enum", sol::no_constructor, "name",
      sol::property([](const EnumMember &m) { return m.name; }), "value",
      sol::property([](const EnumMember &m) { return Int{m.value}; }), "set",
      sol::property([](const EnumMember &m) { return m.set; }),
      sol::meta_function::to_string,
      [](const EnumMember &m) { return EnumMemberText(m); },
      sol::meta_function::equal_to,
      [](const EnumMember &a, const EnumMember &b) {
        return a.set == b.set && a.value == b.value;
      });

  sol::table globals = state.globals();
  for (const EnumSet *set : LuaMods::EnumSets())
    for (const EnumEntry &entry : set->entries)
      globals[set->Constant(entry.name)] = EnumMember::Of(*set, entry);

  sol::table meta = state.create_table();
  meta.set_function("__index", &MissingGlobal);
  globals[sol::metatable_key] = meta;
}

std::string RowOwner(lua_State *L) {
  lua_getfield(L, LUA_REGISTRYINDEX, kLuaRunOwnerKey);
  const auto *run = static_cast<const std::string *>(lua_touserdata(L, -1));
  lua_pop(L, 1);
  if (run && !run->empty())
    return *run;
  return LuaFolder(L);
}

// The skill a script names with an id, a db.skill row or the table
// db.skill:Add returned.
std::optional<u32> SkillIdOf(const sol::object &x) {
  if (x.get_type() == sol::type::table)
    return IdOf(x.as<sol::table>().get<sol::object>("id"),
                GameTables::SkillTable(), 1, kSkillIdMax);
  return IdOf(x, GameTables::SkillTable(), 1, kSkillIdMax);
}

std::optional<u32> Index(const OptInt &v) {
  if (!v || *v < 0 || *v > kWordMax)
    return std::nullopt;
  return static_cast<u32>(*v);
}

std::optional<u32> Index(const std::optional<Int> &v) {
  if (!v || *v < 0 || *v > kWordMax)
    return std::nullopt;
  return static_cast<u32>(*v);
}

std::optional<u32> Word(const OptInt &v) {
  if (!v || *v < kWordMin || *v > kWordMax)
    return std::nullopt;
  return static_cast<u32>(*v);
}

constexpr std::string_view kVectorCall = "Vector";
constexpr std::string_view kVectorWhat =
    "a Vector or a table {x, y, z} of finite numbers";

std::optional<f32> Axis(const sol::object &o) {
  if (o.get_type() != sol::type::number)
    return std::nullopt;
  const f32 v = static_cast<f32>(o.as<double>());
  if (!std::isfinite(v))
    return std::nullopt;
  return v;
}

f32 VectorAxis(lua_State *L, const sol::object &o, std::string_view name) {
  const std::optional<f32> v = Axis(o);
  if (!v)
    Raise(L, LuaField::Is(kVectorCall, name, "a finite number"));
  return *v;
}

LuaVector VectorOperand(lua_State *L, const sol::object &o,
                        std::string_view op) {
  if (!o.is<LuaVector>())
    Raise(L, std::format("Vector {} takes two Vectors", op));
  return o.as<LuaVector>();
}

int CallIsValid(lua_State *L) {
  lua_getfield(L, 1, "IsValid");
  if (!lua_isfunction(L, -1)) {
    lua_pushboolean(L, 1);
    return 1;
  }
  lua_pushvalue(L, 1);
  lua_call(L, 1, 1);
  return 1;
}

struct AbilityPair {
  u32 code;
  u32 param;
};

// The code and param of an ability a script names with a db.ability row or
// the table db.ability:Add returned.
std::optional<AbilityPair> AbilityPairOf(const sol::object &x) {
  if (x.is<MirrorRecord>()) {
    const MirrorRecord &record = x.as<MirrorRecord &>();
    const MirrorCollection &rows = Player::AbilityTable();
    const MirrorField *code = rows.Type().Field("ability_id");
    const MirrorField *param = rows.Type().Field("param");
    if (record.Collection() != &rows || !code || !param)
      return std::nullopt;
    const std::optional<f64> c = record.Number(*code);
    const std::optional<f64> p = record.Number(*param);
    if (!c || !p)
      return std::nullopt;
    return AbilityPair{static_cast<u32>(*c), static_cast<u32>(*p)};
  }
  if (x.get_type() != sol::type::table)
    return std::nullopt;
  const sol::table t = x.as<sol::table>();
  const std::optional<u32> code = Index(t.get<OptInt>("ability_id"));
  const std::optional<u32> param = Index(t.get<OptInt>("param"));
  if (!code || !param)
    return std::nullopt;
  return AbilityPair{*code, *param};
}

sol::object MemberObject(lua_State *L, const PlyTask &task) {
  PushMember(L, task);
  return sol::stack::pop<sol::object>(L);
}

sol::object EnemyObject(lua_State *L, const EneTask &task) {
  PushEnemy(L, task);
  return sol::stack::pop<sol::object>(L);
}

sol::table PartyMembers(sol::this_state ts) {
  sol::state_view lua(ts.L);
  sol::table out = lua.create_table();
  const FieldPlayerEntity entity = Game::Get().FieldPlayerEntity();
  if (!entity)
    return out;
  Int n = 0;
  for (const PlyTask &task : entity.Party())
    if (sol::object member = MemberObject(ts.L, task); member.is<LuaMember>())
      out[++n] = member;
  return out;
}

sol::object PartyMember(sol::this_state ts, sol::object which) {
  const FieldPlayerEntity entity = Game::Get().FieldPlayerEntity();
  if (!entity)
    return Refuse(ts.L, kLuaNeedsSave, Nil(ts.L));
  if (const std::optional<u32> slot = EnumValue(which, kCharaSet)) {
    for (const PlyTask &task : entity.Party()) {
      const Player player = task.Chara();
      if (player && player.SlotId() == *slot)
        return MemberObject(ts.L, task);
    }
    return Nil(ts.L);
  }
  const std::optional<i64> i = Whole(which, 1, kWordMax);
  if (!i)
    return Nil(ts.L);
  return MemberObject(ts.L, entity.Party().At(static_cast<size_t>(*i - 1)));
}

sol::object PartyLeader(sol::this_state ts) {
  const FieldPlayerEntity entity = Game::Get().FieldPlayerEntity();
  if (!entity)
    return Refuse(ts.L, kLuaNeedsSave, Nil(ts.L));
  return MemberObject(ts.L, entity.Leader());
}

bool PartyHas(sol::object slot) {
  const FieldPlayerEntity entity = Game::Get().FieldPlayerEntity();
  std::optional<u32> id;
  if (slot.is<LuaMember>())
    id = slot.as<LuaMember &>().slotId;
  else if (const std::optional<u32> chara = EnumValue(slot, kCharaSet))
    id = *chara;
  else if (const std::optional<i64> n = Whole(slot, 0, kWordMax))
    id = static_cast<u32>(*n);
  if (!entity || !id)
    return false;
  return static_cast<bool>(entity.PartyMember(*id));
}

sol::object PartyLowestHP(sol::this_state ts) {
  const FieldPlayerEntity entity = Game::Get().FieldPlayerEntity();
  if (!entity)
    return Refuse(ts.L, kLuaNeedsSave, Nil(ts.L));
  std::optional<PlyTask> lowest;
  u32 lowestHP = 0;
  for (const PlyTask &task : entity.Party()) {
    const Player player = task.Chara();
    if (!player || player.HP() == 0 || (lowest && player.HP() >= lowestHP))
      continue;
    lowestHP = player.HP();
    lowest = task;
  }
  return lowest ? MemberObject(ts.L, *lowest) : Nil(ts.L);
}

sol::table PartyAliveMembers(sol::this_state ts) {
  sol::state_view lua(ts.L);
  sol::table out = lua.create_table();
  const FieldPlayerEntity entity = Game::Get().FieldPlayerEntity();
  if (!entity)
    return out;
  Int n = 0;
  for (const PlyTask &task : entity.Party()) {
    const Player player = task.Chara();
    if (player && player.HP() > 0)
      out[++n] = MemberObject(ts.L, task);
  }
  return out;
}

constexpr std::array<LuaField, 1> kPartyMemberArgs{{
    {.name = "index",
     .type = FieldType::kMember,
     .set = &kCharaSet,
     .low = 1,
     .high = kWordMax,
     .wholeAllowed = true,
     .text = "The character, or a position in the party. A position counts "
             "from 1."},
}};
constexpr std::array<LuaField, 1> kPartyHasArgs{{
    {.name = "member",
     .type = FieldType::kMember,
     .set = &kCharaSet,
     .low = 0,
     .high = kWordMax,
     .wholeAllowed = true,
     .lenient = true,
     .text = "The slot. A Member, a CHARA_ member or a slot id."},
}};

constexpr std::array<LuaReturn, 1> kPartyMembersReturns{{
    {"table", "A list of Member handles. Empty when no party exists."},
}};
constexpr std::array<LuaReturn, 2> kPartyMemberReturns{{
    {"Member?",
     "The member, or nil when the party has no such member."},
    {"string?",
     "The reason when no save is in play, 'party.GetMember works while "
     "a save is in play'."},
}};
constexpr std::array<LuaReturn, 2> kPartyLeaderReturns{{
    {"Member?",
     "The leader, or nil when the party has no leader."},
    {"string?",
     "The reason when no save is in play, 'party.GetLeader works while "
     "a save is in play'."},
}};
constexpr std::array<LuaReturn, 1> kPartyHasReturns{{
    {"boolean", "True when the party has a member in that slot."},
}};
constexpr std::array<LuaReturn, 2> kPartyLowestHPReturns{{
    {"Member?",
     "The member, or nil when no member has HP above 0."},
    {"string?",
     "The reason when no save is in play, 'party.GetLowestHP works while "
     "a save is in play'."},
}};
constexpr std::array<LuaReturn, 1> kPartyAliveMembersReturns{{
    {"table", "A list of Member handles. Empty when no party exists."},
}};

constexpr std::array<LuaFunction, 6> kPartyFunctions{{
    {.owner = "party",
     .name = "GetMembers",
     .call = &LuaBody<&PartyMembers>,
     .returns = kPartyMembersReturns,
     .text = "Returns every member of the party."},
    {.owner = "party",
     .name = "GetMember",
     .args = kPartyMemberArgs,
     .call = &LuaBody<&PartyMember>,
     .returns = kPartyMemberReturns,
     .text = "Returns the party member for a character or a party position."},
    {.owner = "party",
     .name = "GetLeader",
     .call = &LuaBody<&PartyLeader>,
     .returns = kPartyLeaderReturns,
     .text = "Returns the member that leads the party."},
    {.owner = "party",
     .name = "HasMember",
     .args = kPartyHasArgs,
     .call = &LuaBody<&PartyHas>,
     .returns = kPartyHasReturns,
     .text = "Reports whether the party has a member in a slot."},
    {.owner = "party",
     .name = "GetLowestHP",
     .call = &LuaBody<&PartyLowestHP>,
     .returns = kPartyLowestHPReturns,
     .text = "Returns the member with the lowest HP among those with HP above "
             "0."},
    {.owner = "party",
     .name = "GetAliveMembers",
     .call = &LuaBody<&PartyAliveMembers>,
     .returns = kPartyAliveMembersReturns,
     .text = "Returns every member with HP above 0."},
}};

void BindParty(sol::state_view state) {
  sol::table party = state.create_table();
  LuaFunction::Bind(party, kPartyFunctions);
  state["party"] = party;
}

bool Given(const sol::object &x) {
  return x.get_type() != sol::type::lua_nil &&
         x.get_type() != sol::type::none;
}

constexpr std::array<const char *, 5> kAddedRowMeta{
    "reblue.added_row.skill", "reblue.added_row.effect",
    "reblue.added_row.ability", "reblue.added_row.item",
    "reblue.added_row.enemy"};
constexpr size_t kAddedSkill = 0;
constexpr size_t kAddedItem = 3;
constexpr size_t kAddedEnemy = 4;

// The id of an added row, read from its key when a script reads id.
template <std::optional<u32> (GameTables::*find)(const ModRowKey &) const>
int AddedRowIndex(lua_State *L) {
  if (lua_type(L, 2) != LUA_TSTRING ||
      std::string_view(lua_tostring(L, 2)) != "id") {
    lua_pushnil(L);
    return 1;
  }
  lua_pushliteral(L, "key");
  lua_rawget(L, 1);
  const char *text = lua_type(L, -1) == LUA_TSTRING ? lua_tostring(L, -1)
                                                    : nullptr;
  const std::optional<ModRowKey> row =
      text ? ModRowKey::Parse(text) : std::nullopt;
  lua_pop(L, 1);
  const std::optional<u32> id =
      row ? (GameTables::Get().*find)(*row) : std::nullopt;
  if (id)
    lua_pushinteger(L, static_cast<lua_Integer>(*id));
  else
    lua_pushnil(L);
  return 1;
}

void PushAddedRow(lua_State *L, sol::table row, size_t meta) {
  row.push(L);
  LuaSetAddedRow(L, -1, meta);
}

std::optional<size_t> AddedRowMeta(const sol::object &x) {
  if (x.get_type() != sol::type::table)
    return std::nullopt;
  lua_State *L = x.lua_state();
  x.push(L);
  const std::optional<size_t> found = LuaAddedRowType(L, -1);
  lua_pop(L, 1);
  return found;
}

constexpr Int kPopUpNumberMax = 99999999;

constexpr std::string_view kNotFighting =
    "works on a character that fights in the battle";

bool BattleActive() { return static_cast<bool>(Game::Get().BattleTask()); }

OptInt BattleGold(sol::this_state ts) {
  const BattleTask task = Game::Get().BattleTask();
  if (!task)
    return Refuse(ts.L, kLuaNeedsBattle, OptInt{});
  return Value(task.Gold());
}

bool BattleAddGold(sol::this_state ts, sol::object amount) {
  BattleTask task = Game::Get().BattleTask();
  if (!task)
    return Refuse(ts.L, kLuaNeedsBattle, false);
  return task.AddGold(static_cast<u32>(*Whole(amount, 0, kWordMax)));
}

sol::object BattleCurrentPhase(sol::this_state ts) {
  const BattleTask task = Game::Get().BattleTask();
  if (!task)
    return Refuse(ts.L, kLuaNeedsBattle, Nil(ts.L));
  const u32 phase = task.Phase();
  if (const EnumEntry *entry = kBattlePhaseSet.Holding(phase))
    return sol::make_object(ts.L, EnumMember::Of(kBattlePhaseSet, *entry));
  return sol::make_object(ts.L, Value(phase));
}

sol::table BattleEnemies(sol::this_state ts) {
  sol::state_view lua(ts.L);
  sol::table out = lua.create_table();
  const BattleTask task = Game::Get().BattleTask();
  if (!task)
    return out;
  Int n = 0;
  const size_t count = task.EnemyCount();
  for (size_t i = 0; i < count; ++i)
    if (sol::object enemy = EnemyObject(ts.L, task.EnemyAt(i));
        enemy.is<LuaEnemy>())
      out[++n] = enemy;
  return out;
}

sol::object BattleOwner(sol::this_state ts) {
  const BattleTask task = Game::Get().BattleTask();
  if (!task)
    return Refuse(ts.L, kLuaNeedsBattle, Nil(ts.L));
  const Task owner = task.CurrentActor();
  if (!owner)
    return Nil(ts.L);

  const FieldPlayerEntity entity = Game::Get().FieldPlayerEntity();
  if (entity)
    for (const PlyTask &member : entity.Party())
      if (member.Address() == owner.Address())
        return MemberObject(ts.L, member);

  const size_t count = task.EnemyCount();
  for (size_t i = 0; i < count; ++i) {
    const EneTask enemy = task.EnemyAt(i);
    if (enemy && enemy.Address() == owner.Address())
      return EnemyObject(ts.L, enemy);
  }
  return Nil(ts.L);
}

constexpr std::array<LuaField, 1> kBattleAddGoldArgs{{
    {.name = "amount",
     .low = 0,
     .high = kWordMax,
     .required = true,
     .text = "The gold to add. 0 or more."},
}};

constexpr std::array<LuaReturn, 1> kBattleActiveReturns{{
    {"boolean", "True while a battle exists."},
}};
constexpr std::array<LuaReturn, 2> kBattleGoldReturns{{
    {"number?",
     "The gold."},
    {"string?",
     "The reason outside a battle, 'battle.GetGold works during a "
     "battle'."},
}};
constexpr std::array<LuaReturn, 2> kBattleAddGoldReturns{{
    {"boolean",
     "True when the gold was added."},
    {"string?",
     "The reason outside a battle, 'battle.AddGold works during a "
     "battle'."},
}};
constexpr std::array<LuaReturn, 2> kBattleCurrentPhaseReturns{{
    {"BATTLE_PHASE?",
     "The phase, or an integer for a phase with no BATTLE_PHASE_ member."},
    {"string?",
     "The reason outside a battle, 'battle.GetPhase works during a "
     "battle'."},
}};
constexpr std::array<LuaReturn, 1> kBattleEnemiesReturns{{
    {"table", "A list of Enemy handles. Empty outside a battle."},
}};
constexpr std::array<LuaReturn, 2> kBattleOwnerReturns{{
    {"Chara?",
     "A Member or an Enemy, or nil when the actor is neither."},
    {"string?",
     "The reason outside a battle, 'battle.GetOwner works during a "
     "battle'."},
}};

constexpr std::array<LuaFunction, 6> kBattleFunctions{{
    {.owner = "battle",
     .name = "IsActive",
     .call = &LuaBody<&BattleActive>,
     .returns = kBattleActiveReturns,
     .text = "Reports whether a battle exists."},
    {.owner = "battle",
     .name = "GetGold",
     .call = &LuaBody<&BattleGold>,
     .returns = kBattleGoldReturns,
     .text = "Returns the gold the result screen pays out for the battle."},
    {.owner = "battle",
     .name = "AddGold",
     .args = kBattleAddGoldArgs,
     .call = &LuaBody<&BattleAddGold>,
     .returns = kBattleAddGoldReturns,
     .text = "Adds gold to the battle payout. The payout is at most "
             "99999999."},
    {.owner = "battle",
     .name = "GetPhase",
     .call = &LuaBody<&BattleCurrentPhase>,
     .returns = kBattleCurrentPhaseReturns,
     .text = "Returns the phase of the battle."},
    {.owner = "battle",
     .name = "GetEnemies",
     .call = &LuaBody<&BattleEnemies>,
     .returns = kBattleEnemiesReturns,
     .text = "Returns the enemies in the battle."},
    {.owner = "battle",
     .name = "GetOwner",
     .call = &LuaBody<&BattleOwner>,
     .returns = kBattleOwnerReturns,
     .text = "Returns the character whose action the battle is running."},
}};

Player MemberPlayer(const LuaMember &member) {
  const Chara chara = member.Resolve();
  return chara ? Player(chara.Address()) : Player();
}

bool SameChara(const sol::object &a, const sol::object &b) {
  return a.is<LuaChara>() && b.is<LuaChara>() &&
         a.as<LuaChara &>().uid == b.as<LuaChara &>().uid;
}

bool CharaPopup(const LuaChara &self, sol::table t, sol::this_state ts) {
  const sol::object plateName = t.get<sol::object>("plate");
  const sol::object tint = t.get<sol::object>("color");
  const OptInt number = t.get<OptInt>("number");

  const std::optional<u32> plate = EnumValue(plateName, kPopupPlateSet);
  if (Given(plateName) && !plate)
    Raise(ts.L,
          LuaField::Is("Chara:Popup", "plate", "a member of POPUP_PLATE_"));
  if (!plate &&
      (!number || *number < -kPopUpNumberMax || *number > kPopUpNumberMax))
    Raise(ts.L, "Chara:Popup needs plate, or number, a whole number of at "
                "most eight digits");

  u32 color = static_cast<u32>(BattleNumberColor::kDamage);
  if (tint.get_type() == sol::type::number) {
    const std::optional<u32> word = Index(tint.as<OptInt>());
    if (!word)
      Raise(ts.L, "'color' of Chara:Popup as a number is 0xAARRGGBB");
    color = *word;
  } else if (const std::optional<u32> named =
                 EnumValue(tint, kPopupColorSet)) {
    color = *named;
  } else if (Given(tint)) {
    Raise(ts.L, "'color' of Chara:Popup is a member of POPUP_COLOR_ or a "
                "number 0xAARRGGBB");
  }

  BattleTask battle = Game::Get().BattleTask();
  const Chara chara = self.Resolve();
  if (!chara)
    return false;
  if (!battle)
    return Refuse(ts.L, kLuaNeedsBattle, false);
  if (!battle.CharaTask(chara))
    return Refuse(ts.L, kNotFighting, false);
  if (plate)
    return battle.ShowPlate(chara, static_cast<BattlePlate>(*plate));
  return battle.ShowNumber(chara, static_cast<i32>(*number), color);
}

bool CharaGlow(const LuaChara &self, sol::object kind, sol::this_state ts) {
  const std::optional<u32> glow = EnumValue(kind, kGlowSet);
  if (!glow)
    Raise(ts.L, LuaField::Is("Chara:Glow", "kind", "a member of GLOW_"));
  BattleTask battle = Game::Get().BattleTask();
  const Chara chara = self.Resolve();
  if (!chara)
    return false;
  if (!battle)
    return Refuse(ts.L, kLuaNeedsBattle, false);
  if (!battle.CharaTask(chara))
    return Refuse(ts.L, kNotFighting, false);
  return battle.Glow(chara, static_cast<BattleGlow>(*glow));
}

sol::optional<bool> CharaHasAbility(const LuaChara &self, sol::object ability,
                                    sol::this_state ts) {
  const std::optional<AbilityPair> pair = AbilityPairOf(ability);
  if (!pair)
    Raise(ts.L, "HasAbility takes a db.ability row or what "
                "db.ability:Add returned");
  const Chara chara = self.Resolve();
  if (!chara)
    return sol::nullopt;
  const std::vector<Chara::EffectEntry> effects = chara.PassiveEffects();
  return std::any_of(effects.begin(), effects.end(),
                     [&pair](const Chara::EffectEntry &e) {
                       return e.type == pair->code && e.value == pair->param;
                     });
}

sol::object MemberStats(const LuaMember &self, sol::this_state ts) {
  const Player player = MemberPlayer(self);
  if (!player)
    return Nil(ts.L);
  const CharaStats s = player.Stats();
  sol::table stats = sol::state_view(ts.L).create_table();
  stats["attack"] = Value(s.attack);
  stats["defense"] = Value(s.defense);
  stats["accuracy"] = Value(s.hitRate);
  stats["magic_attack"] = Value(s.magicAttack);
  stats["magic_defense"] = Value(s.magicDefense);
  stats["agility"] = Value(s.agility);
  return sol::make_object(ts.L, stats);
}

bool MemberSkill(const LuaMember &self, sol::object skill, sol::this_state ts,
                 bool add) {
  if (AddedRowMeta(skill) == kAddedSkill &&
      !Given(skill.as<sol::table>().get<sol::object>("id")))
    return false;
  const std::optional<u32> id = SkillIdOf(skill);
  if (!id)
    Raise(ts.L, std::format("{} takes a skill id, a db.skill row or "
                            "what db.skill:Add returned",
                            add ? "AddSkill" : "RemoveSkill"));
  Player player = MemberPlayer(self);
  if (!player)
    return false;
  if (!add)
    return player.RemoveSkill(*id);
  switch (player.AddSkill(*id, RowOwner(ts.L))) {
  case SkillGrantResult::kGranted:
    return true;
  case SkillGrantResult::kUndefined:
    Raise(ts.L, LuaField::Is("Member:AddSkill", "skill",
                             std::format("a stock skill or one a mod defined, "
                                         "and {} is neither",
                                         *id)));
  case SkillGrantResult::kNotInTable:
    return Refuse(ts.L,
                  std::format("works for a skill in the skill table the game "
                              "built, and skill {} joins it at the next load "
                              "from the title",
                              *id),
                  false);
  case SkillGrantResult::kNoMember:
    break;
  }
  return false;
}

sol::object EnemyRow(const LuaEnemy &self, sol::this_state ts) {
  if (!self.Resolve())
    return Nil(ts.L);
  const u32 type = static_cast<u32>(EneTask(self.address).TypeId());
  const MirrorCollection &rows = type >= kEnemyBossIdBase
                                     ? ScriptManTask::EnemyBoss()
                                     : ScriptManTask::EnemyZako();
  MirrorRecord row = rows.Get(type);
  return row ? sol::make_object(ts.L, std::move(row)) : Nil(ts.L);
}

bool CharaValid(const LuaChara &self) {
  return static_cast<bool>(self.Resolve());
}

sol::object CharaSide(const LuaChara &self, sol::this_state ts) {
  const Chara chara = self.Resolve();
  return chara ? sol::make_object(ts.L, SideMember(chara.IsEnemy()))
               : Nil(ts.L);
}

template <u32 (Chara::*Get)() const> OptInt CharaWord(const LuaChara &self) {
  const Chara chara = self.Resolve();
  if (!chara)
    return std::nullopt;
  return Value((chara.*Get)());
}

template <u32 CharaStats::*Field> OptInt CharaStat(const LuaChara &self) {
  const Chara chara = self.Resolve();
  if (!chara)
    return std::nullopt;
  return Value(chara.Stats().*Field);
}

sol::object CharaPos(const LuaChara &self, sol::this_state ts) {
  const Chara chara = self.Resolve();
  if (!chara)
    return Nil(ts.L);
  const Vec3 p = chara.Position();
  return sol::make_object(ts.L, LuaVector{p[0], p[1], p[2]});
}

sol::optional<bool> CharaKO(const LuaChara &self) {
  const Chara chara = self.Resolve();
  if (!chara)
    return sol::nullopt;
  return !chara.IsAlive();
}

Int MemberSlotID(const LuaMember &self) { return Value(self.slotId); }

sol::optional<std::string> MemberName(const LuaMember &self) {
  const Player player = MemberPlayer(self);
  if (!player)
    return sol::nullopt;
  if (std::optional<std::string> name = player.DisplayName())
    return std::move(*name);
  return sol::nullopt;
}

template <auto Get> OptInt MemberWord(const LuaMember &self) {
  const Player player = MemberPlayer(self);
  if (!player)
    return std::nullopt;
  return Value((player.*Get)());
}

sol::optional<EnumMember> MemberClass(const LuaMember &self) {
  const Player player = MemberPlayer(self);
  if (!player)
    return sol::nullopt;
  const std::optional<CharaClass> active = player.ActiveClass();
  if (!active)
    return sol::nullopt;
  const EnumEntry *entry = kClassSet.Holding(static_cast<u32>(*active));
  if (!entry)
    return sol::nullopt;
  return EnumMember::Of(kClassSet, *entry);
}

OptInt MemberClassRank(const LuaMember &self, sol::object cls) {
  const Player player = MemberPlayer(self);
  const std::optional<u32> value = EnumValue(cls, kClassSet);
  if (!player || !value)
    return std::nullopt;
  return Value(player.ClassRank(static_cast<CharaClass>(*value)));
}

bool MemberAddSkill(const LuaMember &self, sol::object skill,
                    sol::this_state ts) {
  return MemberSkill(self, std::move(skill), ts, true);
}

bool MemberRemoveSkill(const LuaMember &self, sol::object skill,
                       sol::this_state ts) {
  return MemberSkill(self, std::move(skill), ts, false);
}

constexpr std::array<LuaField, 1> kCharaPopupArgs{{
    {.name = "fields",
     .type = FieldType::kBlock,
     .required = true,
     .text = "The plate or number to show, and the color of a number.",
     .table = "PopupOptions"},
}};
constexpr std::array<LuaField, 3> kPopupFields{{
    {.name = "plate",
     .type = FieldType::kMember,
     .set = &kPopupPlateSet,
     .text = "The plate to show in place of a number."},
    {.name = "number",
     .type = FieldType::kWhole,
     .low = -kPopUpNumberMax,
     .high = kPopUpNumberMax,
     .text = "The number to show. -99999999 to 99999999. Required when plate "
             "is nil, and unused when plate is set."},
    {.name = "color",
     .type = FieldType::kAny,
     .fallback = "POPUP_COLOR_DAMAGE",
     .text = "The color of the number. A POPUP_COLOR_ member or an integer "
             "0xAARRGGBB."},
}};
constexpr std::array<LuaField, 1> kCharaGlowArgs{{
    {.name = "kind",
     .type = FieldType::kMember,
     .set = &kGlowSet,
     .text = "The glow to show."},
}};
constexpr std::array<LuaField, 1> kCharaAbilityArgs{{
    {.name = "ability",
     .type = FieldType::kAny,
     .text = "The ability. A db.ability row or the table db.ability:Add "
             "returns."},
}};
constexpr std::array<LuaField, 1> kMemberSkillArgs{{
    {.name = "skill",
     .type = FieldType::kAny,
     .text = "The skill. A skill id, a db.skill row or the table db.skill:Add "
             "returns."},
}};
constexpr std::array<LuaField, 1> kMemberClassRankArgs{{
    {.name = "class",
     .type = FieldType::kMember,
     .set = &kClassSet,
     .required = true,
     .text = "The class."},
}};

constexpr std::array<LuaReturn, 1> kCharaValidReturns{{
    {"boolean", "True while the handle refers to a character."},
}};
constexpr std::array<LuaReturn, 1> kCharaSideReturns{{
    {"SIDE?",
     "The side of the character, or nil when the character no longer "
     "exists."},
}};
constexpr std::array<LuaReturn, 1> kCharaHPReturns{{
    {"number?", "The hit points, or nil when the character no longer exists."},
}};
constexpr std::array<LuaReturn, 1> kCharaMaxHPReturns{{
    {"number?",
     "The maximum hit points, or nil when the character no longer exists."},
}};
constexpr std::array<LuaReturn, 1> kCharaAttackReturns{{
    {"number?", "The attack, or nil when the character no longer exists."},
}};
constexpr std::array<LuaReturn, 1> kCharaDefenseReturns{{
    {"number?", "The defense, or nil when the character no longer exists."},
}};
constexpr std::array<LuaReturn, 1> kCharaPosReturns{{
    {"Vector?", "The position, or nil when the character no longer exists."},
}};
constexpr std::array<LuaReturn, 1> kCharaKOReturns{{
    {"boolean?",
     "True when the character is knocked out, or nil when it no longer "
     "exists."},
}};
constexpr std::array<LuaReturn, 1> kCharaStatusReturns{{
    {"number?",
     "The status bits, or nil when the character no longer exists."},
}};
constexpr std::array<LuaReturn, 1> kCharaHasAbilityReturns{{
    {"boolean?",
     "True when the ability is in effect on the character, or nil when the "
     "character no longer exists."},
}};
constexpr std::array<LuaReturn, 2> kCharaPopupReturns{{
    {"boolean",
     "True when the popup showed. False when the character no longer exists."},
    {"string?",
     "The reason when the popup did not show, 'Chara:Popup works during a "
     "battle' or 'Chara:Popup works on a character that fights in the battle'."},
}};
constexpr std::array<LuaReturn, 2> kCharaGlowReturns{{
    {"boolean",
     "True when the glow showed. False when the character no longer exists."},
    {"string?",
     "The reason when the glow did not show, 'Chara:Glow works during a "
     "battle' or 'Chara:Glow works on a character that fights in the battle'."},
}};

constexpr std::array<LuaFunction, 12> kCharaMethods{{
    {.kind = LuaKind::kMethod,
     .owner = "Chara",
     .name = "IsValid",
     .call = &LuaBody<&CharaValid>,
     .returns = kCharaValidReturns,
     .text = "Reports whether the handle refers to a character."},
    {.kind = LuaKind::kMethod,
     .owner = "Chara",
     .name = "GetSide",
     .call = &LuaBody<&CharaSide>,
     .returns = kCharaSideReturns,
     .text = "Returns the side the character fights on."},
    {.kind = LuaKind::kMethod,
     .owner = "Chara",
     .name = "GetHP",
     .call = &LuaBody<&CharaWord<&Chara::HP>>,
     .returns = kCharaHPReturns,
     .text = "Returns the HP of the character."},
    {.kind = LuaKind::kMethod,
     .owner = "Chara",
     .name = "GetMaxHP",
     .call = &LuaBody<&CharaWord<&Chara::MaxHP>>,
     .returns = kCharaMaxHPReturns,
     .text = "Returns the maximum HP of the character."},
    {.kind = LuaKind::kMethod,
     .owner = "Chara",
     .name = "GetAttack",
     .call = &LuaBody<&CharaStat<&CharaStats::attack>>,
     .returns = kCharaAttackReturns,
     .text = "Returns the attack of the character."},
    {.kind = LuaKind::kMethod,
     .owner = "Chara",
     .name = "GetDefense",
     .call = &LuaBody<&CharaStat<&CharaStats::defense>>,
     .returns = kCharaDefenseReturns,
     .text = "Returns the defense of the character."},
    {.kind = LuaKind::kMethod,
     .owner = "Chara",
     .name = "GetPos",
     .call = &LuaBody<&CharaPos>,
     .returns = kCharaPosReturns,
     .text = "Returns the position of the character."},
    {.kind = LuaKind::kMethod,
     .owner = "Chara",
     .name = "IsKO",
     .call = &LuaBody<&CharaKO>,
     .returns = kCharaKOReturns,
     .text = "Reports whether the character is knocked out."},
    {.kind = LuaKind::kMethod,
     .owner = "Chara",
     .name = "GetStatus",
     .call = &LuaBody<&CharaWord<&Chara::StatusFlags>>,
     .returns = kCharaStatusReturns,
     .text = "Returns the status bits of the character."},
    {.kind = LuaKind::kMethod,
     .owner = "Chara",
     .name = "HasAbility",
     .args = kCharaAbilityArgs,
     .call = &LuaBody<&CharaHasAbility>,
     .returns = kCharaHasAbilityReturns,
     .text = "Reports whether an ability is in effect on the character."},
    {.kind = LuaKind::kMethod,
     .owner = "Chara",
     .name = "Popup",
     .args = kCharaPopupArgs,
     .call = &LuaBody<&CharaPopup>,
     .returns = kCharaPopupReturns,
     .text = "Shows a damage number or a battle plate over the character."},
    {.kind = LuaKind::kMethod,
     .owner = "Chara",
     .name = "Glow",
     .args = kCharaGlowArgs,
     .call = &LuaBody<&CharaGlow>,
     .returns = kCharaGlowReturns,
     .text = "Plays the glow of an HP or MP recovery on the character."},
}};

constexpr std::array<LuaReturn, 1> kMemberSlotIDReturns{{
    {"number", "The slot id of the party member."},
}};
constexpr std::array<LuaReturn, 1> kMemberNameReturns{{
    {"string?",
     "The display name, or nil when the member no longer exists or has no "
     "name."},
}};
constexpr std::array<LuaReturn, 1> kMemberOrderReturns{{
    {"number?",
     "The position in the party, or nil when the member no longer exists."},
}};
constexpr std::array<LuaReturn, 1> kMemberLevelReturns{{
    {"number?", "The level, or nil when the member no longer exists."},
}};
constexpr std::array<LuaReturn, 1> kMemberClassReturns{{
    {"CLASS?", "The active class, or nil when the member no longer exists."},
}};
constexpr std::array<LuaReturn, 1> kMemberClassRankReturns{{
    {"number?",
     "The rank, 0 for a class the member has no rank in, or nil when the "
     "member no longer exists."},
}};
constexpr std::array<LuaReturn, 1> kMemberMPReturns{{
    {"number?", "The magic points, or nil when the member no longer exists."},
}};
constexpr std::array<LuaReturn, 1> kMemberMaxMPReturns{{
    {"number?",
     "The maximum magic points, or nil when the member no longer exists."},
}};
constexpr std::array<LuaReturn, 1> kMemberStatsReturns{{
    {"table?",
     "A table with attack, defense, accuracy, magic_attack, magic_defense and "
     "agility, or nil when the member no longer exists."},
}};
constexpr std::array<LuaReturn, 2> kMemberAddSkillReturns{{
    {"boolean", "True when the member learned the skill."},
    {"string?",
     "The reason when the skill is not in the skill table the game built. A "
     "skill defined after the table was built joins it at the next load from "
     "the title."},
}};
constexpr std::array<LuaReturn, 1> kMemberRemoveSkillReturns{{
    {"boolean", "True when the member lost the skill."},
}};

constexpr std::array<LuaFunction, 11> kMemberMethods{{
    {.kind = LuaKind::kMethod,
     .owner = "Member",
     .name = "GetSlotID",
     .call = &LuaBody<&MemberSlotID>,
     .returns = kMemberSlotIDReturns,
     .text = "Returns the character slot of the party member."},
    {.kind = LuaKind::kMethod,
     .owner = "Member",
     .name = "GetName",
     .call = &LuaBody<&MemberName>,
     .returns = kMemberNameReturns,
     .text = "Returns the name the game shows for the party member."},
    {.kind = LuaKind::kMethod,
     .owner = "Member",
     .name = "GetOrder",
     .call = &LuaBody<&MemberWord<&Player::PartyOrder>>,
     .returns = kMemberOrderReturns,
     .text = "Returns the position of the member in the party."},
    {.kind = LuaKind::kMethod,
     .owner = "Member",
     .name = "GetLevel",
     .call = &LuaBody<&MemberWord<&Player::Level>>,
     .returns = kMemberLevelReturns,
     .text = "Returns the level of the member."},
    {.kind = LuaKind::kMethod,
     .owner = "Member",
     .name = "GetClass",
     .call = &LuaBody<&MemberClass>,
     .returns = kMemberClassReturns,
     .text = "Returns the class the member has active."},
    {.kind = LuaKind::kMethod,
     .owner = "Member",
     .name = "GetClassRank",
     .args = kMemberClassRankArgs,
     .call = &LuaBody<&MemberClassRank>,
     .returns = kMemberClassRankReturns,
     .text = "Returns the rank of the member in a class."},
    {.kind = LuaKind::kMethod,
     .owner = "Member",
     .name = "GetMP",
     .call = &LuaBody<&MemberWord<&Player::MP>>,
     .returns = kMemberMPReturns,
     .text = "Returns the MP of the member."},
    {.kind = LuaKind::kMethod,
     .owner = "Member",
     .name = "GetMaxMP",
     .call = &LuaBody<&MemberWord<&Player::MaxMP>>,
     .returns = kMemberMaxMPReturns,
     .text = "Returns the maximum MP of the member."},
    {.kind = LuaKind::kMethod,
     .owner = "Member",
     .name = "GetStats",
     .call = &LuaBody<&MemberStats>,
     .returns = kMemberStatsReturns,
     .text = "Returns the combat stats of the member."},
    {.kind = LuaKind::kMethod,
     .owner = "Member",
     .name = "AddSkill",
     .args = kMemberSkillArgs,
     .call = &LuaBody<&MemberAddSkill>,
     .returns = kMemberAddSkillReturns,
     .text = "Teaches a skill to the member."},
    {.kind = LuaKind::kMethod,
     .owner = "Member",
     .name = "RemoveSkill",
     .args = kMemberSkillArgs,
     .call = &LuaBody<&MemberRemoveSkill>,
     .returns = kMemberRemoveSkillReturns,
     .text = "Removes a skill from the member."},
}};

constexpr std::array<LuaReturn, 1> kEnemyRowReturns{{
    {"DBRow?",
     "The db.enemy_zako or db.enemy_boss row of the enemy, or nil when the "
     "enemy no longer exists."},
}};

constexpr std::array<LuaFunction, 1> kEnemyMethods{{
    {.kind = LuaKind::kMethod,
     .owner = "Enemy",
     .name = "GetRow",
     .call = &LuaBody<&EnemyRow>,
     .returns = kEnemyRowReturns,
     .text = "Returns the row of the enemy type."},
}};

void BindCharas(sol::state_view state) {
  sol::usertype<LuaChara> chara = state.new_usertype<LuaChara>(
      "Chara", sol::no_constructor, sol::meta_function::equal_to, &SameChara);
  BindMethods(chara, kCharaMethods);

  sol::usertype<LuaMember> member = state.new_usertype<LuaMember>(
      "Member", sol::no_constructor, sol::base_classes,
      sol::bases<LuaChara>(), sol::meta_function::equal_to, &SameChara);
  BindMethods(member, kMemberMethods);

  sol::usertype<LuaEnemy> enemy = state.new_usertype<LuaEnemy>(
      "Enemy", sol::no_constructor, sol::base_classes, sol::bases<LuaChara>(),
      sol::meta_function::equal_to, &SameChara);
  BindMethods(enemy, kEnemyMethods);
}

void BindBattle(sol::state_view state) {
  sol::table battle = state.create_table();
  BindCharas(state);
  LuaFunction::Bind(battle, kBattleFunctions);
  state["battle"] = battle;
}

bool SoundPlay(sol::this_state ts, std::string name) {
  const u32 id = SoundEffect::CueId(name);
  if (id == SoundEffect::kNoCue)
    Raise(ts.L, LuaField::Is("sound.Play", "cue",
                             std::format("a cue of the sound list, and '{}' "
                                         "is not one",
                                         name)));
  if (SoundEffect::PlayCueId(id))
    return true;
  const std::string bank = SoundEffect::CueBank(id);
  if (bank.empty())
    return Refuse(ts.L,
                  std::format("plays a cue that did not start in the last {} "
                              "milliseconds",
                              SoundEffect::RepeatWindow()),
                  false);
  return Refuse(ts.L,
                std::format("plays a cue whose bank is loaded and that did "
                            "not start in the last {} milliseconds, and '{}' "
                            "is in bank '{}'",
                            SoundEffect::RepeatWindow(), name, bank),
                false);
}

constexpr std::array<LuaField, 1> kSoundPlayArgs{{
    {.name = "cue",
     .type = FieldType::kText,
     .required = true,
     .text = "The name of a cue in the sound list. Any other name raises an "
             "error."},
}};

constexpr std::array<LuaReturn, 2> kSoundPlayReturns{{
    {"boolean", "True when the cue played."},
    {"string?",
     "The reason when the cue did not play. It names the repeat window and "
     "the bank of the cue, such as 'sound.Play plays a cue whose bank is "
     "loaded and that did not start in the last 30 milliseconds, and "
     "'se_mapg162' is in bank 'ae01''."},
}};

constexpr std::array<LuaFunction, 1> kSoundFunctions{{
    {.owner = "sound",
     .name = "Play",
     .args = kSoundPlayArgs,
     .call = &LuaBody<&SoundPlay>,
     .returns = kSoundPlayReturns,
     .text = "Plays a sound cue."},
}};

void BindSound(sol::state_view state) {
  sol::table sound = state.create_table();
  LuaFunction::Bind(sound, kSoundFunctions);
  state["sound"] = sound;
}

OptInt InventoryGold(sol::this_state ts) {
  const ItemSaveData items = Game::Get().ItemSaveData();
  if (!items)
    return Refuse(ts.L, kLuaNeedsSave, OptInt{});
  return Value(items.Gold());
}

OptInt InventoryMedals(sol::this_state ts) {
  const ItemSaveData items = Game::Get().ItemSaveData();
  if (!items)
    return Refuse(ts.L, kLuaNeedsSave, OptInt{});
  return Value(items.Medals());
}

bool InventorySetGold(sol::this_state ts, OptInt amount) {
  ItemSaveData items = Game::Get().ItemSaveData();
  if (!items)
    return Refuse(ts.L, kLuaNeedsSave, false);
  const std::optional<u32> gold = Index(amount);
  return gold && items.SetGold(*gold);
}

OptInt InventoryCount(sol::this_state ts, sol::object item) {
  const ItemSaveData items = Game::Get().ItemSaveData();
  item.push(ts.L);
  const std::optional<lua_Integer> given = ItemIdAt(ts.L, -1);
  lua_pop(ts.L, 1);
  const std::optional<u32> id = Index(given);
  if (!items)
    return Refuse(ts.L, kLuaNeedsSave, OptInt{});
  if (!id)
    return std::nullopt;
  Int total = 0;
  if (*id == 0)
    return total;
  for (size_t slot = 0; slot < items.SlotCount(); ++slot) {
    const ItemSaveData::Item held = items.At(slot);
    if (held.id == *id)
      total += Value(held.count);
  }
  return total;
}

constexpr u32 kInventoryCountMax = 99;

std::optional<u32> InventoryItemId(sol::this_state ts, const sol::object &item) {
  item.push(ts.L);
  const std::optional<lua_Integer> given = ItemIdAt(ts.L, -1);
  lua_pop(ts.L, 1);
  const std::optional<u32> id = Index(given);
  if (!id || *id == 0)
    return std::nullopt;
  return id;
}

std::optional<std::string_view> AddRefusal(const ItemSaveData &items, u32 id) {
  const u32 held = items.Count(id);
  if (held >= kInventoryCountMax)
    return "holds 99 of an item at most";
  if (held == 0 && items.UsedCount() >= items.SlotCount())
    return "needs a free slot";
  return std::nullopt;
}

OptInt InventoryAdd(sol::this_state ts, sol::object item, OptInt count) {
  const ItemSaveData items = Game::Get().ItemSaveData();
  if (!items)
    return Refuse(ts.L, kLuaNeedsSave, OptInt{});
  const std::optional<u32> id = InventoryItemId(ts, item);
  const std::optional<u32> asked = Index(count);
  if (!id || !asked)
    return std::nullopt;
  if (const std::optional<std::string_view> refusal = AddRefusal(items, *id))
    return Refuse(ts.L, *refusal, OptInt{0});
  const std::optional<ItemSaveData::Item> given =
      RunPreItemAdded(PreItemAdded{.itemId = *id,
                                   .count = *asked,
                                   .origin = {.source = ItemSource::kMod}});
  if (!given)
    return Refuse(ts.L, "was stopped by an OnPreItemAdded hook", OptInt{0});
  if (given->id != *id)
    if (const std::optional<std::string_view> refusal =
            AddRefusal(items, given->id))
      return Refuse(ts.L, *refusal, OptInt{0});
  const u32 before = items.Count(given->id);
  const u32 room = before < kInventoryCountMax ? kInventoryCountMax - before : 0;
  const u32 adding = std::min(given->count, room);
  if (adding)
    InventoryAddItem(items.Address(), static_cast<i32>(given->id),
                     static_cast<i32>(adding));
  const u32 after = items.Count(given->id);
  ItemSaveData::PublishChange(given->id, before, after, ItemSource::kMod);
  const u32 added = after > before ? after - before : 0;
  if (added < given->count)
    return Refuse(ts.L,
                  added < adding ? "needs a free slot"
                                 : "holds 99 of an item at most",
                  OptInt{Value(added)});
  return Value(added);
}

OptInt InventoryRemove(sol::this_state ts, sol::object item, OptInt count) {
  const ItemSaveData items = Game::Get().ItemSaveData();
  if (!items)
    return Refuse(ts.L, kLuaNeedsSave, OptInt{});
  const std::optional<u32> id = InventoryItemId(ts, item);
  const std::optional<u32> asked = Index(count);
  if (!id || !asked)
    return std::nullopt;
  const u32 before = items.Count(*id);
  const u32 taken = std::min(*asked, before);
  if (taken)
    InventoryRemoveItem(items.Address(), static_cast<i32>(*id),
                        static_cast<i32>(taken));
  const u32 after = items.Count(*id);
  ItemSaveData::PublishChange(*id, before, after, ItemSource::kMod);
  const u32 removed = before > after ? before - after : 0;
  if (removed < *asked)
    return Refuse(ts.L, "found fewer of the item", OptInt{Value(removed)});
  return Value(removed);
}

sol::table InventoryItems(sol::this_state ts) {
  sol::state_view lua(ts.L);
  sol::table out = lua.create_table();
  const ItemSaveData items = Game::Get().ItemSaveData();
  if (!items)
    return out;
  Int n = 0;
  for (size_t slot = 0; slot < items.SlotCount(); ++slot) {
    const ItemSaveData::Item item = items.At(slot);
    if (item.id == 0)
      continue;
    const MirrorRecord row = GameTables::ItemTable().Get(item.id);
    if (!row)
      continue;
    sol::table entry = lua.create_table();
    entry["item"] = row;
    entry["count"] = Value(item.count);
    out[++n] = entry;
  }
  return out;
}

constexpr std::array<LuaField, 1> kInventorySetGoldArgs{{
    {.name = "amount",
     .low = 0,
     .high = kWordMax,
     .required = true,
     .text = "The gold to hold. 0 or more. A value above 99999999 sets "
             "99999999."},
}};
const std::array<LuaField, 1> kInventoryCountArgs{{
    {.name = "item",
     .type = FieldType::kRow,
     .set = &kItemSet,
     .low = 0,
     .high = kWordMax,
     .required = true,
     .rows = &GameTables::ItemTable(),
     .text = "The item."},
}};

const std::array<LuaField, 2> kInventoryAddArgs{{
    {.name = "item",
     .type = FieldType::kRow,
     .set = &kItemSet,
     .low = 1,
     .high = kWordMax,
     .required = true,
     .rows = &GameTables::ItemTable(),
     .text = "The item."},
    {.name = "count",
     .low = 1,
     .high = kInventoryCountMax,
     .required = true,
     .text = "The number to add. 1 to 99."},
}};
const std::array<LuaField, 2> kInventoryRemoveArgs{{
    {.name = "item",
     .type = FieldType::kRow,
     .set = &kItemSet,
     .low = 1,
     .high = kWordMax,
     .required = true,
     .rows = &GameTables::ItemTable(),
     .text = "The item."},
    {.name = "count",
     .low = 1,
     .high = kInventoryCountMax,
     .required = true,
     .text = "The number to remove. 1 to 99."},
}};

constexpr std::array<LuaReturn, 2> kInventoryAddReturns{{
    {"number?",
     "The number added, 0 to count, or nil when no save is in play. When an "
     "OnPreItemAdded hook replaced the item, the number of the replacement "
     "added, 0 to the count the hook gave."},
    {"string?",
     "The reason when fewer were added or no save is in play, such as "
     "'inventory.Add needs a free slot'."},
}};
constexpr std::array<LuaReturn, 2> kInventoryRemoveReturns{{
    {"number?",
     "The number removed, 0 to count, or nil when no save is in play."},
    {"string?",
     "The reason when fewer were removed, 'inventory.Remove found fewer of "
     "the item', or when no save is in play, 'inventory.Remove works while a "
     "save is in play'."},
}};
constexpr std::array<LuaReturn, 2> kInventoryGoldReturns{{
    {"number?",
     "The gold."},
    {"string?",
     "The reason when no save is in play, 'inventory.GetGold works while "
     "a save is in play'."},
}};
constexpr std::array<LuaReturn, 2> kInventoryMedalsReturns{{
    {"number?",
     "The medals. 0 to 9999."},
    {"string?",
     "The reason when no save is in play, 'inventory.GetMedals works while "
     "a save is in play'."},
}};
constexpr std::array<LuaReturn, 2> kInventorySetGoldReturns{{
    {"boolean",
     "True when the gold was set."},
    {"string?",
     "The reason when no save is in play, 'inventory.SetGold works while "
     "a save is in play'."},
}};
constexpr std::array<LuaReturn, 2> kInventoryCountReturns{{
    {"number?",
     "The number held, counted across every slot that holds the item."},
    {"string?",
     "The reason when no save is in play, 'inventory.GetCount works while "
     "a save is in play'."},
}};
constexpr std::array<LuaReturn, 1> kInventoryItemsReturns{{
    {"table",
     "A list of tables with item, the db.item row, and count. Empty slots "
     "are excluded."},
}};

const std::array<LuaFunction, 7> kInventoryFunctions{{
    {.owner = "inventory",
     .name = "GetGold",
     .call = &LuaBody<&InventoryGold>,
     .returns = kInventoryGoldReturns,
     .text = "Returns the gold the party holds."},
    {.owner = "inventory",
     .name = "GetMedals",
     .call = &LuaBody<&InventoryMedals>,
     .returns = kInventoryMedalsReturns,
     .text = "Returns the medals the party holds."},
    {.owner = "inventory",
     .name = "SetGold",
     .args = kInventorySetGoldArgs,
     .call = &LuaBody<&InventorySetGold>,
     .returns = kInventorySetGoldReturns,
     .text = "Sets the gold the party holds."},
    {.owner = "inventory",
     .name = "GetCount",
     .args = kInventoryCountArgs,
     .call = &LuaBody<&InventoryCount>,
     .returns = kInventoryCountReturns,
     .text = "Returns how many of an item the party holds."},
    {.owner = "inventory",
     .name = "GetItems",
     .call = &LuaBody<&InventoryItems>,
     .returns = kInventoryItemsReturns,
     .text = "Returns the items the party holds."},
    {.owner = "inventory",
     .name = "Add",
     .args = kInventoryAddArgs,
     .call = &LuaBody<&InventoryAdd>,
     .returns = kInventoryAddReturns,
     .text = "Adds items to the inventory with no popup. The inventory holds "
             "at most 99 of an item. OnPreItemAdded runs first and can stop "
             "the add."},
    {.owner = "inventory",
     .name = "Remove",
     .args = kInventoryRemoveArgs,
     .call = &LuaBody<&InventoryRemove>,
     .returns = kInventoryRemoveReturns,
     .text = "Removes items from the inventory, up to the number held."},
}};

void BindInventory(sol::state_view state) {
  sol::table inventory = state.create_table();
  LuaFunction::Bind(inventory, kInventoryFunctions);
  state["inventory"] = inventory;
}

constexpr std::string_view kShopWhat =
    "a whole number from 1 to 999 or what shop.Add returned";

void EditShopItem(lua_State *L, const sol::object &shop,
                  const sol::object &item, const sol::object &price,
                  bool remove) {
  const std::string call = LuaFunction::Running(L).Call();
  shop.push(L);
  const std::optional<u32> number = ShopNumberAt(L, -1);
  lua_pop(L, 1);
  if (!number)
    Raise(L, LuaField::Is(call, "shop", kShopWhat));
  item.push(L);
  const std::optional<u32> id = Index(ItemIdAt(L, -1));
  lua_pop(L, 1);
  const std::optional<i64> cost =
      Given(price) ? Whole(price, 0, kInt32Max) : std::nullopt;
  if (!id)
    return;
  if (const std::optional<std::string> refused = GameTables::Get().EditShop(
          RowOwner(L), *number, *id,
          cost ? std::optional<u32>(static_cast<u32>(*cost)) : std::nullopt,
          remove))
    Raise(L, std::format("{} {}", call, *refused));
}

sol::table ShopAdd(sol::this_state ts, sol::object definition);

void ShopAddItem(sol::this_state ts, sol::object shop, sol::object item,
                 sol::object price) {
  EditShopItem(ts.L, shop, item, price, false);
}

void ShopRemoveItem(sol::this_state ts, sol::object shop, sol::object item) {
  EditShopItem(ts.L, shop, item, Nil(ts.L), true);
}

constexpr LuaField kShopArg{
    .name = "shop",
    .type = FieldType::kAny,
    .required = true,
    .text = "The shop. A shop number from 1 to 999 or the table shop.Add "
            "returns."};
const LuaField kShopItemArg{
    .name = "item",
    .type = FieldType::kRow,
    .set = &kItemSet,
    .low = 1,
    .high = kWordMax,
    .required = true,
    .rows = &GameTables::ItemTable(),
    .text = "The item, or the table db.item:Add returns."};

const std::array<LuaField, 3> kShopAddItemArgs{{
    kShopArg,
    kShopItemArg,
    {.name = "price",
     .low = 0,
     .high = kInt32Max,
     .text = "The buy price. 0 or more. nil or 0 uses the price of the "
             "item."},
}};
const std::array<LuaField, 2> kShopRemoveItemArgs{{kShopArg, kShopItemArg}};

constexpr std::array<LuaField, 2> kShopGoodFields{{
    {.name = "item",
     .type = FieldType::kAny,
     .required = true,
     .text = "The item. An ITEM_ member, a db.item row, the table db.item:Add "
             "returns or an item id."},
    {.name = "price",
     .low = 0,
     .high = kInt32Max,
     .text = "The buy price. 0 or more. nil or 0 uses the price of the "
             "item."},
}};

constexpr std::array<LuaField, 2> kShopDefinitionFields{{
    {.name = "key",
     .type = FieldType::kText,
     .required = true,
     .text = "The name of the shop inside the mod. 1 to 48 lowercase "
             "letters, digits and underscores. The shop keeps its number for "
             "the run."},
    {.name = "items",
     .type = FieldType::kList,
     .required = true,
     .text = "The buy list. 1 or more entries. An entry is an item as "
             "shop.AddItem takes it, or a ShopGood with a price.",
     .table = "ShopGood"},
}};

constexpr std::array<LuaField, 1> kShopAddArgs{{
    {.name = "definition",
     .type = FieldType::kAny,
     .required = true,
     .text = "The key and the buy list of the new shop.",
     .table = "ShopDefinition"},
}};

constexpr std::array<LuaReturn, 1> kShopAddReturns{{
    {"table", "The shop, a table with its number in id and its key."},
}};

const std::array<LuaFunction, 3> kShopFunctions{{
    {.owner = "shop",
     .name = "Add",
     .args = kShopAddArgs,
     .call = &LuaBody<&ShopAdd>,
     .returns = kShopAddReturns,
     .text = "Adds a shop with a buy list. Its number is 900 to 999 and stays "
             "the same for the run. A second call with the same key replaces "
             "the list. The shop reads the list at the next visit."},
    {.owner = "shop",
     .name = "AddItem",
     .args = kShopAddItemArgs,
     .call = &LuaBody<&ShopAddItem>,
     .text = "Adds an item to the buy list of a shop, or sets its price when "
             "the list holds it. The shop reads the list at the next visit."},
    {.owner = "shop",
     .name = "RemoveItem",
     .args = kShopRemoveItemArgs,
     .call = &LuaBody<&ShopRemoveItem>,
     .text = "Removes an item from the buy list of a shop. The shop reads the "
             "list at the next visit."},
}};

void BindShop(sol::state_view state) {
  sol::table shop = state.create_table();
  LuaFunction::Bind(shop, kShopFunctions);
  state["shop"] = shop;
}

// The bgm a script names with a db.bgm row, a number or a cue name.
std::optional<ScriptManTask::BGM> BGMOf(const sol::object &x) {
  if (x.get_type() == sol::type::string)
    return ScriptManTask::BGMNamed(x.as<std::string>());
  const std::optional<u32> id = IdOf(x, GameTables::BGMTable(), 0, kWordMax);
  if (!id)
    return std::nullopt;
  return ScriptManTask::BGMById(*id);
}

sol::object BGMRow(lua_State *L, const std::optional<ScriptManTask::BGM> &bgm) {
  if (!bgm)
    return Nil(L);
  const MirrorRecord row = GameTables::BGMTable().Get(bgm->id);
  return row ? sol::make_object(L, row) : Nil(L);
}

constexpr std::string_view kOutsideBattle = "works outside a battle";
constexpr std::string_view kOnField = "works while the party is on a map";

std::optional<std::string_view> BGMRefusal() {
  if (Game::Get().BattleTask())
    return kOutsideBattle;
  if (!Game::Get().ScriptManTask() || !Game::Get().FieldGameplayActive())
    return kOnField;
  return std::nullopt;
}

bool BGMPlay(sol::this_state ts, sol::object x) {
  if (const std::optional<std::string_view> why = BGMRefusal())
    return Refuse(ts.L, *why, false);
  const std::optional<ScriptManTask::BGM> target = BGMOf(x);
  if (!target)
    Raise(ts.L, LuaField::Is(LuaFunction::Running(ts.L).Call(), "bgm",
                              "a db.bgm row, a bgm id or a cue name"));
  return Game::Get().ScriptManTask().PlayBGM(target->id);
}

bool BGMStop(sol::this_state ts, sol::object options) {
  if (const std::optional<std::string_view> why = BGMRefusal())
    return Refuse(ts.L, *why, false);
  bool now = false;
  if (options.get_type() == sol::type::table) {
    const sol::object flag = options.as<sol::table>().get<sol::object>("now");
    now = flag.get_type() == sol::type::boolean && flag.as<bool>();
  }
  return Game::Get().ScriptManTask().StopBGM(now);
}

bool BGMRestore(sol::this_state ts) {
  if (const std::optional<std::string_view> why = BGMRefusal())
    return Refuse(ts.L, *why, false);
  return Game::Get().ScriptManTask().RestoreBGM();
}

sol::object BGMCurrent(sol::this_state ts) {
  return BGMRow(ts.L, Game::Get().ScriptManTask().CurrentBGM());
}

sol::object BGMOfMap(sol::this_state ts) {
  return BGMRow(ts.L, Game::Get().ScriptManTask().MapBGM());
}

constexpr std::array<LuaField, 1> kBGMPlayArgs{{
    {.name = "bgm",
     .type = FieldType::kAny,
     .required = true,
     .text = "The music. A db.bgm row, a bgm id or the name of a bgm cue.",
     .typeText = "DBRow, integer or string",
     .luaType = "DBRow|integer|string"},
}};
constexpr std::array<LuaField, 1> kBGMStopArgs{{
    {.name = "options",
     .type = FieldType::kBlock,
     .text = "Options. now = true stops the music immediately instead of "
             "fading it out."},
}};

constexpr std::array<LuaReturn, 2> kBGMPlayReturns{{
    {"boolean", "True when the change was made."},
    {"string?",
     "The reason off the field or during a battle, 'bgm.Play works while the "
     "party is on a map' or 'bgm.Play works outside a battle'."},
}};
constexpr std::array<LuaReturn, 2> kBGMStopReturns{{
    {"boolean", "True when the change was made."},
    {"string?",
     "The reason off the field or during a battle, 'bgm.Stop works while the "
     "party is on a map' or 'bgm.Stop works outside a battle'."},
}};
constexpr std::array<LuaReturn, 2> kBGMRestoreReturns{{
    {"boolean", "True when the change was made."},
    {"string?",
     "The reason off the field or during a battle, 'bgm.Restore works while the "
     "party is on a map' or 'bgm.Restore works outside a battle'."},
}};
constexpr std::array<LuaReturn, 1> kBGMCurrentReturns{{
    {"DBRow?",
     "The db.bgm row, or nil when the music is stopped or fading out."},
}};
constexpr std::array<LuaReturn, 1> kBGMMapReturns{{
    {"DBRow?",
     "The db.bgm row, or nil when the map has no music or the row does not "
     "exist."},
}};

constexpr std::array<LuaFunction, 5> kBGMFunctions{{
    {.owner = "bgm",
     .name = "Play",
     .args = kBGMPlayArgs,
     .call = &LuaBody<&BGMPlay>,
     .returns = kBGMPlayReturns,
     .text = "Starts a piece of music with a fade."},
    {.owner = "bgm",
     .name = "Stop",
     .args = kBGMStopArgs,
     .call = &LuaBody<&BGMStop>,
     .returns = kBGMStopReturns,
     .text = "Stops the music with a fade, or immediately."},
    {.owner = "bgm",
     .name = "Restore",
     .call = &LuaBody<&BGMRestore>,
     .returns = kBGMRestoreReturns,
     .text = "Starts the music of the current map again."},
    {.owner = "bgm",
     .name = "GetCurrent",
     .call = &LuaBody<&BGMCurrent>,
     .returns = kBGMCurrentReturns,
     .text = "Returns the music the last change started."},
    {.owner = "bgm",
     .name = "GetMapBGM",
     .call = &LuaBody<&BGMOfMap>,
     .returns = kBGMMapReturns,
     .text = "Returns the music of the current map."},
}};

void BindBGM(sol::state_view state) {
  sol::table bgm = state.create_table();
  LuaFunction::Bind(bgm, kBGMFunctions);
  state["bgm"] = bgm;
}

constexpr std::string_view kSkillCall = "db.skill:Add";
constexpr std::string_view kEffectCall = "db.effect:Add";
constexpr std::string_view kAbilityCall = "db.ability:Add";
constexpr std::string_view kItemCall = "db.item:Add";

const LuaField &FieldNamed(std::span<const LuaField> fields,
                           std::string_view name) {
  for (const LuaField &field : fields)
    if (field.name == name)
      return field;
  return fields.front();
}

const LuaField &SkillField(std::string_view name) {
  return FieldNamed(GameTables::SkillFields(), name);
}
const LuaField &PresentationField(std::string_view name) {
  return FieldNamed(GameTables::PresentationFields(), name);
}
const LuaField &EffectField(std::string_view name) {
  return FieldNamed(GameTables::EffectFields(), name);
}
const LuaField &AbilityField(std::string_view name) {
  return FieldNamed(Player::AbilityFields(), name);
}
const LuaField &ItemField(std::string_view name) {
  return FieldNamed(GameTables::ItemFields(), name);
}

std::optional<u32> EffectTypeNamed(std::string_view name) {
  if (const EnumEntry *entry = kEffectTypeSet.Named(name))
    return entry->value;
  return std::nullopt;
}

// The code an ability that carries only handlers is written with, because no
// stock class row, effect or call site of the engine reads it.
constexpr std::string_view kInertAbilityCode = "GOLD_GATHER";

std::optional<i64> AnyWhole(const sol::object &x) {
  return Whole(x, -kWholeMax, kWholeMax);
}

// A value as a field reads it. number holds a whole number, a member's value
// or a mask of members, text holds text or a member's name. A block keeps its
// table for its own fields, and a list with an element field holds its items.
struct FieldValue {
  i64 number = 0;
  f64 real = 0;
  std::string text;
  sol::table table;
  std::vector<FieldValue> items;
};

// Reads a value given for the field into out. Returns the message for a
// value the field does not take.
std::optional<std::string> ReadValue(const LuaField &field,
                                     std::string_view call,
                                     const sol::object &x, FieldValue &out) {
  switch (field.type) {
  case FieldType::kText:
    if (x.get_type() != sol::type::string)
      return field.Message(call);
    out.text = x.as<std::string>();
    return std::nullopt;
  case FieldType::kWhole: {
    const std::optional<i64> n = Whole(x, field.low, field.high);
    if (!n)
      return field.RangeMessage(call);
    out.number = *n;
    return std::nullopt;
  }
  case FieldType::kNumber:
    if (x.get_type() != sol::type::number)
      return field.Message(call);
    out.real = x.as<f64>();
    return std::nullopt;
  case FieldType::kMember: {
    if (field.set)
      if (const std::optional<u32> member = EnumValue(x, *field.set)) {
        out.number = *member;
        out.text = EnumName(x, *field.set);
        return std::nullopt;
      }
    if (const std::optional<i64> n = AnyWhole(x);
        n && std::find(field.numbers.begin(), field.numbers.end(), *n) !=
                 field.numbers.end()) {
      out.number = *n;
      return std::nullopt;
    }
    if (!field.wholeAllowed)
      return field.SetMessage(call);
    const std::optional<i64> n = Whole(x, field.low, field.high);
    if (!n)
      return field.RangeMessage(call);
    out.number = *n;
    return std::nullopt;
  }
  case FieldType::kMembers: {
    if (field.set)
      if (const std::optional<u32> single = EnumValue(x, *field.set)) {
        out.number = *single;
        return std::nullopt;
      }
    if (x.get_type() == sol::type::table && field.set) {
      const sol::table list = x.as<sol::table>();
      u32 mask = 0;
      const size_t count = list.size();
      for (size_t i = 1; i <= count; ++i) {
        const std::optional<u32> member =
            EnumValue(list.get<sol::object>(static_cast<Int>(i)), *field.set);
        if (!member)
          return field.SetMessage(call);
        mask |= *member;
      }
      if (const std::optional<std::string> issue =
              field.CheckMembers(call, mask))
        return issue;
      out.number = mask;
      return std::nullopt;
    }
    if (!field.wholeAllowed || x.is<EnumMember>())
      return field.SetMessage(call);
    const std::optional<i64> n = Whole(x, field.low, field.high);
    if (!n)
      return field.RangeMessage(call);
    out.number = *n;
    return std::nullopt;
  }
  case FieldType::kList:
  case FieldType::kBlock:
    if (x.get_type() != sol::type::table)
      return field.Message(call);
    return std::nullopt;
  case FieldType::kRow: {
    if (field.set)
      if (const std::optional<u32> member = EnumValue(x, *field.set)) {
        out.number = *member;
        return std::nullopt;
      }
    const std::optional<u32> id =
        field.rows ? IdOf(x, *field.rows, field.low, field.high)
                   : std::nullopt;
    if (!id)
      return field.Message(call);
    out.number = *id;
    return std::nullopt;
  }
  case FieldType::kFunction:
    if (x.get_type() != sol::type::function)
      return field.Message(call);
    return std::nullopt;
  case FieldType::kAny:
    return std::nullopt;
  }
  return std::nullopt;
}

std::string CallSite(lua_State *L) {
  lua_Debug ar{};
  for (int level = 1; lua_getstack(L, level, &ar); ++level) {
    lua_getinfo(L, "Sl", &ar);
    if (ar.currentline > 0)
      return std::format("{}:{}", ar.short_src, ar.currentline);
  }
  return "?";
}

void WarnRefusal(lua_State *L, const std::string &reason) {
  const std::string site = CallSite(L);
  const std::string key = site + " " + reason;
  lua_getfield(L, LUA_REGISTRYINDEX, kLuaRefusalSitesKey);
  if (!lua_istable(L, -1)) {
    lua_pop(L, 1);
    lua_newtable(L);
    lua_pushvalue(L, -1);
    lua_setfield(L, LUA_REGISTRYINDEX, kLuaRefusalSitesKey);
  }
  lua_getfield(L, -1, key.c_str());
  const bool warned = lua_toboolean(L, -1) != 0;
  lua_pop(L, 1);
  if (!warned) {
    lua_pushboolean(L, 1);
    lua_setfield(L, -2, key.c_str());
    const std::string id = LuaModId(L);
    REXBD_WARN("lua [{}] {}: {}", id.empty() ? LuaFolder(L) : id, site,
               reason);
  }
  lua_pop(L, 1);
}

int CheckedCall(lua_State *L) {
  const LuaFunction &function = LuaFunction::Running(L);
  const int first = function.kind == LuaKind::kMethod ? 2 : 1;
  const int top = lua_gettop(L);
  for (size_t i = 0; i < function.args.size(); ++i) {
    const LuaField &arg = function.args[i];
    if (arg.lenient || arg.type == FieldType::kAny)
      continue;
    const int index = first + static_cast<int>(i);
    std::optional<std::string> issue;
    {
      const sol::object value = index <= top ? sol::object(L, index) : Nil(L);
      if (!Given(value)) {
        if (arg.required)
          issue = arg.Message(function.Call());
      } else {
        FieldValue read;
        issue = ReadValue(arg, function.Call(), value, read);
      }
    }
    if (issue)
      Raise(L, *issue);
  }
  lua_pushnil(L);
  lua_setfield(L, LUA_REGISTRYINDEX, kLuaRefusalKey);
  const int results = function.call(L);
  lua_getfield(L, LUA_REGISTRYINDEX, kLuaRefusalKey);
  if (lua_isnil(L, -1)) {
    lua_pop(L, 1);
    return results;
  }
  const std::string reason =
      std::format("{} {}", function.Call(), lua_tostring(L, -1));
  lua_pop(L, 1);
  lua_pushnil(L);
  lua_setfield(L, LUA_REGISTRYINDEX, kLuaRefusalKey);
  WarnRefusal(L, reason);
  lua_pushlstring(L, reason.data(), reason.size());
  return results + 1;
}

struct FileEngine {
  u32 file;
  u32 engine;
};

constexpr u32 kEngineEffectAbility = 48;

constexpr std::array<FileEngine, 62> kEffectTypeMap{{
    {6, 0},   {7, 1},   {8, 2},   {9, 3},   {10, 4},  {11, 5},  {12, 6},
    {13, 7},  {14, 8},  {15, 10}, {41, 9},  {49, 11}, {50, 12}, {16, 14},
    {17, 15}, {18, 16}, {19, 17}, {20, 18}, {51, 19}, {52, 20}, {21, 22},
    {22, 23}, {23, 24}, {24, 25}, {25, 26}, {26, 27}, {38, 28}, {39, 29},
    {29, 31}, {30, 32}, {31, 33}, {32, 34}, {33, 35}, {42, 36}, {0, 38},
    {1, 39},  {27, 40}, {28, 41}, {2, 43},  {3, 44},  {4, 45},  {5, 46},
    {34, 48}, {35, 49}, {36, 50}, {40, 51}, {37, 47}, {43, 52}, {44, 53},
    {45, 54}, {46, 55}, {47, 56}, {48, 57}, {53, 58}, {54, 59}, {55, 60},
    {56, 61}, {58, 62}, {59, 63}, {60, 66}, {61, 64}, {62, 65},
}};

constexpr std::array<FileEngine, 10> kStatusMap{{
    {0, 0}, {1, 1}, {2, 6}, {3, 2}, {4, 3},
    {5, 4}, {6, 7}, {7, 8}, {8, 9}, {9, 10},
}};

constexpr std::array<FileEngine, 34> kStateMap{{
    {2, 10},  {3, 11},  {6, 24},  {7, 22},  {8, 7},   {9, 8},   {11, 0},
    {12, 11}, {13, 12}, {14, 25}, {15, 26}, {16, 27}, {17, 28}, {18, 13},
    {19, 14}, {20, 23}, {21, 1},  {22, 2},  {23, 3},  {24, 9},  {25, 5},
    {26, 6},  {27, 15}, {28, 16}, {29, 17}, {30, 18}, {31, 34}, {32, 35},
    {33, 19}, {34, 20}, {35, 29}, {36, 30}, {37, 31}, {38, 32},
}};

// bdSkillEffectApply removes a state below this engine code when the row's
// duration is 0, and one from it up when the value is 0.
constexpr u32 kFirstUntimedStateCode = 21;

std::vector<u32> FilesOf(std::span<const FileEngine> map, u32 engine) {
  std::vector<u32> files;
  for (const FileEngine &pair : map)
    if (pair.engine == engine)
      files.push_back(pair.file);
  return files;
}

std::optional<u32> FileTypeOf(u32 engineType) {
  const std::vector<u32> files = FilesOf(kEffectTypeMap, engineType);
  if (files.empty())
    return std::nullopt;
  return files.front();
}

constexpr std::array<FileEngine, 21> kBattleFlagLoads{{
    {0, 20},  {1, 16},  {2, 0},   {3, 1},   {4, 2},   {5, 3},   {6, 4},
    {7, 5},   {8, 6},   {9, 9},   {10, 7},  {11, 12}, {12, 22}, {13, 23},
    {14, 11}, {15, 8},  {16, 13}, {17, 14}, {18, 15}, {19, 21}, {20, 17},
}};

constexpr std::array<FileEngine, 3> kOneHigherLoads{{{0, 1}, {1, 2}, {2, 3}}};

constexpr std::array<FileEngine, 2> kAttackKindLoads{{{0, 1}, {1, 2}}};

std::span<const FileEngine> ParamLoads(std::string_view field) {
  if (field == "status")
    return kStatusMap;
  if (field == "state")
    return kStateMap;
  if (field == "flag")
    return kBattleFlagLoads;
  if (field == "removal" || field == "row")
    return kOneHigherLoads;
  if (field == "attack_kind")
    return kAttackKindLoads;
  return {};
}

std::optional<u32> FileParamOf(std::string_view field, u32 engineParam) {
  const std::span<const FileEngine> loads = ParamLoads(field);
  if (loads.empty())
    return engineParam;
  const std::vector<u32> files = FilesOf(loads, engineParam);
  if (files.empty())
    return std::nullopt;
  return files.front();
}

constexpr std::array<std::pair<u32, u32>, 26> kAbilityFileParams{{
    {0, 50},  {1, 17},  {2, 52},  {3, 72},  {4, 18},  {5, 51},  {6, 77},
    {7, 53},  {8, 54},  {9, 26},  {10, 23}, {11, 49}, {12, 44}, {13, 73},
    {14, 71}, {15, 20}, {16, 21}, {17, 22}, {18, 55}, {19, 32}, {20, 68},
    {21, 69}, {22, 42}, {23, 40}, {24, 37}, {25, 38},
}};

const LuaField *ParamFieldOf(u32 type) {
  if (std::ranges::contains(kEffectTypesTimed, static_cast<EffectType>(type)))
    return &EffectField("timed");
  if (type == static_cast<u32>(EffectType::kFormChange))
    return &EffectField("param");
  const std::string label = kEffectTypeSet.Label(type);
  if (label.empty())
    return nullptr;
  for (const LuaField &field : GameTables::EffectFields())
    if (field.withType == label)
      return &field;
  return nullptr;
}

std::string EffectTypeText(u32 type) {
  const std::string label = kEffectTypeSet.Label(type);
  return label.empty() ? std::format("file type {}", type)
                       : kEffectTypeSet.Constant(label);
}

// The cell of an effect row that holds the value of an ability by its code.
u32 AbilityValueCell(u32 code) {
  switch (code) {
  case 17:
    return 8;
  case 18:
    return 10;
  case 20:
  case 22:
    return 13;
  case 21:
    return static_cast<u32>(EffectCell::kAttributes);
  case 50:
  case 51:
  case 72:
    return static_cast<u32>(EffectCell::kSkill);
  case 69:
    return 15;
  case 77:
    return 11;
  case 40:
    return 14;
  default:
    return static_cast<u32>(EffectCell::kValue);
  }
}

// The set of keywords the game's class table writes the param of the code in,
// empty for a code whose param is a plain number.
const EnumSet *AbilityParamSet(u32 code) {
  switch (code) {
  case kAbilityTrance:
    return &kTranceSet;
  case kAbilityDowble:
    return &kDowbleSet;
  case kAbilityProtection:
    return &kProtectionSet;
  case kAbilityCaution:
    return &kCautionSet;
  case kAbilityInvalid:
    return &kInvalidSet;
  default:
    return nullptr;
  }
}

enum class ParamKind { kSkill, kEffect, kAttributes, kClass, kMarker, kNumber };

ParamKind ParamKindOf(u32 code) {
  switch (code) {
  case 1:
  case 7:
  case 50:
  case 51:
  case 72:
    return ParamKind::kSkill;
  case 20:
  case 22:
    return ParamKind::kEffect;
  case 21:
    return ParamKind::kAttributes;
  case 19:
    return ParamKind::kClass;
  case 18:
  case 30:
  case 31:
  case 35:
  case 45:
  case 46:
  case 49:
  case 56:
  case 57:
  case 61:
  case 64:
  case 65:
  case 67:
  case 70:
  case 75:
    return ParamKind::kMarker;
  default:
    return ParamKind::kNumber;
  }
}

// Where a definition reader sends what it finds wrong, each issue with the
// path of the field it is about. A raising sink raises the first issue. A
// collecting sink keeps every issue, and the reader goes on with what it can
// still read, so its result is only for showing.
class FieldErrors {
public:
  FieldErrors(lua_State *L, bool raise) : L_(L), raise_(raise) {}

  void Report(std::string_view field, std::string message) {
    if (raise_)
      Raise(L_, message);
    std::string path = prefix_ + std::string(field);
    if (path.ends_with('.'))
      path.pop_back();
    issues_.push_back({std::move(path), std::move(message)});
  }

  // Fields reported from here on sit under the prefix, such as "effects.1.".
  void SetPrefix(std::string prefix) { prefix_ = std::move(prefix); }
  const std::string &Prefix() const { return prefix_; }
  lua_State *State() const { return L_; }

  const std::vector<PanelIssue> &Issues() const { return issues_; }

private:
  lua_State *L_;
  bool raise_;
  std::string prefix_;
  std::vector<PanelIssue> issues_;
};

std::optional<ModRowKey> ReadKey(FieldErrors &issues, std::string_view call,
                                 const sol::table &fields, lua_State *L,
                                 bool required) {
  const sol::object key = fields.get<sol::object>("key");
  if (!Given(key)) {
    if (required)
      issues.Report("key", std::format("{} needs key, 1 to 48 lowercase "
                                       "letters, digits and underscores",
                                       call));
    return std::nullopt;
  }
  const std::string text = key.get_type() == sol::type::string
                               ? key.as<std::string>()
                               : sol::type_name(L, key.get_type());
  if (key.get_type() != sol::type::string || !GameTables::IsKeyText(text)) {
    issues.Report("key", std::format("'key' of {} is 1 to 48 lowercase "
                                     "letters, digits and underscores, and "
                                     "'{}' is not",
                                     call, text));
    return std::nullopt;
  }
  return ModRowKey{LuaModId(L), text};
}

// Reports each key of the table that names none of the fields.
void CheckKeys(FieldErrors &issues, std::string_view call,
               const sol::table &table, std::span<const LuaField> fields) {
  for (const auto &entry : table) {
    const sol::object key = entry.first;
    if (key.get_type() != sol::type::string) {
      issues.Report("", LuaField::KeysMessage(call));
      continue;
    }
    const std::string name = key.as<std::string>();
    if (std::none_of(fields.begin(), fields.end(),
                     [&name](const LuaField &f) { return f.name == name; }))
      issues.Report(name, LuaField::NotAFieldMessage(call, name));
  }
}

sol::table ShopAdd(sol::this_state ts, sol::object definition) {
  lua_State *L = ts.L;
  const std::string call = LuaFunction::Running(L).Call();
  if (definition.get_type() != sol::type::table)
    Raise(L, LuaField::Is(call, "definition", "a ShopDefinition table"));
  const sol::table fields = definition.as<sol::table>();
  FieldErrors issues(L, true);
  CheckKeys(issues, call, fields, kShopDefinitionFields);
  const std::optional<ModRowKey> key = ReadKey(issues, call, fields, L, true);
  const sol::object list = fields.get<sol::object>("items");
  const size_t count = list.get_type() == sol::type::table
                           ? list.as<sol::table>().size()
                           : 0;
  if (count == 0)
    Raise(L, LuaField::Is(call, "items", "an array of 1 or more items"));
  const sol::table items = list.as<sol::table>();

  std::vector<ShopGood> goods;
  for (size_t i = 1; i <= count; ++i) {
    const std::string at = std::format("items.{}", i);
    sol::object item = items.get<sol::object>(static_cast<Int>(i));
    sol::object price = Nil(L);
    std::string itemAt = at;
    item.push(L);
    const bool good =
        lua_type(L, -1) == LUA_TTABLE && !LuaAddedRowType(L, -1);
    lua_pop(L, 1);
    if (good) {
      const sol::table entry = item.as<sol::table>();
      for (const auto &[name, value] : entry) {
        const std::string text = name.get_type() == sol::type::string
                                     ? name.as<std::string>()
                                     : std::string();
        if (text != "item" && text != "price")
          Raise(L, LuaField::NotAFieldMessage(call, at + "." + text));
      }
      item = entry.get<sol::object>("item");
      price = entry.get<sol::object>("price");
      itemAt = at + ".item";
    }
    item.push(L);
    const std::optional<lua_Integer> id = ItemIdAt(L, -1);
    lua_pop(L, 1);
    if (!id || *id < 1 || *id > kInt32Max)
      Raise(L, LuaField::Is(call, itemAt,
                            "an ITEM_ member, a db.item row, what db.item:Add "
                            "returned or an item id"));
    ShopGood out;
    out.item = static_cast<u32>(*id);
    if (Given(price)) {
      const std::optional<i64> cost = Whole(price, 0, kInt32Max);
      if (!cost)
        Raise(L, LuaField::Is(call, at + ".price",
                              "a whole number from 0 to 2147483647"));
      out.price = static_cast<u32>(*cost);
    }
    goods.push_back(std::move(out));
  }

  u32 number = 0;
  if (const std::optional<std::string> refused = GameTables::Get().AddShop(
          RowOwner(L), *key, std::move(goods), number))
    Raise(L, std::format("{} {}", call, *refused));
  sol::table added = sol::state_view(L).create_table();
  added["id"] = Value(number);
  added["key"] = key->Text();
  return added;
}

// Reads one field of a definition from the table. Empty for a field that is
// absent, which is an issue when need is set, and for a value the field does
// not take. A block's keys are checked against its fields, and a list with an
// element field reads each item as that field.
std::optional<FieldValue> ReadField(FieldErrors &issues, std::string_view call,
                                    const sol::table &table,
                                    const LuaField &field, bool need) {
  const sol::object x = table.get<sol::object>(std::string(field.name));
  if (!Given(x)) {
    if (need)
      issues.Report(field.name, field.Message(call));
    return std::nullopt;
  }
  FieldValue read;
  if (std::optional<std::string> issue = ReadValue(field, call, x, read)) {
    issues.Report(field.name, std::move(*issue));
    return std::nullopt;
  }
  if (field.type == FieldType::kBlock) {
    read.table = x.as<sol::table>();
    if (field.fields) {
      const std::string outer = issues.Prefix();
      issues.SetPrefix(std::format("{}{}.", outer, field.name));
      CheckKeys(issues, call, read.table, field.fields());
      issues.SetPrefix(outer);
    }
  } else if (field.type == FieldType::kList && field.fields) {
    const LuaField &element = field.fields().front();
    const sol::table list = x.as<sol::table>();
    const size_t count = list.size();
    for (size_t i = 1; i <= count; ++i) {
      FieldValue item;
      if (std::optional<std::string> issue = ReadValue(
              element, call, list.get<sol::object>(static_cast<Int>(i)),
              item)) {
        issues.Report(std::format("{}.{}", field.name, i), std::move(*issue));
        continue;
      }
      read.items.push_back(std::move(item));
    }
  }
  return read;
}

struct InnerEffect;

// An effect definition as read, not yet added. inner holds the effects its
// cells name by definition, which are added first and their ids written into
// those cells. apply holds the function of a row written in Lua.
struct EffectParse {
  EffectDefinition definition;
  std::vector<InnerEffect> inner;
  sol::object apply;
};

struct InnerEffect {
  u32 cell = 0;
  EffectParse effect;
};

// An effect a definition names: a file id, or a definition of its own that
// is added before the definition naming it.
struct EffectRefParse {
  u32 id = 0;
  std::optional<EffectParse> defined;
};

std::string EffectRefMessage(std::string_view call, std::string_view field) {
  return LuaField::Is(call, field,
                      "an effect: a file id of the effect table, a "
                      "db.effect row, what db.effect:Add "
                      "returned or an effect definition");
}

EffectParse ParseEffect(FieldErrors &issues, std::string_view call,
                        const sol::table &fields, std::vector<u32> &pending);

// The effect a script names with a number, a db.effect row, what
// db.effect:Add returned or an effect definition. Empty for anything
// else, which the caller reports. pending holds the ids effects defined
// earlier in the same call give themselves, which they hold once added.
std::optional<EffectRefParse> ParseEffectRef(FieldErrors &issues,
                                             std::string_view call,
                                             const sol::object &x,
                                             std::vector<u32> &pending,
                                             bool itemEffects = false) {
  if (x.is<MirrorRecord>()) {
    const MirrorRecord &record = x.as<MirrorRecord &>();
    if (record.Collection() != &GameTables::EffectTable() || !record ||
        !record.HasId())
      return std::nullopt;
    return EffectRefParse{record.Id()};
  }
  std::optional<Int> id = AnyWhole(x);
  if (x.get_type() == sol::type::table) {
    const sol::table t = x.as<sol::table>();
    if (Given(t.get<sol::object>("type")))
      return EffectRefParse{0, ParseEffect(issues, call, t, pending)};
    id = AnyWhole(t.get<sol::object>("id"));
  }
  if (!id || *id < 0 || *id > kSkillIdMax)
    return std::nullopt;
  const u32 file = static_cast<u32>(*id);
  GameTables &tables = GameTables::Get();
  if (!tables.EffectExists(file) &&
      std::find(pending.begin(), pending.end(), file) == pending.end() &&
      !(itemEffects && tables.ItemEffectExists(file)))
    return std::nullopt;
  return EffectRefParse{file};
}

// Registry table of the number of the newest handler of each effect row
// written in Lua, by the event the handler runs under.
constexpr const char *kLuaEffectGenerationKey = "reblue.effect_generation";

// The result codes of bdSkillEffectApply.
constexpr u32 kLuaEffectNone = 0;
constexpr u32 kLuaEffectMissed = 1;
constexpr u32 kLuaEffectApplied = 2;

// Where the handler of the effect row running now leaves its result code.
std::optional<u32> *g_luaEffectResult = nullptr;

std::string LuaEffectEvent(const ModRowKey &row) {
  return std::format("{} {}", kEffectCall, row.Text());
}

// The number of the newest handler of the event, raised by one first when bump
// is set.
lua_Integer EffectGeneration(lua_State *L, const std::string &event,
                             bool bump) {
  lua_getfield(L, LUA_REGISTRYINDEX, kLuaEffectGenerationKey);
  if (!lua_istable(L, -1)) {
    lua_pop(L, 1);
    lua_newtable(L);
    lua_pushvalue(L, -1);
    lua_setfield(L, LUA_REGISTRYINDEX, kLuaEffectGenerationKey);
  }
  lua_getfield(L, -1, event.c_str());
  lua_Integer generation = lua_tointeger(L, -1);
  lua_pop(L, 1);
  if (bump) {
    lua_pushinteger(L, ++generation);
    lua_setfield(L, -2, event.c_str());
  }
  lua_pop(L, 1);
  return generation;
}

// Registers the function of an effect row written in Lua as a handler of the
// row's event, so it is dropped with the mod and removed when it raises. A row
// defined again runs only its newest function.
void AttachEffectFunction(lua_State *L, const ModRowKey &row,
                          const sol::object &apply) {
  std::string event = LuaEffectEvent(row);
  const lua_Integer generation = EffectGeneration(L, event, true);
  const sol::main_protected_function fn =
      apply.as<sol::main_protected_function>();
  sol::table holder = sol::state_view(L).create_table();
  holder.set_function("wrapper", [fn, event, generation](sol::this_state ts,
                                                         sol::object target,
                                                         sol::object e) {
    if (EffectGeneration(ts.L, event, false) != generation)
      return;
    sol::protected_function_result result = fn(target, e);
    if (!result.valid()) {
      const sol::error error = result;
      Raise(ts.L, error.what());
    }
    const sol::object answer = result.return_count() > 0
                                   ? result.get<sol::object>(0)
                                   : Nil(ts.L);
    u32 code = kLuaEffectNone;
    if (answer.get_type() == sol::type::boolean)
      code = answer.as<bool>() ? kLuaEffectApplied : kLuaEffectMissed;
    else if (Given(answer))
      Raise(ts.L, std::format("apply returns true, false or nil, and it "
                              "returned a {}",
                              sol::type_name(ts.L, answer.get_type())));
    if (g_luaEffectResult)
      *g_luaEffectResult = code;
  });
  holder.get<sol::object>("wrapper").push(L);
  LuaMod::AddInternalHandler(L, event);
}

// Adds an effect definition and the effects its cells name, raising on a
// refusal.
u32 CommitEffect(lua_State *L, std::string_view call, EffectParse &parse) {
  for (InnerEffect &inner : parse.inner)
    parse.definition.cells[inner.cell] =
        static_cast<i32>(CommitEffect(L, call, inner.effect));
  if (!parse.definition.row.key.empty()) {
    const u32 number = GameTables::Get().SessionNumber(ModTable::kEffect,
                                                       parse.definition.row);
    if (number == 0)
      Raise(L, std::format("{}: no effect id is left", call));
    parse.definition.id = number;
  }
  const DefinedEffect defined =
      GameTables::Get().AddEffect(RowOwner(L), parse.definition);
  if (defined.refused)
    Raise(L, std::format("{}: {}", call, *defined.refused));
  if (parse.apply.valid())
    AttachEffectFunction(L, parse.definition.row, parse.apply);
  return defined.id;
}

// The param word of an ability, typed by what its code takes. An effect it
// names by definition comes back in effect, whose id becomes the word once
// it is added.
struct AbilityParamRead {
  u32 word = 0;
  std::optional<EffectParse> effect;
};

std::optional<AbilityParamRead>
ParseAbilityParam(FieldErrors &issues, std::string_view call, u32 code,
                  const sol::object &param, std::vector<u32> &pending) {
  const std::string keyword = Player::AbilityKeyword(code);
  const auto wrong = [&](std::string_view takes) {
    issues.Report("param", std::format("'param' of {} for {} is {}", call,
                                       keyword, takes));
    return std::optional<AbilityParamRead>();
  };
  switch (ParamKindOf(code)) {
  case ParamKind::kSkill: {
    const std::optional<u32> skill =
        Given(param) ? SkillIdOf(param) : std::nullopt;
    if (!skill)
      return wrong("a skill: an id, a db.skill row or what "
                   "db.skill:Add returned");
    return AbilityParamRead{*skill};
  }
  case ParamKind::kEffect: {
    if (!Given(param))
      return wrong("an effect: a file id of the effect table, a "
                   "db.effect row, what db.effect:Add returned "
                   "or an effect definition");
    std::optional<EffectRefParse> ref =
        ParseEffectRef(issues, call, param, pending);
    if (!ref) {
      issues.Report("param", EffectRefMessage(call, "param"));
      return std::nullopt;
    }
    if (!ref->defined && GameTables::Get().IsLuaEffect(ref->id)) {
      issues.Report("param", std::format("'param' of {} for {} cannot name "
                                         "effect {}. An effect written in "
                                         "Lua runs only from a skill or a "
                                         "used item",
                                         call, keyword, ref->id));
      return std::nullopt;
    }
    return AbilityParamRead{ref->id, std::move(ref->defined)};
  }
  case ParamKind::kAttributes: {
    if (!Given(param))
      return wrong("a list of ATTRIBUTE_ members");
    const LuaField field{.name = "param",
                         .type = FieldType::kMembers,
                         .set = &kAttributeSet,
                         .atLeastOne = true};
    FieldValue read;
    if (std::optional<std::string> issue =
            ReadValue(field, call, param, read)) {
      issues.Report("param", std::move(*issue));
      return std::nullopt;
    }
    return AbilityParamRead{static_cast<u32>(read.number)};
  }
  case ParamKind::kClass: {
    if (const std::optional<u32> member = EnumValue(param, kClassSet))
      return AbilityParamRead{*member};
    const std::optional<Int> n = AnyWhole(param);
    if (!n || *n < 0 || *n >= static_cast<Int>(kCharaClassCount))
      return wrong("a member of " + kClassSet.Prefix());
    return AbilityParamRead{static_cast<u32>(*n)};
  }
  case ParamKind::kMarker:
    if (Given(param) && AnyWhole(param) != 0)
      return wrong("not read, leave it out or write 0");
    return AbilityParamRead{};
  case ParamKind::kNumber: {
    if (!Given(param))
      return AbilityParamRead{};
    const EnumSet *set = AbilityParamSet(code);
    if (set)
      if (const std::optional<u32> member = EnumValue(param, *set))
        return AbilityParamRead{*member};
    const std::optional<Int> n = AnyWhole(param);
    if (!n || *n < 0 || *n > kWordMax)
      return wrong(!set ? std::string("a whole number of 0 or more")
                        : std::format("a member of {} or a whole "
                                      "number of 0 or more",
                                      set->Prefix()));
    return AbilityParamRead{static_cast<u32>(*n)};
  }
  }
  return AbilityParamRead{};
}

// The fields an effect row written in Lua takes beside apply.
constexpr std::array<std::string_view, 4> kLuaEffectFields{"key", "value",
                                                           "duration", "rate"};

// An effect row whose behavior is the function in apply. Its type cell holds
// a file type the loader has no entry for.
EffectParse ParseLuaEffect(FieldErrors &issues, std::string_view call,
                           const sol::table &fields) {
  EffectParse parse;
  EffectDefinition &definition = parse.definition;
  for (const LuaField &field : GameTables::EffectFields())
    if (field.name != "apply" &&
        !std::ranges::contains(kLuaEffectFields, field.name) &&
        Given(fields.get<sol::object>(std::string(field.name))))
      issues.Report(field.name,
                    std::format("'{}' of {} does not go with apply. An effect "
                                "written in Lua takes key, value, duration "
                                "and rate",
                                field.name, call));
  if (const std::optional<ModRowKey> key =
          ReadKey(issues, call, fields, issues.State(), true))
    definition.row = *key;

  std::array<i32, kEffectCellCount> &cells = definition.cells;
  cells[static_cast<u32>(EffectCell::kType)] =
      static_cast<i32>(kEffectFileTypeLua);
  cells[static_cast<u32>(EffectCell::kRate)] =
      static_cast<i32>(kEffectRateDefault);
  const auto cell = [&](EffectCell at, std::string_view name) {
    if (const std::optional<FieldValue> given =
            ReadField(issues, call, fields, EffectField(name), false))
      cells[static_cast<u32>(at)] = static_cast<i32>(given->number);
  };
  cell(EffectCell::kValue, "value");
  cell(EffectCell::kDuration, "duration");
  cell(EffectCell::kRate, "rate");
  if (ReadField(issues, call, fields, EffectField("apply"), true))
    parse.apply = fields.get<sol::object>("apply");
  definition.lua = true;
  return parse;
}

EffectParse ParseEffect(FieldErrors &issues, std::string_view call,
                        const sol::table &fields, std::vector<u32> &pending) {
  CheckKeys(issues, call, fields, GameTables::EffectFields());
  if (Given(fields.get<sol::object>("apply")))
    return ParseLuaEffect(issues, call, fields);
  EffectParse parse;
  EffectDefinition &definition = parse.definition;
  std::array<i32, kEffectCellCount> &cells = definition.cells;
  const auto read = [&](std::string_view name) {
    return ReadField(issues, call, fields, EffectField(name), false);
  };

  if (const std::optional<FieldValue> id = read("id"))
    definition.id = static_cast<u32>(id->number);

  const auto mark = [&definition](EffectCell cell) {
    definition.givenCells.push_back(static_cast<u32>(cell));
  };
  const std::vector<std::string> stockCells =
      definition.id ? GameTables::Get().StockEffectCells(*definition.id)
                     : std::vector<std::string>();
  const bool update = !stockCells.empty();
  if (const std::optional<ModRowKey> key =
          ReadKey(issues, call, fields, issues.State(), false))
    definition.row = *key;
  if (definition.id && !update)
    issues.Report("id", std::format("'id' of {} is a stock effect to change, "
                                    "and {} is not one. A new effect takes "
                                    "key or nothing",
                                    call, *definition.id));
  else if (definition.id && Given(fields.get<sol::object>("key")))
    issues.Report("id", std::format("'id' and 'key' of {} cannot go together",
                                    call));

  const sol::object typeField = fields.get<sol::object>("type");
  std::optional<u32> known;
  if (!Given(typeField)) {
    if (!update)
      issues.Report("type", std::format("{} needs type, a member of {}", call,
                                        kEffectTypeSet.Prefix()));
    else
      known = static_cast<u32>(std::atoi(
          stockCells[static_cast<u32>(EffectCell::kType)].c_str()));
  } else if (const std::optional<FieldValue> given = read("type")) {
    known = static_cast<u32>(given->number);
    cells[static_cast<u32>(EffectCell::kType)] = static_cast<i32>(*known);
    mark(EffectCell::kType);
  }
  const u32 type = known.value_or(0);

  const bool hpOrMP = type == static_cast<u32>(EffectType::kHPChange) ||
                      type == static_cast<u32>(EffectType::kMPChange);
  const LuaField *paramField = known ? ParamFieldOf(type) : nullptr;

  const sol::object param = fields.get<sol::object>("param");
  const sol::object ability = fields.get<sol::object>("ability");
  const sol::object timed = fields.get<sol::object>("timed");
  const sol::object attackKind = fields.get<sol::object>("attack_kind");
  const auto misplaced = [update](bool given, bool wanted) {
    return update ? given && !wanted : given != wanted;
  };
  for (const LuaField &field : GameTables::EffectFields()) {
    if (field.withType.empty() || !known)
      continue;
    const bool given =
        Given(fields.get<sol::object>(std::string(field.name)));
    if (misplaced(given, type == EffectTypeNamed(field.withType)))
      issues.Report(field.name,
                    std::format("'{}' of {} goes with type {}, and with that "
                                "type only",
                                field.name, call,
                                kEffectTypeSet.Constant(field.withType)));
  }

  const u32 paramCell = static_cast<u32>(EffectCell::kParam);
  const auto cell = [&](EffectCell at,
                        const std::optional<FieldValue> &given) {
    if (!given)
      return;
    cells[static_cast<u32>(at)] = static_cast<i32>(given->number);
    mark(at);
  };
  const bool abilityField = paramField && paramField->set == &kAbilityCodeSet;
  const bool timedField = paramField && paramField->name == "timed";
  const bool rawField = paramField && paramField->name == "param";
  if (paramField && paramField->set && !abilityField &&
      Given(fields.get<sol::object>(std::string(paramField->name))))
    cell(EffectCell::kParam, read(paramField->name));

  if (known && Given(timed)) {
    const bool neverTimed = type == static_cast<u32>(EffectType::kMaxHP) ||
                            type == static_cast<u32>(EffectType::kMaxMP);
    if (!timedField) {
      issues.Report("timed",
                    std::format("'timed' of {} does not go with type {}{}",
                                call, EffectTypeText(type),
                                neverTimed ? ", which is never timed" : ""));
    } else if (timed.get_type() != sol::type::boolean) {
      issues.Report("timed", LuaField::Is(call, "timed", "true or false"));
    } else {
      cells[paramCell] = timed.as<bool>() ? 1 : 0;
      mark(EffectCell::kParam);
    }
  }

  if (known && Given(param) && !Given(ability)) {
    if (rawField)
      cell(EffectCell::kParam, read("param"));
    else if (abilityField)
      issues.Report("param", std::format("'param' of {} goes beside ability "
                                         "with type {}",
                                         call, EffectTypeText(type)));
    else if (paramField)
      issues.Report("param", std::format("'param' of {} is not read by type "
                                         "{}, which takes {}",
                                         call, EffectTypeText(type),
                                         paramField->name));
    else
      issues.Report("param",
                    std::format("'param' of {} is not read by type {}", call,
                                EffectTypeText(type)));
  }

  std::optional<u32> state;
  bool takesAttackKind = false;
  if (known) {
    const bool stateGiven =
        std::ranges::contains(definition.givenCells, paramCell);
    if (type == static_cast<u32>(EffectType::kBuffOrDebuff) && stateGiven)
      state = static_cast<u32>(cells[paramCell]);
    else if (type == static_cast<u32>(EffectType::kBuffOrDebuff) && update)
      state = static_cast<u32>(std::atoi(stockCells[paramCell].c_str()));
    takesAttackKind =
        state == static_cast<u32>(EffectState::kHPGainOnAttack) ||
        state == static_cast<u32>(EffectState::kMPGainOnAttack);
    if (misplaced(Given(attackKind), takesAttackKind))
      issues.Report("attack_kind",
                    std::format("'attack_kind' of {} goes with type {} and "
                                "state {} or {}, and with those only",
                                call, kEffectTypeSet.Constant("buff_or_debuff"),
                                kEffectStateSet.Constant("hp_gain_on_attack"),
                                kEffectStateSet.Constant("mp_gain_on_attack")));
    else if (Given(attackKind))
      cell(EffectCell::kAttackKind, read("attack_kind"));
  }

  const bool valueGiven = Given(fields.get<sol::object>("value"));
  const bool familyType =
      known && type == static_cast<u32>(EffectType::kInstantKOByFamily);
  if (known && type == static_cast<u32>(EffectType::kAbility) && valueGiven)
    issues.Report("value", std::format("'value' of {} does not go with type "
                                       "{}. The param of the ability fills "
                                       "the value",
                                       call, kEffectTypeSet.Constant("ability")));
  else if (familyType && valueGiven)
    issues.Report("value", std::format("'value' of {} does not go with type "
                                       "{}, which takes family",
                                       call, EffectTypeText(type)));
  else if (familyType)
    cell(EffectCell::kValue, read("family"));
  else
    cell(EffectCell::kValue, read("value"));
  if (takesAttackKind && Given(fields.get<sol::object>("duration")))
    issues.Report("duration",
                  std::format("'duration' of {} is not read by state {}, "
                              "which takes its duration from value",
                              call,
                              kEffectStateSet.Constant(
                                  kEffectStateSet.Label(*state))));
  else {
    cell(EffectCell::kDuration, read("duration"));
    if (known && !update && !Given(fields.get<sol::object>("duration"))) {
      if (type == static_cast<u32>(EffectType::kStatusAilment)) {
        issues.Report("duration",
                      std::format("{} needs duration with type {}. A duration "
                                  "of 0 makes the row a cure",
                                  call,
                                  kEffectTypeSet.Constant("status_ailment")));
      } else if (state) {
        const auto timed = std::ranges::find_if(
            kStateMap, [&](const FileEngine &pair) {
              return pair.file == *state &&
                     pair.engine < kFirstUntimedStateCode;
            });
        if (timed != kStateMap.end())
          issues.Report(
              "duration",
              std::format("{} needs duration with state {}. A duration of 0 "
                          "makes the row remove the state",
                          call,
                          kEffectStateSet.Constant(
                              kEffectStateSet.Label(*state))));
      }
    }
  }
  if (Given(fields.get<sol::object>("rate")))
    cell(EffectCell::kRate, read("rate"));
  else if (!update)
    cells[static_cast<u32>(EffectCell::kRate)] = static_cast<i32>(kEffectRateDefault);

  const auto modes = std::find_if(
      kEffectModeRanges.begin(), kEffectModeRanges.end(),
      [type](const EffectModeRange &range) {
        return static_cast<u32>(range.type) == type;
      });
  if (!known || !Given(fields.get<sol::object>("mode"))) {
    cell(EffectCell::kMode, read("mode"));
  } else if (std::ranges::contains(kEffectTypesWithoutMode,
                                   static_cast<EffectType>(type))) {
    issues.Report("mode", std::format("'mode' of {} is not read by type {}",
                                      call,
                                      kEffectTypeSet.Constant(
                                          kEffectTypeSet.Label(type))));
  } else {
    LuaField range = EffectField("mode");
    range.high =
        modes == kEffectModeRanges.end() ? kEffectModeMax : modes->high;
    if (const std::optional<FieldValue> mode =
            ReadField(issues, call, fields, range, false)) {
      if (std::optional<std::string> issue =
              range.CheckWhole(call, mode->number))
        issues.Report("mode", std::move(*issue));
      else
        cell(EffectCell::kMode, mode);
    }
  }

  if (Given(fields.get<sol::object>("attributes")))
    cell(EffectCell::kAttributes, read("attributes"));
  else if (hpOrMP && !update)
    cells[static_cast<u32>(EffectCell::kAttributes)] =
        static_cast<i32>(kAttributeEntries.front().value);

  if (Given(ability)) {
    std::optional<u32> code;
    if (ability.get_type() == sol::type::table)
      issues.Report("ability",
                    std::format("'ability' of {} is a member of {}, and "
                                "'param' goes beside it on the effect",
                                call, kAbilityCodeSet.Prefix()));
    else if (const std::optional<u32> member =
                 EnumValue(ability, kAbilityCodeSet))
      code = *member;
    else if (const std::optional<Int> v = AnyWhole(ability); v && *v > 0)
      code = static_cast<u32>(*v);
    else
      issues.Report("ability", std::format("'ability' of {} is a member of {}",
                                           call, kAbilityCodeSet.Prefix()));
    const auto mapped =
        code ? std::find_if(kAbilityFileParams.begin(),
                            kAbilityFileParams.end(),
                            [&code](const std::pair<u32, u32> &p) {
                              return p.second == *code;
                            })
             : kAbilityFileParams.end();
    if (code && mapped == kAbilityFileParams.end())
      issues.Report("ability", std::format("ability code {} cannot be "
                                           "written in an effect row",
                                           *code));
    if (mapped != kAbilityFileParams.end()) {
      cells[paramCell] = static_cast<i32>(mapped->first);
      mark(EffectCell::kParam);
      if (std::optional<AbilityParamRead> word =
              ParseAbilityParam(issues, call, *code, param, pending)) {
        if (*code == kAbilityCaution && EnumValue(param, kCautionSet))
          word->word -= 1;
        const u32 valueCell = AbilityValueCell(*code);
        cells[valueCell] = static_cast<i32>(word->word);
        mark(static_cast<EffectCell>(valueCell));
        if (word->effect)
          parse.inner.push_back({valueCell, std::move(*word->effect)});
      }
    }
  }
  if (definition.id)
    pending.push_back(*definition.id);
  return parse;
}

void AddEffectRow(lua_State *L, int index) {
  const sol::table fields(L, index);
  FieldErrors issues(L, true);
  std::vector<u32> pending;
  EffectParse parse = ParseEffect(issues, kEffectCall, fields, pending);
  const u32 id = CommitEffect(L, kEffectCall, parse);

  sol::table added = sol::state_view(L).create_table();
  added["id"] = Value(id);
  if (!parse.definition.row.key.empty())
    added["key"] = parse.definition.row.Text();
  PushAddedRow(L, added, 1);
}

constexpr std::array<std::string_view, 16> kEffectReadNames{
    "type",    "status",  "state", "ability", "param",
    "timed",   "flag",    "removes", "swap",  "removal",
    "row",     "counter", "class", "race",    "family",
    "attack_kind"};

struct EffectWords {
  u32 type = 0;
  u32 param = 0;
  i32 value = 0;
};

sol::object MemberOrNil(lua_State *L, const EnumSet &set,
                        std::optional<u32> value) {
  const EnumEntry *entry = value ? set.Holding(*value) : nullptr;
  return entry ? sol::make_object(L, EnumMember::Of(set, *entry)) : Nil(L);
}

sol::object EffectRead(lua_State *L, std::string_view name,
                       const EffectWords &row) {
  const std::optional<u32> file = FileTypeOf(row.type);
  if (!file)
    return Nil(L);
  if (name == "type")
    return MemberOrNil(L, kEffectTypeSet, file);
  if (name == "attack_kind") {
    const std::optional<u32> state = FileParamOf("state", row.param);
    if (*file != static_cast<u32>(EffectType::kBuffOrDebuff) ||
        (state != static_cast<u32>(EffectState::kHPGainOnAttack) &&
         state != static_cast<u32>(EffectState::kMPGainOnAttack)))
      return Nil(L);
    return MemberOrNil(L, kAttackKindSet,
                       FileParamOf(name, static_cast<u32>(row.value)));
  }
  const LuaField *field = ParamFieldOf(*file);
  if (!field || field->name != name)
    return Nil(L);
  if (name == "timed")
    return sol::make_object(L, row.param == 1);
  if (name == "family")
    return sol::make_object(L, static_cast<Int>(row.value));
  if (!field->set)
    return sol::make_object(L, static_cast<Int>(static_cast<i32>(row.param)));
  if (field->set == &kAbilityCodeSet) {
    const std::string keyword = Player::AbilityKeyword(row.param);
    if (keyword.empty())
      return Nil(L);
    return sol::make_object(
        L, EnumMember{std::string(kAbilityCodeSet.name), row.param, keyword});
  }
  return MemberOrNil(L, *field->set, FileParamOf(name, row.param));
}

size_t KeyCount(const sol::table &table) {
  size_t keys = 0;
  for (const auto &entry : table) {
    (void)entry;
    ++keys;
  }
  return keys;
}

std::optional<ScriptValue> ScriptValueOf(const sol::object &x,
                                         bool inList = false) {
  ScriptValue value;
  switch (x.get_type()) {
  case sol::type::number:
    if (const std::optional<i64> whole = AnyWhole(x)) {
      value.whole = *whole;
      return value;
    }
    value.type = ScriptValueType::kNumber;
    value.number = x.as<f64>();
    if (!std::isfinite(value.number))
      return std::nullopt;
    return value;
  case sol::type::string:
    if (inList)
      return std::nullopt;
    value.type = ScriptValueType::kText;
    value.text = x.as<std::string>();
    return value;
  case sol::type::userdata:
    if (!x.is<EnumMember>())
      return std::nullopt;
    value.type = ScriptValueType::kMember;
    value.set = x.as<EnumMember &>().set;
    value.text = x.as<EnumMember &>().name;
    return value;
  case sol::type::table: {
    const sol::table parts = x.as<sol::table>();
    if (inList || parts.size() == 0 || KeyCount(parts) != parts.size())
      return std::nullopt;
    value.type = ScriptValueType::kList;
    for (size_t p = 1; p <= parts.size(); ++p) {
      std::optional<ScriptValue> part =
          ScriptValueOf(parts.get<sol::object>(p), true);
      if (!part)
        return std::nullopt;
      value.list.push_back(std::move(*part));
    }
    return value;
  }
  default:
    return std::nullopt;
  }
}

std::vector<ScriptLine> ReadScriptLines(FieldErrors &issues,
                                        const sol::table &script,
                                        std::string_view name) {
  std::vector<ScriptLine> lines;
  for (size_t i = 1; i <= script.size(); ++i) {
    const sol::object item = script.get<sol::object>(i);
    if (item.get_type() != sol::type::table ||
        KeyCount(item.as<sol::table>()) != item.as<sol::table>().size()) {
      issues.Report("script",
                    std::format("line {} of '{}' of presentation is a list of "
                                "values",
                                i, name));
      continue;
    }
    const sol::table values = item.as<sol::table>();
    ScriptLine line;
    for (size_t v = 1; v <= values.size(); ++v) {
      const std::optional<ScriptValue> value =
          ScriptValueOf(values.get<sol::object>(v));
      if (!value)
        issues.Report("script",
                      std::format("value {} of line {} of '{}' of "
                                  "presentation is a number, text, an enum "
                                  "member or a list of numbers and enum "
                                  "members",
                                  v, i, name));
      line.push_back(value.value_or(ScriptValue{}));
    }
    lines.push_back(std::move(line));
  }
  return lines;
}

// A plain list of lines, or lists keyed by CHARA_ members.
MemberScripts ReadMemberScripts(FieldErrors &issues, const sol::table &script) {
  MemberScripts scripts;
  if (KeyCount(script) == script.size()) {
    scripts[kScriptEveryMember] = ReadScriptLines(issues, script, "script");
    return scripts;
  }
  for (const auto &[key, value] : script) {
    if (!key.is<EnumMember>() ||
        key.as<EnumMember &>().set != kCharaSet.name ||
        value.get_type() != sol::type::table ||
        KeyCount(value.as<sol::table>()) != value.as<sol::table>().size()) {
      issues.Report("script", "'script' of presentation is a member of " +
                                  kScriptLabelSet.Prefix() +
                                  ", a list of lines or a table of lists of "
                                  "lines keyed by " +
                                  kCharaSet.Prefix() + " members");
      return scripts;
    }
    const EnumMember &member = key.as<EnumMember &>();
    scripts[member.value] = ReadScriptLines(
        issues, value.as<sol::table>(),
        std::format("script[{}]", kCharaSet.Constant(member.name)));
  }
  return scripts;
}

sol::object ScriptValueObject(lua_State *L, const ScriptValue &value) {
  switch (value.type) {
  case ScriptValueType::kWhole:
    return sol::make_object(L, static_cast<Int>(value.whole));
  case ScriptValueType::kNumber:
    return sol::make_object(L, value.number);
  case ScriptValueType::kText:
    return sol::make_object(L, value.text);
  case ScriptValueType::kMember:
    for (const EnumSet *set : LuaMods::EnumSets())
      if (set->name == value.set)
        if (const EnumEntry *entry = set->Named(value.text))
          return sol::make_object(L, EnumMember::Of(*set, *entry));
    return Nil(L);
  case ScriptValueType::kList: {
    sol::table parts = sol::state_view(L).create_table(
        static_cast<int>(value.list.size()), 0);
    for (size_t i = 0; i < value.list.size(); ++i)
      parts[static_cast<Int>(i) + 1] = ScriptValueObject(L, value.list[i]);
    return sol::make_object(L, parts);
  }
  }
  return Nil(L);
}

sol::table ScriptLinesObject(lua_State *L,
                             const std::vector<ScriptLine> &lines) {
  sol::table out = sol::state_view(L).create_table(
      static_cast<int>(lines.size()), 0);
  for (size_t i = 0; i < lines.size(); ++i) {
    sol::table values = sol::state_view(L).create_table(
        static_cast<int>(lines[i].size()), 0);
    for (size_t v = 0; v < lines[i].size(); ++v)
      values[static_cast<Int>(v) + 1] = ScriptValueObject(L, lines[i][v]);
    out[static_cast<Int>(i) + 1] = values;
  }
  return out;
}

// Each key is the CHARA_ global value itself, to match script[CHARA_SHU].
sol::object MemberScriptsObject(lua_State *L, const MemberScripts &scripts) {
  if (const auto every = scripts.find(kScriptEveryMember);
      every != scripts.end())
    return sol::make_object(L, ScriptLinesObject(L, every->second));
  sol::state_view lua(L);
  sol::table out = lua.create_table();
  for (const auto &[slot, lines] : scripts) {
    const EnumEntry *chara = kCharaSet.Holding(slot);
    if (!chara)
      continue;
    sol::object key =
        lua.globals().raw_get<sol::object>(kCharaSet.Constant(chara->name));
    if (!key.is<EnumMember>())
      key = sol::make_object(L, EnumMember::Of(kCharaSet, *chara));
    out[key] = ScriptLinesObject(L, lines);
  }
  return sol::make_object(L, out);
}

SkillPresentation ParsePresentation(FieldErrors &issues,
                                    const sol::table &skill, bool update) {
  SkillPresentation presentation;
  if (!skill.get<sol::object>("presentation").is<sol::table>()) {
    issues.Report("presentation",
                  std::format("{} needs presentation, a table with script or "
                              "script_of",
                              kSkillCall));
    return presentation;
  }
  const std::optional<FieldValue> block = ReadField(
      issues, kSkillCall, skill, SkillField("presentation"), true);
  if (!block)
    return presentation;
  const sol::table &fields = block->table;
  const std::string outer = issues.Prefix();
  issues.SetPrefix(outer + "presentation.");
  const auto read = [&](std::string_view name, bool need) {
    std::optional<FieldValue> given = ReadField(
        issues, kSkillCall, fields, PresentationField(name), need);
    if (given)
      presentation.given.insert(std::string(name));
    return given;
  };

  const sol::object script = fields.get<sol::object>("script");
  const bool scriptOf = Given(fields.get<sol::object>("script_of"));
  if (script.get_type() == sol::type::table) {
    presentation.given.insert("script");
    presentation.lines = ReadMemberScripts(issues, script.as<sol::table>());
  } else if (const std::optional<FieldValue> given =
               read("script", !update && !scriptOf))
    presentation.script = given->text;
  if (const std::optional<FieldValue> given = read("script_of", false))
    presentation.scriptOf = static_cast<u32>(given->number);
  if (Given(script) && scriptOf)
    issues.Report("script_of", "'script' and 'script_of' of presentation "
                               "cannot go together");

  if (const std::optional<FieldValue> given = read("eff_id", false))
    presentation.effId = static_cast<u32>(given->number);
  if (const std::optional<FieldValue> given = read("charge_id", false))
    presentation.chargeId = static_cast<u32>(given->number);
  if (const std::optional<FieldValue> given = read("charge_sub", false))
    presentation.chargeSub = given->text;
  if (const std::optional<FieldValue> given = read("reflect_id", false))
    presentation.reflectId = static_cast<u32>(given->number);
  if (const std::optional<FieldValue> given = read("reflect_sub", false))
    presentation.reflectSub = given->text;

  const sol::object se = fields.get<sol::object>("se");
  if (Given(se) && se.get_type() != sol::type::table) {
    presentation.given.insert("se");
    issues.Report("se", "'se' of presentation is a list of cue names");
  } else if (const std::optional<FieldValue> given = read("se", false)) {
    for (const FieldValue &cue : given->items)
      presentation.cues.push_back(cue.text);
  }
  issues.SetPrefix(outer);
  return presentation;
}

void ParseEffects(FieldErrors &issues, std::string_view call,
                  const sol::object &effects, bool itemEffects,
                  std::vector<u32> &ids,
                  std::vector<std::pair<size_t, EffectParse>> &inlineEffects) {
  if (effects.get_type() != sol::type::table) {
    issues.Report("effects",
                  std::format("'effects' of {} is a list of effects", call));
    return;
  }
  const sol::table list = effects.as<sol::table>();
  const size_t count = list.size();
  const std::string outer = issues.Prefix();
  std::vector<u32> pending;
  for (size_t i = 1; i <= count; ++i) {
    issues.SetPrefix(std::format("{}effects.{}.", outer, i));
    std::optional<EffectRefParse> ref =
        ParseEffectRef(issues, call, list.get<sol::object>(static_cast<Int>(i)),
                       pending, itemEffects);
    issues.SetPrefix(outer);
    if (!ref) {
      issues.Report(std::format("effects.{}", i),
                    EffectRefMessage(call, "effects"));
      continue;
    }
    if (ref->defined)
      inlineEffects.emplace_back(ids.size(), std::move(*ref->defined));
    ids.push_back(ref->id);
  }
}

// A skill definition as read and not yet added. Entries of
// definition.effects at the positions of inlineEffects stand for the effects
// defined there, which are added first.
struct SkillParse {
  SkillDefinition definition;
  std::vector<std::pair<size_t, EffectParse>> inlineEffects;
};

SkillParse ParseSkill(FieldErrors &issues, const sol::table &fields) {
  CheckKeys(issues, kSkillCall, fields, GameTables::SkillFields());
  SkillParse parse;
  SkillDefinition &definition = parse.definition;

  const std::optional<u32> id = Index(fields.get<OptInt>("id"));
  const bool hasId = Given(fields.get<sol::object>("id"));
  const bool update = hasId && id && GameTables::Get().SkillIsStock(*id);
  if (hasId) {
    if (!update)
      issues.Report("id", std::format("'id' of {} is a stock skill to change, "
                                      "and {} is not one. A new skill takes "
                                      "key",
                                      kSkillCall,
                                      id ? std::to_string(*id)
                                         : std::string("that value")));
    else if (Given(fields.get<sol::object>("key")))
      issues.Report("id", "'id' and 'key' of db.skill:Add cannot go together");
    definition.id = id.value_or(0);
  } else if (const std::optional<ModRowKey> key = ReadKey(
                 issues, kSkillCall, fields, issues.State(), true)) {
    definition.row = *key;
  }

  const auto read = [&](std::string_view name, bool need) {
    std::optional<FieldValue> given =
        ReadField(issues, kSkillCall, fields, SkillField(name), need);
    if (given)
      definition.given.insert(std::string(name));
    return given;
  };
  const auto number = [&](std::string_view name, u32 &into) {
    if (const std::optional<FieldValue> given = read(name, false))
      into = static_cast<u32>(given->number);
  };

  if (const std::optional<FieldValue> given = read("name", !update))
    definition.name = given->text;
  if (const std::optional<FieldValue> given = read("description", false))
    definition.desc = given->text;

  number("command", definition.command);
  if (definition.given.contains("command") &&
      definition.command == static_cast<u32>(SkillCommand::kSpell))
    issues.Report("command",
                  "db.skill:Add: spell techniques are not supported yet");
  number("subtype", definition.subtype);
  if (definition.given.contains("subtype") && !update)
    issues.Report("subtype", "'subtype' of db.skill:Add goes with an update of "
                             "a stock skill, and a new skill takes it from "
                             "target_side");
  number("usable", definition.usable);
  number("target_side", definition.targetSide);
  number("target_shape", definition.targetShape);
  number("reach", definition.reach);
  number("mp", definition.mp);
  number("charge_time", definition.chargeTime);
  number("charge", definition.charge);
  number("charge_area", definition.chargeArea);
  number("area_mode", definition.areaMode);
  number("flags", definition.flags);

  const sol::object effects = fields.get<sol::object>("effects");
  if (Given(effects)) {
    definition.given.insert("effects");
    ParseEffects(issues, kSkillCall, effects, false, definition.effects,
                 parse.inlineEffects);
  }

  if (Given(fields.get<sol::object>("presentation")) || !update) {
    definition.presentation = ParsePresentation(issues, fields, update);
    definition.given.insert("presentation");
  }
  return parse;
}

void AddSkillRow(lua_State *L, int index) {
  const sol::table fields(L, index);
  FieldErrors issues(L, true);
  SkillParse parse = ParseSkill(issues, fields);
  SkillDefinition &definition = parse.definition;
  const bool keyed = !definition.row.key.empty();
  if (keyed) {
    definition.id =
        GameTables::Get().SessionNumber(ModTable::kSkill, definition.row);
    if (definition.id == 0) {
      Refuse(L, std::format("has no free number, {} mod skills are loaded",
                            kModSkillLast - kModSkillFirst + 1));
      lua_pushboolean(L, 0);
      return;
    }
  }
  for (auto &[position, effect] : parse.inlineEffects)
    definition.effects[position] = CommitEffect(L, kSkillCall, effect);

  if (const std::optional<std::string> refused =
          GameTables::Get().AddSkill(RowOwner(L), definition))
    Raise(L, std::format("{}: {}", kSkillCall, *refused));
  if (keyed)
    ModRowSwap::Get().Place(definition.row);

  sol::table added = sol::state_view(L).create_table();
  added["id"] = Value(definition.id);
  if (definition.given.contains("name"))
    added["name"] = definition.name;
  if (!keyed) {
    added.push(L);
    return;
  }
  added["key"] = definition.row.Text();
  PushAddedRow(L, added, kAddedSkill);
}

constexpr std::array<std::string_view, 6> kItemFixedFields{
    "engine_type", "subtype", "spell", "class_mask", "picture",
    "notebook_number"};

std::optional<std::filesystem::path> ModFilePath(lua_State *L,
                                                 std::string_view text) {
  const LuaModInfo *info = LuaMods::Get().InfoByFolder(LuaFolder(L));
  if (!info)
    return std::nullopt;
  std::u8string chars(text.begin(), text.end());
  std::replace(chars.begin(), chars.end(), u8'\\', u8'/');
  const std::filesystem::path relative =
      std::filesystem::path(chars).lexically_normal();
  if (relative.empty() || relative.has_root_name() ||
      relative.has_root_directory() || *relative.begin() == "..")
    return std::nullopt;
  return info->luaRoot.parent_path() / relative;
}

void AddItemRow(lua_State *L, int index) {
  const sol::table fields(L, index);
  FieldErrors issues(L, true);
  ItemDefinition definition;
  GameTables &tables = GameTables::Get();
  const bool update = Given(fields.get<sol::object>("id"));
  if (update) {
    if (Given(fields.get<sol::object>("key")))
      issues.Report("id", std::format("'id' and 'key' of {} cannot go "
                                      "together",
                                      kItemCall));
    for (const std::string_view name : kItemFixedFields)
      if (Given(fields.get<sol::object>(std::string(name))))
        issues.Report(name,
                      std::format("{} cannot change {}", kItemCall, name));
  }
  CheckKeys(issues, kItemCall, fields, GameTables::ItemFields());

  if (update) {
    if (const std::optional<FieldValue> id =
            ReadField(issues, kItemCall, fields, ItemField("id"), true))
      definition.id = static_cast<u32>(id->number);
    if (!tables.ItemIsStock(definition.id))
      issues.Report("id", std::format("'id' of {} is a stock item to change, "
                                      "and {} is not one. A new item takes "
                                      "key",
                                      kItemCall, definition.id));
  } else if (const std::optional<ModRowKey> key = ReadKey(
                 issues, kItemCall, fields, issues.State(), true)) {
    definition.row = *key;
  }

  const auto read = [&](std::string_view name, bool need) {
    std::optional<FieldValue> given =
        ReadField(issues, kItemCall, fields, ItemField(name), need);
    if (given)
      definition.given.insert(std::string(name));
    return given;
  };
  const auto text = [&](std::string_view name, std::string &into) {
    if (const std::optional<FieldValue> given = read(name, false))
      into = given->text;
  };
  const auto number = [&](std::string_view name, u32 &into) {
    if (const std::optional<FieldValue> given = read(name, false))
      into = static_cast<u32>(given->number);
  };
  if (const std::optional<FieldValue> given = read("name", !update))
    definition.name = given->text;
  text("record", definition.record);
  text("description", definition.desc);
  if (!update) {
    number("engine_type", definition.engineType);
    number("subtype", definition.subtype);
    number("spell", definition.spell);
    number("notebook_number", definition.notebookNumber);
    if (const std::optional<FieldValue> given = read("picture", false)) {
      definition.picture = given->text;
      const std::optional<std::filesystem::path> file =
          ModFilePath(L, given->text);
      if (!file)
        issues.Report("picture",
                      LuaField::Is(kItemCall, "picture",
                                   "the path of a .dds file inside the mod "
                                   "folder"));
      else
        definition.pictureFile = *file;
    }
  }
  number("usable", definition.usable);
  number("reach", definition.reach);
  number("target_shape", definition.targetShape);
  number("target_side", definition.targetSide);
  number("flags", definition.flags);
  number("price", definition.price);
  number("icon", definition.icon);
  number("category", definition.category);

  std::vector<std::pair<size_t, EffectParse>> inlineEffects;
  const sol::object effects = fields.get<sol::object>("effects");
  if (Given(effects)) {
    definition.given.insert("effects");
    ParseEffects(issues, kItemCall, effects, true, definition.effects,
                 inlineEffects);
  }

  ItemDefinition check = definition;
  for (auto it = inlineEffects.rbegin(); it != inlineEffects.rend(); ++it)
    check.effects.erase(check.effects.begin() +
                        static_cast<std::ptrdiff_t>(it->first));
  if (const std::optional<std::string> refused = tables.CheckItem(check))
    Raise(L, std::format("{} {}", kItemCall, *refused));
  for (auto &[position, effect] : inlineEffects)
    definition.effects[position] = CommitEffect(L, kItemCall, effect);
  if (const std::optional<std::string> refused =
          tables.AddItem(RowOwner(L), definition))
    Raise(L, std::format("{} {}", kItemCall, *refused));
  if (!update)
    ModRowSwap::Get().Place(definition.row);

  sol::table added = sol::state_view(L).create_table();
  if (definition.given.contains("name"))
    added["name"] = definition.name;
  if (update) {
    added["id"] = Value(definition.id);
    added.push(L);
    return;
  }
  added["key"] = definition.row.Text();
  PushAddedRow(L, added, kAddedItem);
}

constexpr std::string_view kEnemyZakoCall = "db.enemy_zako:Add";

const LuaField &EnemyField(std::string_view name) {
  return FieldNamed(GameTables::EnemyFields(), name);
}

// The drops or steals list of an enemy definition.
std::vector<EnemyReward> ReadRewards(FieldErrors &issues,
                                     std::string_view call,
                                     const sol::table &fields,
                                     std::string_view name) {
  lua_State *L = issues.State();
  std::vector<EnemyReward> rewards;
  const sol::table list = fields.get<sol::table>(std::string(name));
  const size_t count = list.size();
  for (size_t i = 1; i <= count; ++i) {
    const std::string at = std::format("{}.{}", name, i);
    const sol::object entry = list.get<sol::object>(static_cast<Int>(i));
    if (entry.get_type() != sol::type::table) {
      issues.Report(at, LuaField::Is(call, at, "an EnemyReward table"));
      continue;
    }
    const sol::table reward = entry.as<sol::table>();
    for (const auto &[key, value] : reward) {
      const std::string text = key.get_type() == sol::type::string
                                   ? key.as<std::string>()
                                   : std::string();
      if (text != "item" && text != "rate")
        issues.Report(at, LuaField::NotAFieldMessage(call, at + "." + text));
    }
    EnemyReward out;
    const sol::object item = reward.get<sol::object>("item");
    item.push(L);
    if (LuaAddedRowType(L, -1) == kAddedItem) {
      lua_pushliteral(L, "key");
      lua_rawget(L, -2);
      if (lua_type(L, -1) == LUA_TSTRING)
        out.added = ModRowKey::Parse(lua_tostring(L, -1));
      lua_pop(L, 1);
    }
    const std::optional<lua_Integer> id =
        out.added ? std::optional<lua_Integer>(0) : ItemIdAt(L, -1);
    lua_pop(L, 1);
    if (!id || *id < 0 || *id > kInt32Max)
      issues.Report(at + ".item",
                    LuaField::Is(call, at + ".item",
                                 "an ITEM_ member, a db.item row, what "
                                 "db.item:Add returned or an item id"));
    else
      out.item = static_cast<u32>(*id);
    const std::optional<i64> rate =
        Whole(reward.get<sol::object>("rate"), 0, kInt32Max);
    if (!rate)
      issues.Report(at + ".rate",
                    LuaField::Is(call, at + ".rate",
                                 "a weight, a whole number of 0 or more"));
    else
      out.rate = static_cast<u32>(*rate);
    rewards.push_back(std::move(out));
  }
  return rewards;
}

// The fields of an enemy definition beside key, id and base.
void ReadEnemyFields(FieldErrors &issues, std::string_view call,
                     const sol::table &fields, EnemyDefinition &definition) {
  const auto read = [&](std::string_view name) {
    std::optional<FieldValue> given =
        ReadField(issues, call, fields, EnemyField(name), false);
    if (given)
      definition.given.insert(std::string(name));
    return given;
  };
  if (const std::optional<FieldValue> given = read("name"))
    definition.name = given->text;
  for (const auto &[name, column] : kEnemyNumberColumns)
    if (const std::optional<FieldValue> given = read(name))
      definition.cells[column] = given->number;
  if (const std::optional<FieldValue> given = read("resistance")) {
    const std::span<const LuaField> resists =
        EnemyField("resistance").fields();
    for (u32 i = 0; i < kEnemyResistNames.size(); ++i) {
      if (kEnemyResistNames[i].empty())
        continue;
      if (const std::optional<FieldValue> resist = ReadField(
              issues, call, given->table,
              FieldNamed(resists, kEnemyResistNames[i]), false))
        definition.cells[static_cast<u32>(EnemyColumn::kResistFirst) + i] =
            resist->number;
    }
  }
  if (read("drops"))
    definition.drops = ReadRewards(issues, call, fields, "drops");
  if (read("steals"))
    definition.steals = ReadRewards(issues, call, fields, "steals");
  if (const std::optional<FieldValue> given = read("bestiary"))
    definition.bestiary = given->text;
}

constexpr std::string_view kEnemyBossCall = "db.enemy_boss:Add";

// The stock enemy an id field names: an ENEMY_ member, a row of the table or
// its id.
std::optional<u32> StockEnemyId(const sol::object &value, bool boss) {
  if (const std::optional<u32> member = EnumValue(value, kEnemySet))
    return member;
  return IdOf(value,
              boss ? ScriptManTask::EnemyBoss() : ScriptManTask::EnemyZako(),
              1, kInt32Max);
}

// db.enemy_zako:Add and db.enemy_boss:Add. With id they update a stock row,
// with key db.enemy_zako:Add adds a variant.
void AddEnemyRow(lua_State *L, int index, bool boss) {
  const std::string_view call = boss ? kEnemyBossCall : kEnemyZakoCall;
  const sol::table fields(L, index);
  FieldErrors issues(L, true);
  EnemyDefinition definition;
  definition.boss = boss;
  const bool update = boss || Given(fields.get<sol::object>("id"));
  for (const std::string_view name : kEnemyFixedFields)
    if (Given(fields.get<sol::object>(std::string(name))))
      issues.Report(name, std::format("{} cannot change {}", call, name));
  if (update) {
    if (Given(fields.get<sol::object>("key")))
      issues.Report("key", boss ? std::format("{} takes id, only {} adds a "
                                              "variant",
                                              call, kEnemyZakoCall)
                                : std::format("'id' and 'key' of {} cannot "
                                              "go together",
                                              call));
    for (const std::string_view name : {"base", "bestiary"})
      if (Given(fields.get<sol::object>(std::string(name))))
        issues.Report(name, std::format("{} cannot change {} of a stock "
                                        "enemy",
                                        call, name));
  }
  CheckKeys(issues, call, fields, GameTables::EnemyFields());
  if (update) {
    const sol::object id = fields.get<sol::object>("id");
    const std::optional<u32> stock = StockEnemyId(id, boss);
    if (!stock)
      issues.Report("id", LuaField::Is(call, "id",
                                       boss ? "a db.enemy_boss row or a boss "
                                              "id"
                                            : "a member of " +
                                                  kEnemySet.Prefix() +
                                                  ", a db.enemy_zako row or "
                                                  "a zako id"));
    else
      definition.id = *stock;
  } else {
    if (const std::optional<ModRowKey> key =
            ReadKey(issues, call, fields, issues.State(), true))
      definition.row = *key;
    if (const std::optional<FieldValue> base =
            ReadField(issues, call, fields, EnemyField("base"), true))
      definition.base = static_cast<u32>(base->number);
  }
  ReadEnemyFields(issues, call, fields, definition);

  GameTables &tables = GameTables::Get();
  if (const std::optional<std::string> refused = tables.CheckEnemy(definition))
    Raise(L, std::format("{} {}", call, *refused));
  if (const std::optional<std::string> refused =
          tables.AddEnemy(RowOwner(L), definition))
    Raise(L, std::format("{} {}", call, *refused));

  sol::table added = sol::state_view(L).create_table();
  if (update) {
    if (definition.given.contains("name"))
      added["name"] = definition.name;
    added["id"] = Value(definition.id);
    added.push(L);
    return;
  }
  ModRowSwap::Get().Place(definition.row);
  if (definition.given.contains("name"))
    added["name"] = definition.name;
  added["base"] = Value(definition.base);
  added["key"] = definition.row.Text();
  PushAddedRow(L, added, kAddedEnemy);
}

void AddEnemyZakoRow(lua_State *L, int index) { AddEnemyRow(L, index, false); }
void AddEnemyBossRow(lua_State *L, int index) { AddEnemyRow(L, index, true); }

// Registry key of the list a capture state's skill:Add appends to.
constexpr const char *kSkillCaptureKey = "reblue.skill_capture";

// skill:Add of a capture state. An effect defined inline stands in
// definition.effects as the id it defines, or as an id from the top of the
// range counted down by its position, so the checks see it as a pending row.
void CaptureSkillRow(lua_State *L, int index) {
  const sol::table fields(L, index);
  FieldErrors issues(L, false);
  SkillParse parse = ParseSkill(issues, fields);
  SkillDefinition &definition = parse.definition;
  if (!definition.row.key.empty()) {
    GameTables &tables = GameTables::Get();
    u32 number = kModSkillLast;
    if (const std::optional<u32> found =
            tables.FindSessionNumber(ModTable::kSkill, definition.row))
      number = *found;
    else
      while (number > kModSkillFirst &&
             tables.SessionRow(ModTable::kSkill, number))
        --number;
    definition.id = number;
  }

  SkillCapture capture;
  for (auto &[position, effect] : parse.inlineEffects) {
    if (position < definition.effects.size())
      definition.effects[position] = effect.definition.id.value_or(
          kEffectIdMax - static_cast<u32>(position));
    capture.inlineEffects.emplace_back(position,
                                       std::move(effect.definition));
  }
  capture.issues = issues.Issues();

  sol::table added = sol::state_view(L).create_table();
  added["id"] = Value(definition.id);
  if (definition.given.contains("name"))
    added["name"] = definition.name;
  capture.definition = std::move(definition);

  lua_getfield(L, LUA_REGISTRYINDEX, kSkillCaptureKey);
  auto *calls = static_cast<std::vector<SkillCapture> *>(lua_touserdata(L, -1));
  lua_pop(L, 1);
  if (calls)
    calls->push_back(std::move(capture));
  added.push(L);
}

// Every add of a capture state but skill:Add.
void RefuseCapturedRow(lua_State *L, int) {
  Raise(L, std::format("{} is not available in a dev panel skill file, which "
                       "makes one {} call and defines its effects inside it",
                       LuaFunction::Running(L).Call(), kSkillCall));
}

struct DamageInfo {
  const BattleDamage *record = nullptr;
  BattleDamage *writable = nullptr;
  std::shared_ptr<bool> alive;
  bool dealt = false;

  const BattleDamage *Live() const { return *alive ? record : nullptr; }
  BattleDamage *Writable() const { return *alive ? writable : nullptr; }
};

using DamageStage = std::optional<i32> BattleDamage::*;

sol::object CharaObject(lua_State *L, const Chara &c) {
  PushChara(L, c);
  return sol::stack::pop<sol::object>(L);
}

std::optional<double> StageNumber(const sol::object &value) {
  if (value.get_type() != sol::type::number)
    return std::nullopt;
  const double v = value.as<double>();
  if (std::isnan(v))
    return std::nullopt;
  return v;
}

sol::object StageOf(lua_State *L, const DamageInfo &d, DamageStage stage) {
  const BattleDamage *r = d.Live();
  if (!r || !(r->*stage))
    return Nil(L);
  return sol::make_object(L, static_cast<Int>(*(r->*stage)));
}

constexpr std::string_view kBeforeHit = "works inside OnPreDamageApplied";
constexpr std::string_view kComputed =
    "works on a value the engine has computed for this hit";
constexpr std::string_view kAfterHit = "works inside OnPostDamageApplied";

bool SetStage(const DamageInfo &d, lua_State *L, DamageStage stage,
              const sol::object &value, double low) {
  const std::optional<double> v = StageNumber(value);
  if (!v)
    Raise(L, LuaField::Is(LuaFunction::Running(L).Call(), "value",
                          "a number"));
  if (!d.Live())
    return false;
  BattleDamage *w = d.Writable();
  if (!w)
    return Refuse(L, kBeforeHit, false);
  if (!(w->*stage))
    return Refuse(L, kComputed, false);
  w->*stage = static_cast<i32>(std::clamp(std::floor(*v), low, kDamageMax));
  return true;
}

sol::object DamageEffect(lua_State *L, const DamageInfo &d) {
  const BattleDamage *r = d.Live();
  if (!r || !r->effect)
    return Nil(L);
  sol::table effect = sol::state_view(L).create_table();
  effect["id"] = Value(r->effect->id);
  effect["engine_type"] = Value(r->effect->type);
  effect["engine_param"] = Value(r->effect->param);
  for (const std::string_view name : kEffectReadNames)
    effect[name] = EffectRead(
        L, name, {r->effect->type, r->effect->param, r->effect->value});
  effect["mode"] = Value(r->effect->mode);
  effect["value"] = static_cast<Int>(r->effect->value);
  effect["rate"] = static_cast<Int>(r->effect->rate);
  effect["duration"] = static_cast<Int>(r->effect->duration);
  effect["attribute_mask"] = Value(r->elementMask);
  return sol::make_object(L, effect);
}

sol::object DamageAttributes(lua_State *L, const DamageInfo &d) {
  const BattleDamage *r = d.Live();
  if (!r)
    return Nil(L);
  sol::table attributes = sol::state_view(L).create_table();
  Int n = 0;
  for (u32 bit = 0; bit < kAttributeEntries.size(); ++bit)
    if (r->elementMask & (1u << bit))
      attributes[++n] = AttributeMember(bit);
  return sol::make_object(L, attributes);
}

sol::object DamageFlag(lua_State *L, const DamageInfo &d,
                       bool (*test)(const BattleDamage &)) {
  const BattleDamage *r = d.Live();
  return r ? sol::make_object(L, test(*r)) : Nil(L);
}

bool DamageValid(DamageInfo &d) { return d.Live() != nullptr; }

sol::object DamageOwner(DamageInfo &d, sol::this_state ts) {
  const BattleDamage *r = d.Live();
  return r ? CharaObject(ts.L, r->owner) : Nil(ts.L);
}

sol::object DamageTarget(DamageInfo &d, sol::this_state ts) {
  const BattleDamage *r = d.Live();
  return r ? CharaObject(ts.L, r->target) : Nil(ts.L);
}

sol::object DamageSkill(DamageInfo &d, sol::this_state ts) {
  const BattleDamage *r = d.Live();
  if (!r || !r->skill)
    return Nil(ts.L);
  MirrorRecord row = GameTables::SkillTable().Get(r->skill);
  return row ? sol::make_object(ts.L, std::move(row)) : Nil(ts.L);
}

sol::object DamageEffectOf(DamageInfo &d, sol::this_state ts) {
  return DamageEffect(ts.L, d);
}

sol::object DamagePhysical(DamageInfo &d, sol::this_state ts) {
  return DamageFlag(ts.L, d, [](const BattleDamage &r) {
    return r.kind == kDamageKindPhysical;
  });
}

sol::object DamageMagic(DamageInfo &d, sol::this_state ts) {
  return DamageFlag(ts.L, d, [](const BattleDamage &r) {
    return r.kind == kDamageKindMagic;
  });
}

sol::object DamageAttributeList(DamageInfo &d, sol::this_state ts) {
  return DamageAttributes(ts.L, d);
}

sol::object DamageAttributeMask(DamageInfo &d, sol::this_state ts) {
  const BattleDamage *r = d.Live();
  return r ? sol::make_object(ts.L, Value(r->elementMask)) : Nil(ts.L);
}

sol::object DamageCritical(DamageInfo &d, sol::this_state ts) {
  return DamageFlag(ts.L, d, [](const BattleDamage &r) {
    return r.criticalBonus.value_or(0) > 0;
  });
}

template <DamageStage Stage>
sol::object DamageGet(DamageInfo &d, sol::this_state ts) {
  return StageOf(ts.L, d, Stage);
}

template <DamageStage Stage, bool Signed>
bool DamageSet(DamageInfo &d, sol::this_state ts, sol::object value) {
  return SetStage(d, ts.L, Stage, value, Signed ? -kDamageMax : 0.0);
}

sol::object DamageGuard(DamageInfo &d, sol::this_state ts) {
  const BattleDamage *r = d.Live();
  return r && r->guard ? sol::make_object(ts.L, *r->guard) : Nil(ts.L);
}

bool DamageSetGuard(DamageInfo &d, sol::this_state ts, sol::object value) {
  const std::optional<double> v = StageNumber(value);
  if (!v)
    Raise(ts.L, LuaField::Is(LuaFunction::Running(ts.L).Call(), "value",
                             "a number"));
  if (!d.Live())
    return false;
  BattleDamage *w = d.Writable();
  if (!w)
    return Refuse(ts.L, kBeforeHit, false);
  if (!w->guard)
    return Refuse(ts.L, kComputed, false);
  w->guard = std::max(*v, 0.0);
  return true;
}

sol::object DamageAmount(DamageInfo &d, sol::this_state ts) {
  const BattleDamage *r = d.Live();
  if (!r)
    return Nil(ts.L);
  if (!d.dealt)
    return Refuse(ts.L, kAfterHit, Nil(ts.L));
  return sol::make_object(ts.L, Value(r->amount));
}

sol::object DamageAbsorbed(DamageInfo &d, sol::this_state ts) {
  const BattleDamage *r = d.Live();
  if (!r)
    return Nil(ts.L);
  if (!d.dealt)
    return Refuse(ts.L, kAfterHit, Nil(ts.L));
  return sol::make_object(ts.L, r->absorbed);
}

constexpr std::array<LuaField, 1> kDamageSetBaseArgs{{
    {.name = "value",
     .type = FieldType::kNumber,
     .required = true,
     .text = "The base damage, rounded down. A value below 0 sets 0."},
}};
constexpr std::array<LuaField, 1> kDamageSetDefenseArgs{{
    {.name = "value",
     .type = FieldType::kNumber,
     .required = true,
     .text = "The defense, rounded down."},
}};
constexpr std::array<LuaField, 1> kDamageSetPercentArgs{{
    {.name = "value",
     .type = FieldType::kNumber,
     .required = true,
     .text = "The percent, rounded down."},
}};
constexpr std::array<LuaField, 1> kDamageSetResistArgs{{
    {.name = "value",
     .type = FieldType::kNumber,
     .required = true,
     .text = "The resistance, rounded down."},
}};
constexpr std::array<LuaField, 1> kDamageSetCriticalArgs{{
    {.name = "value",
     .type = FieldType::kNumber,
     .required = true,
     .text = "The critical bonus, rounded down. A value below 0 sets 0."},
}};
constexpr std::array<LuaField, 1> kDamageSetGuardArgs{{
    {.name = "value",
     .type = FieldType::kNumber,
     .required = true,
     .text = "The guard factor. A value below 0 sets 0."},
}};

constexpr std::array<LuaReturn, 1> kDamageValidReturns{{
    {"boolean", "True while the hit is in progress."},
}};
constexpr std::array<LuaReturn, 1> kDamageOwnerReturns{{
    {"Chara?",
     "The character that deals the hit, or nil when the hit is over."},
}};
constexpr std::array<LuaReturn, 1> kDamageTargetReturns{{
    {"Chara?",
     "The character that takes the hit, or nil when the hit is over."},
}};
constexpr std::array<LuaReturn, 1> kDamageSkillReturns{{
    {"DBRow?",
     "The db.skill row of the skill, or nil for a hit with no skill or when "
     "the hit is over."},
}};
constexpr std::array<LuaReturn, 1> kDamageEffectReturns{{
    {"table?",
     "The effect, or nil for a hit with no effect or when the hit is over.",
     "HitEffect"},
}};
constexpr std::array<LuaField, 8> kHitEffectFields{{
    {.name = "id",
     .type = FieldType::kWhole,
     .low = 0,
     .high = UINT32_MAX,
     .text = "The effect id plus 1000."},
    {.name = "engine_type",
     .type = FieldType::kWhole,
     .low = 0,
     .high = UINT32_MAX,
     .text = "The effect type as the game numbers it. It can differ from the "
             "value of the EFFECT_TYPE_ member the row was written with."},
    {.name = "engine_param",
     .type = FieldType::kWhole,
     .low = 0,
     .high = UINT32_MAX,
     .text = "The effect param as the game numbers it. It can differ from the "
             "param the row was written with."},
    {.name = "mode",
     .type = FieldType::kWhole,
     .low = 0,
     .high = UINT32_MAX,
     .text = "The mode of the effect row."},
    {.name = "value",
     .type = FieldType::kWhole,
     .low = kInt32Min,
     .high = kInt32Max,
     .text = "The amount of the effect."},
    {.name = "rate",
     .type = FieldType::kWhole,
     .low = 0,
     .high = kEffectRateMax,
     .text = "The chance in percent that the effect applies."},
    {.name = "duration",
     .type = FieldType::kWhole,
     .low = kInt32Min,
     .high = kInt32Max,
     .text = "The duration in battle time, where 60 is about one turn."},
    {.name = "attribute_mask",
     .type = FieldType::kWhole,
     .low = 0,
     .high = UINT32_MAX,
     .text = "The attribute bits of the hit."},
}};
std::span<const LuaField> HitEffectFields() {
  static const std::vector<LuaField> fields = [] {
    std::vector<LuaField> out(kHitEffectFields.begin(), kHitEffectFields.end());
    const std::span<const LuaField> reads = EffectReadFields();
    out.insert(out.end(), reads.begin(), reads.end());
    return out;
  }();
  return fields;
}
constexpr std::array<LuaField, 7> kEffectInfoFields{{
    {.name = "value",
     .type = FieldType::kWhole,
     .low = kInt32Min,
     .high = kInt32Max,
     .required = true,
     .text = "The value of the row with its mode applied."},
    {.name = "duration",
     .type = FieldType::kWhole,
     .low = kInt32Min,
     .high = kInt32Max,
     .required = true,
     .text = "The duration of the effect row."},
    {.name = "rate",
     .type = FieldType::kWhole,
     .low = 0,
     .high = kEffectRateMax,
     .required = true,
     .text = "The chance in percent that the effect applies."},
    {.name = "source",
     .type = FieldType::kAny,
     .text = "The character that used the skill. nil for an item, a reactive "
             "row, a camp item or a passive.",
     .typeText = "Chara or nil",
     .luaType = "Chara?"},
    {.name = "skill",
     .type = FieldType::kAny,
     .text = "The skill that applies the effect, or nil.",
     .typeText = "db.skill row",
     .luaType = "DBRow?"},
    {.name = "item",
     .type = FieldType::kAny,
     .text = "The item that applies the effect, or nil.",
     .typeText = "db.item row",
     .luaType = "DBRow?"},
    {.name = "in_battle",
     .type = FieldType::kAny,
     .required = true,
     .text = "True during a battle, false in the camp.",
     .typeText = "boolean",
     .luaType = "boolean"},
}};
std::span<const LuaField> EffectInfoFields() { return kEffectInfoFields; }
constexpr std::array<LuaReturn, 1> kDamageFlagReturns{{
    {"boolean?", "The result, or nil when the hit is over."},
}};
constexpr std::array<LuaReturn, 1> kDamageAttributesReturns{{
    {"table?",
     "A list of ATTRIBUTE_ members, or nil when the hit is over."},
}};
constexpr std::array<LuaReturn, 1> kDamageMaskReturns{{
    {"number?", "The attribute bits, or nil when the hit is over."},
}};
constexpr std::array<LuaReturn, 1> kDamageStageReturns{{
    {"number?",
     "The value, or nil when the game has not computed it for this hit or "
     "the hit is over."},
}};
constexpr std::array<LuaReturn, 1> kDamageGuardReturns{{
    {"number?",
     "The guard factor, or nil when the game has not computed it for this "
     "hit or the hit is over."},
}};
constexpr std::array<LuaReturn, 2> kDamageSetReturns{{
    {"boolean",
     "True when the value was set. False when the hit is over."},
    {"string?",
     "The reason after the hit or for a value the engine has not computed, "
     "'DamageInfo:<method> works inside OnPreDamageApplied' or "
     "'DamageInfo:<method> works on a value the engine has computed for this "
     "hit'."},
}};
constexpr std::array<LuaReturn, 2> kDamageGuardSetReturns{{
    {"boolean",
     "True when the value was set. False when the hit is over."},
    {"string?",
     "The reason after the hit or for a value the engine has not computed, "
     "'DamageInfo:SetGuard works inside OnPreDamageApplied' or "
     "'DamageInfo:SetGuard works on a value the engine has computed for this "
     "hit'."},
}};
constexpr std::array<LuaReturn, 2> kDamageAmountReturns{{
    {"number?", "The damage dealt, or nil once the hit is over."},
    {"string?",
     "The reason inside OnPreDamageApplied, 'DamageInfo:GetAmount works inside "
     "OnPostDamageApplied'."},
}};
constexpr std::array<LuaReturn, 2> kDamageAbsorbedReturns{{
    {"boolean?",
     "True when the target absorbed the hit, or nil once the hit is over."},
    {"string?",
     "The reason inside OnPreDamageApplied, 'DamageInfo:IsAbsorbed works "
     "inside OnPostDamageApplied'."},
}};

constexpr std::array<LuaFunction, 24> kDamageMethods{{
    {.kind = LuaKind::kMethod,
     .owner = "DamageInfo",
     .name = "IsValid",
     .call = &LuaBody<&DamageValid>,
     .returns = kDamageValidReturns,
     .text = "Reports whether the hit is in progress. The handle is valid "
             "only while the function that received it runs."},
    {.kind = LuaKind::kMethod,
     .owner = "DamageInfo",
     .name = "GetOwner",
     .call = &LuaBody<&DamageOwner>,
     .returns = kDamageOwnerReturns,
     .text = "Returns the character that deals the hit."},
    {.kind = LuaKind::kMethod,
     .owner = "DamageInfo",
     .name = "GetTarget",
     .call = &LuaBody<&DamageTarget>,
     .returns = kDamageTargetReturns,
     .text = "Returns the character that takes the hit."},
    {.kind = LuaKind::kMethod,
     .owner = "DamageInfo",
     .name = "GetSkill",
     .call = &LuaBody<&DamageSkill>,
     .returns = kDamageSkillReturns,
     .text = "Returns the skill that causes the hit."},
    {.kind = LuaKind::kMethod,
     .owner = "DamageInfo",
     .name = "GetEffect",
     .call = &LuaBody<&DamageEffectOf>,
     .returns = kDamageEffectReturns,
     .text = "Returns the effect the hit applies."},
    {.kind = LuaKind::kMethod,
     .owner = "DamageInfo",
     .name = "IsPhysical",
     .call = &LuaBody<&DamagePhysical>,
     .returns = kDamageFlagReturns,
     .text = "Reports whether the hit is physical."},
    {.kind = LuaKind::kMethod,
     .owner = "DamageInfo",
     .name = "IsMagic",
     .call = &LuaBody<&DamageMagic>,
     .returns = kDamageFlagReturns,
     .text = "Reports whether the hit is magic."},
    {.kind = LuaKind::kMethod,
     .owner = "DamageInfo",
     .name = "GetAttributes",
     .call = &LuaBody<&DamageAttributeList>,
     .returns = kDamageAttributesReturns,
     .text = "Returns the attributes of the hit."},
    {.kind = LuaKind::kMethod,
     .owner = "DamageInfo",
     .name = "GetAttributeMask",
     .call = &LuaBody<&DamageAttributeMask>,
     .returns = kDamageMaskReturns,
     .text = "Returns the attributes of the hit as bits."},
    {.kind = LuaKind::kMethod,
     .owner = "DamageInfo",
     .name = "IsCritical",
     .call = &LuaBody<&DamageCritical>,
     .returns = kDamageFlagReturns,
     .text = "Reports whether the hit is a critical hit."},
    {.kind = LuaKind::kMethod,
     .owner = "DamageInfo",
     .name = "GetBase",
     .call = &LuaBody<&DamageGet<&BattleDamage::base>>,
     .returns = kDamageStageReturns,
     .text = "Returns the base damage of the damage formula."},
    {.kind = LuaKind::kMethod,
     .owner = "DamageInfo",
     .name = "SetBase",
     .args = kDamageSetBaseArgs,
     .call = &LuaBody<&DamageSet<&BattleDamage::base, false>>,
     .returns = kDamageSetReturns,
     .text = "Sets the base damage of the damage formula."},
    {.kind = LuaKind::kMethod,
     .owner = "DamageInfo",
     .name = "GetDefense",
     .call = &LuaBody<&DamageGet<&BattleDamage::defense>>,
     .returns = kDamageStageReturns,
     .text = "Returns the defense of the damage formula."},
    {.kind = LuaKind::kMethod,
     .owner = "DamageInfo",
     .name = "SetDefense",
     .args = kDamageSetDefenseArgs,
     .call = &LuaBody<&DamageSet<&BattleDamage::defense, true>>,
     .returns = kDamageSetReturns,
     .text = "Sets the defense of the damage formula."},
    {.kind = LuaKind::kMethod,
     .owner = "DamageInfo",
     .name = "GetPercent",
     .call = &LuaBody<&DamageGet<&BattleDamage::percent>>,
     .returns = kDamageStageReturns,
     .text = "Returns the percent of the damage formula."},
    {.kind = LuaKind::kMethod,
     .owner = "DamageInfo",
     .name = "SetPercent",
     .args = kDamageSetPercentArgs,
     .call = &LuaBody<&DamageSet<&BattleDamage::percent, true>>,
     .returns = kDamageSetReturns,
     .text = "Sets the percent of the damage formula."},
    {.kind = LuaKind::kMethod,
     .owner = "DamageInfo",
     .name = "GetResistance",
     .call = &LuaBody<&DamageGet<&BattleDamage::resist>>,
     .returns = kDamageStageReturns,
     .text = "Returns the resistance of the damage formula."},
    {.kind = LuaKind::kMethod,
     .owner = "DamageInfo",
     .name = "SetResistance",
     .args = kDamageSetResistArgs,
     .call = &LuaBody<&DamageSet<&BattleDamage::resist, true>>,
     .returns = kDamageSetReturns,
     .text = "Sets the resistance of the damage formula."},
    {.kind = LuaKind::kMethod,
     .owner = "DamageInfo",
     .name = "GetCriticalBonus",
     .call = &LuaBody<&DamageGet<&BattleDamage::criticalBonus>>,
     .returns = kDamageStageReturns,
     .text = "Returns the critical bonus of the damage formula."},
    {.kind = LuaKind::kMethod,
     .owner = "DamageInfo",
     .name = "SetCriticalBonus",
     .args = kDamageSetCriticalArgs,
     .call = &LuaBody<&DamageSet<&BattleDamage::criticalBonus, false>>,
     .returns = kDamageSetReturns,
     .text = "Sets the critical bonus of the damage formula."},
    {.kind = LuaKind::kMethod,
     .owner = "DamageInfo",
     .name = "GetGuard",
     .call = &LuaBody<&DamageGuard>,
     .returns = kDamageGuardReturns,
     .text = "Returns the guard factor of the damage formula."},
    {.kind = LuaKind::kMethod,
     .owner = "DamageInfo",
     .name = "SetGuard",
     .args = kDamageSetGuardArgs,
     .call = &LuaBody<&DamageSetGuard>,
     .returns = kDamageGuardSetReturns,
     .text = "Sets the guard factor of the damage formula."},
    {.kind = LuaKind::kMethod,
     .owner = "DamageInfo",
     .name = "GetAmount",
     .call = &LuaBody<&DamageAmount>,
     .returns = kDamageAmountReturns,
     .text = "Returns the damage the hit dealt."},
    {.kind = LuaKind::kMethod,
     .owner = "DamageInfo",
     .name = "IsAbsorbed",
     .call = &LuaBody<&DamageAbsorbed>,
     .returns = kDamageAbsorbedReturns,
     .text = "Reports whether the target absorbed the hit."},
}};

void BindDamageInfo(sol::state_view lua) {
  sol::usertype<DamageInfo> info =
      lua.new_usertype<DamageInfo>("DamageInfo", sol::no_constructor);
  BindMethods(info, kDamageMethods);
}

i32 PushDamage(lua_State *L, const DamageInfo &info) {
  PushChara(L, info.record->target);
  sol::stack::push(L, info);
  return 2;
}

// Registers fn as a handler of event, so it is dropped with the mod, but calls
// it only for a hit whose owner has the ability in effect.
void AttachAbilityHandler(lua_State *L, const char *event,
                          const sol::object &fn, const AbilityPair &pair) {
  sol::state_view lua(L);
  const sol::main_protected_function handler =
      fn.as<sol::main_protected_function>();
  sol::table holder = lua.create_table();
  holder.set_function("wrapper", [handler, pair](sol::this_state ts,
                                                 sol::object target,
                                                 sol::object dmg) {
    if (!dmg.is<DamageInfo>())
      return;
    const BattleDamage *record = dmg.as<DamageInfo &>().Live();
    if (!record || !record->owner)
      return;
    const Chara owner = record->owner;
    const std::vector<Chara::EffectEntry> effects = owner.PassiveEffects();
    const bool held = std::any_of(
        effects.begin(), effects.end(), [&pair](const Chara::EffectEntry &x) {
          return x.type == pair.code && x.value == pair.param;
        });
    if (!held)
      return;
    sol::protected_function_result result = handler(target, dmg);
    if (!result.valid()) {
      const sol::error error = result;
      Raise(ts.L, error.what());
    }
  });

  holder.get<sol::object>("wrapper").push(L);
  LuaMod::AddInternalHandler(L, event);
}

// An ability definition as read and not yet added. An effect its param names
// by definition is in effect, and its id becomes the param once added.
struct AbilityParse {
  AbilityDefinition definition;
  std::optional<EffectParse> effect;
  sol::object onDamage;
  sol::object onDealt;
};

AbilityParse ParseAbility(FieldErrors &issues, lua_State *L,
                          const sol::table &fields) {
  CheckKeys(issues, kAbilityCall, fields, Player::AbilityFields());
  AbilityParse parse;
  AbilityDefinition &definition = parse.definition;
  const auto read = [&](std::string_view name) {
    return ReadField(issues, kAbilityCall, fields, AbilityField(name),
                     false);
  };

  const sol::object cls = fields.get<sol::object>("class");
  std::optional<u32> classId;
  if (cls.is<MirrorRecord>()) {
    const MirrorRecord &row = cls.as<MirrorRecord &>();
    if (row.Collection() == &Player::ClassTable() && row)
      classId = row.Id();
  } else if (const std::optional<u32> member = EnumValue(cls, kClassSet)) {
    classId = *member;
  } else if (cls.get_type() == sol::type::number) {
    classId = Index(cls.as<OptInt>());
  }
  if (cls.get_type() == sol::type::string)
    issues.Report("class", "'class' of db.ability:Add is a member of " +
                               kClassSet.Prefix() +
                               ", and a class name is not accepted");
  else if (!classId)
    issues.Report("class", "db.ability:Add needs class, a member of " +
                               kClassSet.Prefix() +
                               ", a db.class row or a class id");
  definition.classId = classId.value_or(0);

  if (const std::optional<ModRowKey> key =
          ReadKey(issues, kAbilityCall, fields, L, true))
    definition.row = *key;

  const std::optional<u32> rank = Index(fields.get<OptInt>("rank"));
  if (!rank)
    issues.Report("rank", "db.ability:Add needs rank, a whole number");
  definition.rank = rank.value_or(0);

  const sol::object name = fields.get<sol::object>("name");
  if (name.get_type() != sol::type::string)
    issues.Report("name", "db.ability:Add needs name, the text the "
                          "Skill screen shows");
  else
    definition.name = name.as<std::string>();

  if (const std::optional<FieldValue> desc = read("description"))
    definition.desc = desc->text;

  read("on_damage");
  read("on_damage_dealt");
  parse.onDamage = fields.get<sol::object>("on_damage");
  parse.onDealt = fields.get<sol::object>("on_damage_dealt");
  const bool handlers = Given(parse.onDamage) || Given(parse.onDealt);

  const sol::object code = fields.get<sol::object>("ability");
  const sol::object param = fields.get<sol::object>("param");
  const auto noAbility = [&] {
    issues.Report("ability", "db.ability:Add needs ability, a member of " +
                                 kAbilityCodeSet.Prefix() + " or its number");
  };
  if (Given(code)) {
    std::optional<u32> known;
    if (const std::optional<u32> member = EnumValue(code, kAbilityCodeSet))
      known = *member;
    else if (const std::optional<Int> number = AnyWhole(code);
             number && *number > 0 && *number <= kWordMax)
      known = static_cast<u32>(*number);
    else
      noAbility();
    if (known) {
      definition.code = *known;
      std::vector<u32> pending;
      if (std::optional<AbilityParamRead> word = ParseAbilityParam(
              issues, kAbilityCall, *known, param, pending)) {
        definition.param = word->word;
        parse.effect = std::move(word->effect);
      }
    }
  } else if (handlers) {
    if (Given(param))
      issues.Report("param",
                    "'param' of db.ability:Add needs an ability");
    definition.code = Player::AbilityCode(kInertAbilityCode);
    if (definition.code == 0)
      issues.Report("ability", "db.ability:Add: the ability table has "
                               "no GOLD_GATHER");
    else
      definition.param = Player::FreeParam(RowOwner(L), definition.classId,
                                            definition.rank, definition.code);
  } else {
    noAbility();
  }
  return parse;
}

void AddAbilityRow(lua_State *L, int index) {
  const sol::table fields(L, index);
  FieldErrors issues(L, true);
  AbilityParse parse = ParseAbility(issues, L, fields);
  AbilityDefinition &definition = parse.definition;
  definition.order = LuaMods::ListPosition(LuaFolder(L));
  if (parse.effect)
    definition.param = CommitEffect(L, kAbilityCall, *parse.effect);

  if (const std::optional<AbilityRefusal> refusal =
          Player::AddAbility(RowOwner(L), definition)) {
    if (refusal->rankHeld) {
      Refuse(L, refusal->message);
      lua_pushboolean(L, 0);
      return;
    }
    Raise(L, "db.ability:Add: " + refusal->message);
  }
  ModRowSwap::Get().Place(definition.row);

  const AbilityPair pair{definition.code, definition.param};
  if (Given(parse.onDamage))
    AttachAbilityHandler(L, kLuaPreDamageAppliedEvent,parse.onDamage, pair);
  if (Given(parse.onDealt))
    AttachAbilityHandler(L, kLuaPostDamageAppliedEvent,parse.onDealt, pair);

  sol::table added = sol::state_view(L).create_table();
  added["key"] = definition.row.Text();
  added["class"] = Value(definition.classId);
  added["rank"] = Value(definition.rank);
  added["name"] = definition.name;
  added["description"] = definition.desc;
  added["ability"] = Player::AbilityKeyword(definition.code);
  added["ability_id"] = Value(definition.code);
  added["param"] = Value(definition.param);
  PushAddedRow(L, added, 2);
}

std::span<const MirrorCollection *const> DBCollections() {
  static const std::array<const MirrorCollection *, 11> collections{
      &GameTables::ItemTable(),      &GameTables::SkillTable(),
      &GameTables::EffectTable(),
      &GameTables::IdChrTable(),     &GameTables::IdChrModel(),
      &GameTables::NamelistChr(),    &GameTables::BGMTable(),
      &ScriptManTask::EnemyZako(),   &ScriptManTask::EnemyBoss(),
      &Player::ClassTable(),         &Player::AbilityTable(),
  };
  return collections;
}

void BindDB(sol::state_view state) {
  LuaDB::Bind(state.lua_state(), DBCollections(), LuaDB::Mode::kRun);
}

OptTable MapInfo(sol::this_state ts) {
  const Script script = LuaMods::Get().MapScript();
  if (!script)
    return Refuse(ts.L, kLuaNeedsMap, OptTable{});
  sol::table t = MapTable(sol::state_view(ts.L), script);
  t["display_name"] = script.DisplayName();
  return t;
}

EnumMember GameMode() { return GameModeMember(Game::Get().Mode()); }

bool GameLoading() { return Game::Get().IsLoading(); }

constexpr std::string_view kNoLocals =
    "works on a map whose scene has local variables";

OptInt GameScriptFlag(sol::this_state ts, OptInt id) {
  const ScriptVars vars = Game::Get().ScriptManTask().Vars();
  if (!vars)
    return Refuse(ts.L, kLuaNeedsSave, OptInt{});
  const std::optional<u32> at = Index(id);
  if (!at || *at > ScriptVars::kFlagMax)
    return std::nullopt;
  return Value(vars.Flag(*at));
}

OptInt GameScriptVar(sol::this_state ts, OptInt i) {
  const ScriptVars vars = Game::Get().ScriptManTask().Vars();
  if (!vars)
    return Refuse(ts.L, kLuaNeedsSave, OptInt{});
  const std::optional<u32> at = Index(i);
  if (!at || *at < kFirstGlobalVar ||
      *at - kFirstGlobalVar >= ScriptVars::kGlobalCount)
    return std::nullopt;
  return Value(vars.Global(*at - kFirstGlobalVar));
}

OptInt GameScriptLocalVar(sol::this_state ts, OptInt i) {
  const Script script = LuaMods::Get().MapScript();
  if (!script)
    return Refuse(ts.L, kLuaNeedsMap, OptInt{});
  const std::optional<u32> at = Index(i);
  if (!at)
    return std::nullopt;
  if (const std::optional<u32> v = script.LocalVar(*at))
    return Value(*v);
  return Refuse(ts.L, kNoLocals, OptInt{});
}

OptTable GamePlayRecord(sol::this_state ts) {
  const PlayRecord record = Game::Get().PlayRecord();
  if (!record)
    return Refuse(ts.L, kLuaNeedsSave, OptTable{});
  sol::table t = sol::state_view(ts.L).create_table();
  t["battles_won"] = Value(record.BattlesWon());
  t["escapes"] = Value(record.Escapes());
  t["surround_wins"] = Value(record.SurroundWins());
  t["play_time"] = Value(record.PlayTime());
  return t;
}

OptInt GameChapter(sol::this_state ts) {
  const ScriptManTask task = Game::Get().ScriptManTask();
  if (!task)
    return Refuse(ts.L, kLuaNeedsSave, OptInt{});
  return Value(task.Chapter());
}

OptInt GameDisc(sol::this_state ts) {
  const ScriptManTask task = Game::Get().ScriptManTask();
  if (!task)
    return Refuse(ts.L, kLuaNeedsSave, OptInt{});
  return Value(task.Disc());
}

constexpr std::string_view kSaveInfoWindow =
    "works from OnSaveLoaded until OnPreSaveUnloaded";

sol::object GameSaveInfo(sol::this_state ts) {
  if (!LuaMods::Get().Session())
    return Refuse(ts.L, kSaveInfoWindow, Nil(ts.L));
  PushSaveInfo(ts.L);
  return sol::stack::pop<sol::object>(ts.L);
}

bool GameSetScriptFlag(sol::this_state ts, OptInt id, OptInt value) {
  ScriptVars vars = Game::Get().ScriptManTask().Vars();
  if (!vars)
    return Refuse(ts.L, kLuaNeedsSave, false);
  const std::optional<u32> at = Index(id);
  const std::optional<u32> word = Word(value);
  return at && word && vars.SetFlag(*at, *word);
}

bool GameSetScriptVar(sol::this_state ts, OptInt i, OptInt value) {
  ScriptVars vars = Game::Get().ScriptManTask().Vars();
  if (!vars)
    return Refuse(ts.L, kLuaNeedsSave, false);
  const std::optional<u32> at = Index(i);
  const std::optional<u32> word = Word(value);
  return at && word && *at >= kFirstGlobalVar &&
         vars.SetGlobal(*at - kFirstGlobalVar, *word);
}

bool GameLocationTaken(sol::this_state ts, sol::table location) {
  const ScriptVars vars = Game::Get().ScriptManTask().Vars();
  if (!vars)
    return Refuse(ts.L, kLuaNeedsSave, false);
  const std::optional<u32> var = Index(location.get<OptInt>("var"));
  const std::optional<u32> value = Index(location.get<OptInt>("value"));
  if (var && value && *var >= kFirstGlobalVar)
    return vars.Global(*var - kFirstGlobalVar) >= *value;
  if (const std::optional<u32> flag = Index(location.get<OptInt>("flag")))
    return vars.Flag(*flag) != 0;
  return false;
}

bool GameSetLocationTaken(sol::this_state ts, sol::table location,
                          sol::object taken) {
  if (taken.get_type() != sol::type::boolean)
    Raise(ts.L,
          LuaField::Is("game.SetLocationTaken", "taken", "a boolean"));
  ScriptVars vars = Game::Get().ScriptManTask().Vars();
  if (!vars)
    return Refuse(ts.L, kLuaNeedsSave, false);
  const bool on = taken.as<bool>();
  const std::optional<u32> source =
      EnumValue(location.get<sol::object>("source"), kItemSourceSet);
  if (source == static_cast<u32>(ItemSource::kChest)) {
    const std::optional<u32> var = Index(location.get<OptInt>("var"));
    const std::optional<u32> value = Index(location.get<OptInt>("value"));
    return var && value && *var >= kFirstGlobalVar &&
           vars.SetGlobal(*var - kFirstGlobalVar, on ? *value : 0);
  }
  if (source == static_cast<u32>(ItemSource::kSearchPoint)) {
    const std::optional<u32> flag = Index(location.get<OptInt>("flag"));
    return flag && vars.SetFlag(*flag, on ? 1 : 0);
  }
  return Refuse(ts.L, "works on a chest or a search point", false);
}

bool GameSetScriptLocalVar(sol::this_state ts, OptInt i, OptInt value) {
  Script script = LuaMods::Get().MapScript();
  if (!script)
    return Refuse(ts.L, kLuaNeedsMap, false);
  const std::optional<u32> at = Index(i);
  const std::optional<u32> word = Word(value);
  if (!at || !word)
    return false;
  if (!script.SetLocalVar(*at, *word))
    return Refuse(ts.L, kNoLocals, false);
  return true;
}

constexpr LuaField kScriptFlagArg{
    .name = "id",
    .low = 0,
    .high = ScriptVars::kFlagMax,
    .required = true,
    .text = "The flag number. 0 to 9599."};
constexpr LuaField kScriptVarArg{
    .name = "index",
    .low = kFirstGlobalVar,
    .high = kFirstGlobalVar + ScriptVars::kGlobalCount - 1,
    .required = true,
    .text = "The variable number. 256 to 4351."};
constexpr LuaField kScriptLocalVarArg{
    .name = "index",
    .low = 0,
    .high = Script::kLocalVarCount - 1,
    .required = true,
    .text = "The index of the local variable of the scene. 0 to 255."};
constexpr LuaField kWordArg{
    .name = "value",
    .low = kWordMin,
    .high = kWordMax,
    .required = true,
    .text = "The value to write. -2147483648 to 4294967295."};

constexpr std::array<LuaField, 1> kGameLocationTakenArgs{{
    {.name = "location",
     .type = FieldType::kBlock,
     .required = true,
     .text = "The pickup point.",
     .table = "ItemLocation"},
}};
constexpr std::array<LuaField, 2> kGameSetLocationTakenArgs{{
    {.name = "location",
     .type = FieldType::kBlock,
     .required = true,
     .text = "The chest or search point.",
     .table = "ItemLocation"},
    {.name = "taken",
     .type = FieldType::kAny,
     .required = true,
     .text = "True marks the point taken, false marks it not taken.",
     .typeText = "boolean",
     .luaType = "boolean"},
}};

constexpr std::array<LuaReturn, 2> kGameLocationTakenReturns{{
    {"boolean", "True when the point is taken."},
    {"string?",
     "The reason when no save is in play, 'game.IsLocationTaken works while "
     "a save is in play'."},
}};
constexpr std::array<LuaReturn, 2> kGameSetLocationTakenReturns{{
    {"boolean", "True when the state was written."},
    {"string?",
     "The reason when it was not, 'game.SetLocationTaken works on a chest or "
     "a search point' for another source, or 'game.SetLocationTaken works "
     "while a save is in play'."},
}};

constexpr std::array<LuaField, 1> kGameScriptFlagArgs{kScriptFlagArg};
constexpr std::array<LuaField, 1> kGameScriptVarArgs{kScriptVarArg};
constexpr std::array<LuaField, 1> kGameScriptLocalVarArgs{kScriptLocalVarArg};
constexpr std::array<LuaField, 2> kGameSetScriptFlagArgs{kScriptFlagArg,
                                                         kWordArg};
constexpr std::array<LuaField, 2> kGameSetScriptVarArgs{kScriptVarArg,
                                                        kWordArg};
constexpr std::array<LuaField, 2> kGameSetScriptLocalVarArgs{
    kScriptLocalVarArg, kWordArg};

constexpr std::array<LuaReturn, 1> kGameModeReturns{{
    {"GAME_MODE", "The mode the game is in."},
}};
constexpr std::array<LuaReturn, 1> kGameLoadingReturns{{
    {"boolean", "True while the game is loading."},
}};
constexpr std::array<LuaReturn, 2> kGameScriptFlagReturns{{
    {"number?",
     "The flag value."},
    {"string?",
     "The reason when no save is in play, 'game.GetScriptFlag works while "
     "a save is in play'."},
}};
constexpr std::array<LuaReturn, 2> kGameScriptVarReturns{{
    {"number?",
     "The variable value."},
    {"string?",
     "The reason when no save is in play, 'game.GetScriptVar works while "
     "a save is in play'."},
}};
constexpr std::array<LuaReturn, 2> kGameScriptLocalVarReturns{{
    {"number?",
     "The variable value."},
    {"string?",
     "The reason when there is no map or no local variable array, "
     "'game.GetScriptLocalVar works while a map is loaded' or "
     "'game.GetScriptLocalVar works on a map whose scene has local variables'."},
}};
constexpr std::array<LuaReturn, 2> kGamePlayRecordReturns{{
    {"table?",
     "The play record.",
     "PlayRecord"},
    {"string?",
     "The reason when no save is in play, 'game.GetPlayRecord works while "
     "a save is in play'."},
}};
constexpr std::array<LuaReturn, 2> kGameDiscReturns{{
    {"number?", "The disc, 1 to 3, or nil when no save is in play."},
    {"string?",
     "The reason when no save is in play, 'game.GetDisc works while a save is "
     "in play'."},
}};
constexpr std::array<LuaReturn, 2> kGameChapterReturns{{
    {"number?",
     "The chapter, or nil when no save is in play."},
    {"string?",
     "The reason when no save is in play, 'game.GetChapter works while "
     "a save is in play'."},
}};
constexpr std::array<LuaReturn, 2> kGameSaveInfoReturns{{
    {"table?",
     "The SaveInfo of the session in play.",
     "SaveInfo"},
    {"string?",
     "The reason outside a session, 'game.GetSaveInfo works from "
     "OnSaveLoaded until OnPreSaveUnloaded'."},
}};
constexpr std::array<LuaField, 4> kPlayRecordFields{{
    {.name = "battles_won",
     .type = FieldType::kWhole,
     .low = 0,
     .high = UINT32_MAX,
     .text = "The battles the party won."},
    {.name = "escapes",
     .type = FieldType::kWhole,
     .low = 0,
     .high = UINT32_MAX,
     .text = "The battles the party escaped."},
    {.name = "surround_wins",
     .type = FieldType::kWhole,
     .low = 0,
     .high = UINT32_MAX,
     .text = "The battles the party won while surrounded."},
    {.name = "play_time",
     .type = FieldType::kWhole,
     .low = 0,
     .high = UINT32_MAX,
     .text = "The play time in seconds."},
}};
constexpr std::array<LuaReturn, 2> kGameSetScriptFlagReturns{{
    {"boolean",
     "True when the flag was set."},
    {"string?",
     "The reason when no save is in play, 'game.SetScriptFlag works while "
     "a save is in play'."},
}};
constexpr std::array<LuaReturn, 2> kGameSetScriptVarReturns{{
    {"boolean",
     "True when the variable was set."},
    {"string?",
     "The reason when no save is in play, 'game.SetScriptVar works while "
     "a save is in play'."},
}};
constexpr std::array<LuaReturn, 2> kGameSetScriptLocalVarReturns{{
    {"boolean",
     "True when the variable was set."},
    {"string?",
     "The reason when there is no map or no local variable array, "
     "'game.SetScriptLocalVar works while a map is loaded' or "
     "'game.SetScriptLocalVar works on a map whose scene has local variables'."},
}};

constexpr std::array<LuaFunction, 14> kGameFunctions{{
    {.owner = "game",
     .name = "GetMode",
     .call = &LuaBody<&GameMode>,
     .returns = kGameModeReturns,
     .text = "Returns the mode the game is in."},
    {.owner = "game",
     .name = "IsLoading",
     .call = &LuaBody<&GameLoading>,
     .returns = kGameLoadingReturns,
     .text = "Reports whether the game is loading."},
    {.owner = "game",
     .name = "GetScriptFlag",
     .args = kGameScriptFlagArgs,
     .call = &LuaBody<&GameScriptFlag>,
     .returns = kGameScriptFlagReturns,
     .text = "Returns a script flag. A flag holds two bits."},
    {.owner = "game",
     .name = "GetScriptVar",
     .args = kGameScriptVarArgs,
     .call = &LuaBody<&GameScriptVar>,
     .returns = kGameScriptVarReturns,
     .text = "Returns a global script variable."},
    {.owner = "game",
     .name = "GetScriptLocalVar",
     .args = kGameScriptLocalVarArgs,
     .call = &LuaBody<&GameScriptLocalVar>,
     .returns = kGameScriptLocalVarReturns,
     .text = "Returns a local variable of the current scene."},
    {.owner = "game",
     .name = "GetPlayRecord",
     .call = &LuaBody<&GamePlayRecord>,
     .returns = kGamePlayRecordReturns,
     .text = "Returns the play record."},
    {.owner = "game",
     .name = "GetChapter",
     .call = &LuaBody<&GameChapter>,
     .returns = kGameChapterReturns,
     .text = "Returns the chapter, the story progress number. It is 1 at the "
             "start of a new game and rises to 1930 at the ending."},
    {.owner = "game",
     .name = "GetDisc",
     .call = &LuaBody<&GameDisc>,
     .returns = kGameDiscReturns,
     .text = "Returns the disc the save screen shows for the game in play."},
    {.owner = "game",
     .name = "GetSaveInfo",
     .call = &LuaBody<&GameSaveInfo>,
     .returns = kGameSaveInfoReturns,
     .text = "Returns what the save in play holds, as OnSaveLoaded receives "
             "it."},
    {.owner = "game",
     .name = "SetScriptFlag",
     .args = kGameSetScriptFlagArgs,
     .call = &LuaBody<&GameSetScriptFlag>,
     .returns = kGameSetScriptFlagReturns,
     .text = "Sets a script flag to the low two bits of the value."},
    {.owner = "game",
     .name = "SetScriptVar",
     .args = kGameSetScriptVarArgs,
     .call = &LuaBody<&GameSetScriptVar>,
     .returns = kGameSetScriptVarReturns,
     .text = "Sets a global script variable."},
    {.owner = "game",
     .name = "SetScriptLocalVar",
     .args = kGameSetScriptLocalVarArgs,
     .call = &LuaBody<&GameSetScriptLocalVar>,
     .returns = kGameSetScriptLocalVarReturns,
     .text = "Sets a local variable of the current scene."},
    {.owner = "game",
     .name = "IsLocationTaken",
     .args = kGameLocationTakenArgs,
     .call = &LuaBody<&GameLocationTaken>,
     .returns = kGameLocationTakenReturns,
     .text = "Reports whether a pickup point is taken. Works for a point on "
             "any map while a save is in play."},
    {.owner = "game",
     .name = "SetLocationTaken",
     .args = kGameSetLocationTakenArgs,
     .call = &LuaBody<&GameSetLocationTaken>,
     .returns = kGameSetLocationTakenReturns,
     .text = "Marks a chest or a search point taken or not taken. A chest on "
             "the loaded map keeps its look until the map loads again."},
}};

constexpr std::array<LuaReturn, 2> kMapInfoReturns{{
    {"table?",
     "The identity of the current map.",
     "MapInfo"},
    {"string?",
     "The reason when no map is loaded, 'map.GetInfo works while a map "
     "is loaded'."},
}};
constexpr std::array<LuaField, 5> kMapInfoFields{{
    {.name = "name",
     .type = FieldType::kText,
     .text = "The name of the map, such as bg99_03."},
    {.name = "category",
     .type = FieldType::kWhole,
     .low = 0,
     .high = UINT32_MAX,
     .text = "The area type. It selects the prefix of the map name."},
    {.name = "area",
     .type = FieldType::kWhole,
     .low = 0,
     .high = UINT32_MAX,
     .text = "The area number."},
    {.name = "sub",
     .type = FieldType::kWhole,
     .low = 0,
     .high = UINT32_MAX,
     .text = "The sub area number."},
    {.name = "display_name",
     .type = FieldType::kText,
     .text = "The name the game shows for the map. nil in the table of a "
             "hook other than OnPostMapLoaded and OnPreMapUnloaded."},
}};

constexpr std::array<LuaField, 12> kSaveInfoFields{{
    {.name = "start",
     .type = FieldType::kMember,
     .set = &kSaveStartSet,
     .text = "How the session started."},
    {.name = "status",
     .type = FieldType::kMember,
     .set = &kSaveStatusSet,
     .text = "The state of the save table of this mod. nil for code that "
             "lua_run or lua_exec runs."},
    {.name = "mod_version",
     .type = FieldType::kText,
     .text = "The version of this mod that wrote the save table the session "
             "started from. nil when the save holds no table of this mod, "
             "and for code that lua_run or lua_exec runs."},
    {.name = "members",
     .type = FieldType::kList,
     .text = "The party members in party order.",
     .typeText = "list of Member",
     .luaType = "Member[]"},
    {.name = "items",
     .type = FieldType::kList,
     .text = "The items held, as inventory.GetItems returns them.",
     .typeText = "list of tables",
     .luaType = "{item:DBRow,count:integer}[]"},
    {.name = "gold",
     .type = FieldType::kWhole,
     .low = 0,
     .high = UINT32_MAX,
     .text = "The gold held."},
    {.name = "medals",
     .type = FieldType::kWhole,
     .low = 0,
     .high = UINT32_MAX,
     .text = "The medals held."},
    {.name = "chapter",
     .type = FieldType::kWhole,
     .low = 0,
     .high = UINT32_MAX,
     .text = "The chapter, the story progress number."},
    {.name = "disc",
     .type = FieldType::kWhole,
     .low = 1,
     .high = 3,
     .text = "The disc the save screen shows for the save. 1 to 3."},
    {.name = "play_time",
     .type = FieldType::kWhole,
     .low = 0,
     .high = UINT32_MAX,
     .text = "The play time in seconds."},
    {.name = "map",
     .type = FieldType::kBlock,
     .text = "The map the session started on, with display_name.",
     .table = "MapInfo"},
    {.name = "file",
     .type = FieldType::kBlock,
     .text = "The save file of the session. nil for a new game and for New "
             "Game+ until the first save.",
     .table = "SaveFile"},
}};
constexpr std::array<LuaField, 3> kSaveFileFields{{
    {.name = "slot",
     .type = FieldType::kWhole,
     .low = 1,
     .high = UINT32_MAX,
     .text = "The slot number the save screen shows. Counts from 1."},
    {.name = "modified",
     .type = FieldType::kWhole,
     .low = 0,
     .high = INT64_MAX,
     .text = "When the save was written, in seconds since 1970 UTC."},
    {.name = "modified_text",
     .type = FieldType::kText,
     .text = "The same time as local date and time text, such as "
             "2026-12-03 14:10."},
}};

constexpr std::array<LuaField, 11> kItemLocationFields{{
    {.name = "key",
     .type = FieldType::kText,
     .text = "The id of the pickup point, the same in every run, such as "
             "bg01_01/chest/12."},
    {.name = "source",
     .type = FieldType::kMember,
     .set = &kItemSourceSet,
     .text = "The kind of pickup point."},
    {.name = "map",
     .type = FieldType::kText,
     .text = "The name of the map the point is on."},
    {.name = "entry",
     .type = FieldType::kWhole,
     .low = 0,
     .high = UINT32_MAX,
     .text = "The id of the scene entry that adds the items, for a chest or a "
             "scene script."},
    {.name = "enemy",
     .type = FieldType::kWhole,
     .low = 0,
     .high = UINT32_MAX,
     .text = "The id of the enemy row, for a steal."},
    {.name = "var",
     .type = FieldType::kWhole,
     .low = 0,
     .high = UINT32_MAX,
     .text = "The script variable the point sets when it is taken, as "
             "game.GetScriptVar takes it."},
    {.name = "value",
     .type = FieldType::kWhole,
     .low = 0,
     .high = UINT32_MAX,
     .text = "The value of var at or above which the point is taken."},
    {.name = "flag",
     .type = FieldType::kWhole,
     .low = 0,
     .high = ScriptVars::kFlagMax,
     .text = "The script flag the point sets when it is taken, as "
             "game.GetScriptFlag takes it."},
    {.name = "item",
     .type = FieldType::kAny,
     .text = "The item the point adds. nil for a point that adds gold, medals "
             "or nothing, or reads its item from a script variable.",
     .typeText = "db.item row",
     .luaType = "DBRow"},
    {.name = "shop",
     .type = FieldType::kWhole,
     .low = 0,
     .high = UINT32_MAX,
     .text = "The number of the shop that sells the item, for a shop. The key "
             "is then shop/<shop>/<item id>."},
    {.name = "kind",
     .type = FieldType::kMember,
     .set = &kSearchKindSet,
     .text = "What a search point holds in the map data. A fill from "
             "OnPreSearchPointExamined does not change it. nil for any other "
             "source."},
}};

constexpr std::array<LuaStruct, 8> kStateStructs{{
    {.name = "PopupOptions",
     .text = "The table Chara:Popup takes, with the plate or number the popup "
             "shows.",
     .fields = kPopupFields},
    {.name = "PlayRecord",
     .text = "The play record that game.GetPlayRecord returns.",
     .fields = kPlayRecordFields},
    {.name = "MapInfo",
     .text = "The identity of a map. map.GetInfo returns it and the map hooks "
             "receive it.",
     .fields = kMapInfoFields},
    {.name = "SaveInfo",
     .text = "What the save in play holds. OnSaveLoaded receives it and "
             "game.GetSaveInfo returns it.",
     .fields = kSaveInfoFields},
    {.name = "SaveFile",
     .text = "The save file of the session, the file field of SaveInfo.",
     .fields = kSaveFileFields},
    {.name = "ItemLocation",
     .text = "A pickup point. OnPostItemAdded receives it and "
             "map.GetLocations returns it.",
     .fields = kItemLocationFields},
    {.name = "ShopDefinition",
     .text = "The table shop.Add takes. It names the new shop and its buy "
             "list.",
     .fields = kShopDefinitionFields},
    {.name = "ShopGood",
     .text = "An entry of the buy list of ShopDefinition that sets a price.",
     .fields = kShopGoodFields},
}};

constexpr std::array<LuaFunction, 1> kMapFunctions{{
    {.owner = "map",
     .name = "GetInfo",
     .call = &LuaBody<&MapInfo>,
     .returns = kMapInfoReturns,
     .text = "Returns the identity of the current map."},
}};

void BindGame(sol::state_view state) {
  sol::table game = state.create_table();
  LuaFunction::Bind(game, kGameFunctions);
  state["game"] = game;
  const sol::table map = state["map"];
  LuaFunction::Bind(map, kMapFunctions);
}

} // namespace

std::span<const LuaStruct> LuaStructs() {
  static const std::vector<LuaStruct> all = [] {
    std::vector<LuaStruct> out;
    for (const std::span<const LuaStruct> part :
         {GameTables::Structs(), Player::Structs(), LuaMap::Structs(),
          LuaRunner::Structs(), ScriptOpStructs(),
          std::span<const LuaStruct>(kStateStructs)})
      out.insert(out.end(), part.begin(), part.end());
    out.push_back({.name = "HitEffect",
                   .text = "The effect a hit applies, as "
                           "DamageInfo:GetEffect returns it.",
                   .fields = HitEffectFields()});
    out.push_back({.name = "EffectInfo",
                   .text = "The table a db.effect apply function receives "
                           "as e.",
                   .fields = EffectInfoFields()});
    return out;
  }();
  return all;
}

void Raise(lua_State *L, const std::string &message) {
  luaL_error(L, "%s", message.c_str());
  std::unreachable();
}

void Refuse(lua_State *L, std::string_view reason) {
  lua_pushlstring(L, reason.data(), reason.size());
  lua_setfield(L, LUA_REGISTRYINDEX, kLuaRefusalKey);
}

sol::object Nil(lua_State *L) { return sol::make_object(L, sol::lua_nil); }

std::string LuaFolder(lua_State *L) {
  const sol::optional<std::string> folder =
      sol::state_view(L).registry()[kLuaFolderKey];
  return folder ? *folder : std::string();
}

std::string LuaModId(lua_State *L) {
  const sol::optional<std::string> id =
      sol::state_view(L).registry()[kLuaModIdKey];
  return id ? *id : std::string();
}

std::optional<size_t> LuaAddedRowType(lua_State *L, int index) {
  if (lua_type(L, index) != LUA_TTABLE || !lua_getmetatable(L, index))
    return std::nullopt;
  std::optional<size_t> found;
  for (size_t i = 0; i < kAddedRowMeta.size() && !found; ++i) {
    luaL_getmetatable(L, kAddedRowMeta[i]);
    if (lua_rawequal(L, -1, -2))
      found = i;
    lua_pop(L, 1);
  }
  lua_pop(L, 1);
  return found;
}

void LuaSetAddedRow(lua_State *L, int index, size_t type) {
  index = lua_absindex(L, index);
  if (luaL_newmetatable(L, kAddedRowMeta[type])) {
    if (type == kAddedItem) {
      lua_pushcfunction(L, &AddedRowIndex<&GameTables::FindItemId>);
      lua_setfield(L, -2, "__index");
    } else if (type == kAddedEnemy) {
      lua_pushcfunction(L, &AddedRowIndex<&GameTables::FindEnemyId>);
      lua_setfield(L, -2, "__index");
    }
  }
  lua_setmetatable(L, index);
}

std::optional<i64> Whole(const sol::object &value, i64 min, i64 max) {
  if (value.get_type() != sol::type::number)
    return std::nullopt;
  const double v = value.as<double>();
  if (v != std::floor(v) || v < static_cast<double>(min) ||
      v > static_cast<double>(max))
    return std::nullopt;
  return static_cast<i64>(v);
}

std::optional<u32> IdOf(const sol::object &value, const MirrorCollection &rows,
                        i64 min, i64 max) {
  if (value.is<MirrorRecord>())
    return rows.IdOf(value.as<MirrorRecord &>());
  if ((&rows == &GameTables::ItemTable() &&
       AddedRowMeta(value) == kAddedItem) ||
      (&rows == &ScriptManTask::EnemyZako() &&
       AddedRowMeta(value) == kAddedEnemy))
    return IdOf(value.as<sol::table>().get<sol::object>("id"), rows, min,
                max);
  const std::optional<i64> id = Whole(value, min, max);
  if (!id)
    return std::nullopt;
  return static_cast<u32>(*id);
}

std::string LuaFunction::Call() const {
  if (owner.empty())
    return std::string(name);
  return std::format("{}{}{}", owner,
                     kind == LuaKind::kMethod ? ":" : ".", name);
}

void LuaFunction::Push(lua_State *L) const {
  lua_pushlightuserdata(L, const_cast<LuaFunction *>(this));
  lua_pushcclosure(L, &CheckedCall, 1);
}

void LuaFunction::Bind(sol::table table,
                       std::span<const LuaFunction> functions) {
  lua_State *L = table.lua_state();
  table.push();
  for (const LuaFunction &function : functions) {
    function.Push(L);
    lua_setfield(L, -2, std::string(function.name).c_str());
  }
  lua_pop(L, 1);
}

const LuaFunction &LuaFunction::Running(lua_State *L) {
  return *static_cast<const LuaFunction *>(
      lua_touserdata(L, lua_upvalueindex(1)));
}

std::string_view LuaMods::SkillCall() { return kSkillCall; }

const LuaField *LuaMods::EffectParamField(u32 type) {
  return ParamFieldOf(type);
}

std::string EnumMemberText(const EnumMember &member) {
  const EnumSet *set = EnumSetNamed(member.set);
  return std::format("{} ({})",
                     set ? set->Constant(member.name) : member.name,
                     member.value);
}

namespace {

std::string FileWord(std::string_view name, const std::vector<u32> &files) {
  std::string out(name);
  if (!out.empty())
    out += ", ";
  out += "file ";
  for (size_t i = 0; i < files.size(); ++i) {
    if (i)
      out += " or ";
    out += std::to_string(files[i]);
  }
  return out;
}

} // namespace

std::string EngineEffectTypeLabel(u32 engineType) {
  const std::vector<u32> files = FilesOf(kEffectTypeMap, engineType);
  if (files.empty())
    return {};
  return FileWord(kEffectTypeSet.Label(files.front()), files);
}

std::string EngineEffectParamLabel(u32 engineType, u32 engineParam) {
  if (engineType == kEngineEffectAbility)
    return Player::AbilityKeyword(engineParam);
  const std::optional<u32> file = FileTypeOf(engineType);
  const LuaField *field = file ? ParamFieldOf(*file) : nullptr;
  if (!field || !field->set || field->set->entries.empty())
    return {};
  const std::span<const FileEngine> loads = ParamLoads(field->name);
  const std::vector<u32> files = loads.empty()
                                     ? std::vector<u32>{engineParam}
                                     : FilesOf(loads, engineParam);
  if (files.empty())
    return {};
  return FileWord(field->set->Label(files.front()), files);
}

std::span<const LuaField> EffectReadFields() {
  static const std::vector<LuaField> fields = [] {
    std::vector<LuaField> out;
    for (const std::string_view name : kEffectReadNames) {
      LuaField field = EffectField(name);
      field.required = false;
      field.fallback = {};
      out.push_back(field);
    }
    return out;
  }();
  return fields;
}

sol::object EffectRowField(lua_State *L, const MirrorRecord &row,
                           std::string_view name) {
  const auto word = [&row](std::string_view field) -> std::optional<i64> {
    const MirrorField *at = kEffectTableType.Field(field);
    const std::optional<f64> number = at ? row.Number(*at) : std::nullopt;
    if (!number)
      return std::nullopt;
    return static_cast<i64>(*number);
  };
  const std::optional<i64> type = word("engine_type");
  const std::optional<i64> param = word("engine_param");
  const std::optional<i64> value = word("value");
  if (!type || !param || !value)
    return Nil(L);
  return EffectRead(L, name,
                    {static_cast<u32>(*type), static_cast<u32>(*param),
                     static_cast<i32>(*value)});
}

const LuaField &SkillScriptRead() {
  static constexpr LuaField field{
      .name = "script",
      .type = FieldType::kAny,
      .set = &kScriptLabelSet,
      .text = "The motion script the skill plays. A skill a mod defined with "
              "script lines reads as those lines, in the form db.skill:Add "
              "takes. nil for a skill that plays none.",
      .typeText = "SCRIPT_LABEL_ member or table of lines",
      .luaType = "SCRIPT_LABEL|table"};
  return field;
}

sol::object SkillRowScript(lua_State *L, const MirrorRecord &row) {
  const SkillScript played = GameTables::Get().PlayedScript(row.Id());
  if (played.lines)
    return MemberScriptsObject(L, *played.lines);
  const EnumEntry *label = kScriptLabelSet.Named(played.label);
  return label ? sol::make_object(L, EnumMember::Of(kScriptLabelSet, *label))
               : Nil(L);
}

sol::table MapTable(sol::state_view lua, u32 category, u32 combinedNum) {
  sol::table t = lua.create_table();
  t["name"] = StageRecord::Name(category, combinedNum);
  t["category"] = Value(category);
  t["area"] = Value(combinedNum / 100u);
  t["sub"] = Value(combinedNum % 100u);
  return t;
}

sol::table MapTable(sol::state_view lua, const Script &script) {
  return MapTable(lua, script.Category(), script.CombinedNum());
}

void PushSaveInfo(lua_State *L) {
  const SaveSession *session = LuaMods::Get().Session();
  if (!session) {
    lua_pushnil(L);
    return;
  }
  sol::state_view lua(L);
  sol::table t = lua.create_table();
  t["start"] = EnumMember::Of(
      kSaveStartSet, *kSaveStartSet.Holding(static_cast<u32>(session->start)));
  const std::string id = LuaModId(L);
  if (!id.empty()) {
    const SaveStatus status = session->Status(id);
    t["status"] = EnumMember::Of(
        kSaveStatusSet, *kSaveStatusSet.Holding(static_cast<u32>(status)));
    if (const ModSaveSection *section = session->Section(id))
      t["mod_version"] = section->version;
  }
  t["members"] = PartyMembers(sol::this_state{L});
  t["items"] = InventoryItems(sol::this_state{L});
  t["gold"] = Value(Game::Get().ItemSaveData().Gold());
  t["medals"] = Value(Game::Get().ItemSaveData().Medals());
  t["chapter"] = Value(Game::Get().ScriptManTask().Chapter());
  t["disc"] = Value(ScriptManTask::DiscAt(
      session->mapCategory, session->mapCombinedNum,
      Game::Get().ScriptManTask().Chapter()));
  t["play_time"] = Value(Game::Get().PlayRecord().PlayTime());
  sol::table map =
      MapTable(lua, session->mapCategory, session->mapCombinedNum);
  map["display_name"] =
      StageRecord::Find(session->mapCategory, session->mapCombinedNum)
          .DisplayName();
  t["map"] = map;
  if (const std::optional<SaveFile> &file = SaveStore::Get().File()) {
    sol::table entry = lua.create_table();
    entry["slot"] = Value(file->slot);
    entry["modified"] = file->modified;
    entry["modified_text"] = file->modifiedText;
    t["file"] = entry;
  }
  sol::stack::push(L, t);
}

namespace {

f32 VectorLength(const LuaVector &v) {
  return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
}

f32 VectorDistance(const LuaVector &v, sol::object other, sol::this_state ts) {
  const Vec3 o = LuaVector::Read(ts.L, other, "Vector:Distance", "other");
  const f32 dx = o[0] - v.x;
  const f32 dy = o[1] - v.y;
  const f32 dz = o[2] - v.z;
  return std::sqrt(dx * dx + dy * dy + dz * dz);
}

constexpr std::array<LuaField, 1> kVectorDistanceArgs{{
    {.name = "other",
     .type = FieldType::kAny,
     .text = "The other point. A Vector, a table with x, y and z, or a list "
             "of three numbers.",
     .typeText = kLuaPositionText,
     .luaType = kLuaPositionType},
}};

constexpr std::array<LuaReturn, 1> kVectorLengthReturns{{
    {"number", "The length of the Vector."},
}};
constexpr std::array<LuaReturn, 1> kVectorDistanceReturns{{
    {"number", "The distance between the two points."},
}};

constexpr std::array<LuaFunction, 2> kVectorMethods{{
    {.kind = LuaKind::kMethod,
     .owner = "Vector",
     .name = "Length",
     .call = &LuaBody<&VectorLength>,
     .returns = kVectorLengthReturns,
     .text = "Returns the length of the Vector."},
    {.kind = LuaKind::kMethod,
     .owner = "Vector",
     .name = "Distance",
     .args = kVectorDistanceArgs,
     .call = &LuaBody<&VectorDistance>,
     .returns = kVectorDistanceReturns,
     .text = "Returns the distance from the Vector to another point."},
}};

constexpr std::array<LuaField, 3> kVectorConstructorArgs{{
    {.name = "x",
     .type = FieldType::kNumber,
     .required = true,
     .text = "The x coordinate. A finite number."},
    {.name = "y",
     .type = FieldType::kNumber,
     .required = true,
     .text = "The y coordinate. A finite number."},
    {.name = "z",
     .type = FieldType::kNumber,
     .required = true,
     .text = "The z coordinate. A finite number."},
}};
constexpr std::array<LuaReturn, 1> kVectorConstructorReturns{{
    {"Vector", "The new Vector."},
}};
constexpr std::array<LuaFunction, 1> kVectorConstructors{{
    {.name = "Vector",
     .args = kVectorConstructorArgs,
     .returns = kVectorConstructorReturns,
     .text = "Creates a Vector from three coordinates."},
}};
constexpr std::array<LuaField, 6> kVectorFields{{
    {.name = "x",
     .type = FieldType::kNumber,
     .text = "The x coordinate. A finite number. Assigning any other value "
             "raises an error."},
    {.name = "y",
     .type = FieldType::kNumber,
     .text = "The y coordinate. A finite number. Assigning any other value "
             "raises an error."},
    {.name = "z",
     .type = FieldType::kNumber,
     .text = "The z coordinate. A finite number. Assigning any other value "
             "raises an error."},
    {.name = "[1]", .type = FieldType::kNumber, .text = "The same value as x."},
    {.name = "[2]", .type = FieldType::kNumber, .text = "The same value as y."},
    {.name = "[3]", .type = FieldType::kNumber, .text = "The same value as z."},
}};
constexpr std::array<LuaOperator, 6> kVectorOperators{{
    {"Vector + Vector", "Vector", "Adds the coordinates of the two Vectors.",
     "add", "Vector"},
    {"Vector - Vector", "Vector",
     "Subtracts the coordinates of the second Vector from the first.", "sub",
     "Vector"},
    {"Vector * number", "Vector", "Multiplies each coordinate by the number.",
     "mul", "number"},
    {"number * Vector", "Vector", "Multiplies each coordinate by the number."},
    {"Vector == Vector", "boolean",
     "True when x, y and z are equal. A value that is not a Vector is "
     "not equal."},
    {"tostring(Vector)", "string",
     "Returns the text Vector(x, y, z) with the three coordinates."},
}};
constexpr std::array<LuaClass, 1> kClasses{{
    {.name = "Vector",
     .constructors = kVectorConstructors,
     .fields = kVectorFields,
     .operators = kVectorOperators},
}};

} // namespace

std::span<const LuaClass> LuaClasses() { return kClasses; }

void LuaVector::Bind(sol::state_view lua) {
  const auto axis = [](f32 LuaVector::*member, std::string_view name) {
    return sol::property(
        [member](const LuaVector &v) { return v.*member; },
        [member, name](LuaVector &v, sol::object value, sol::this_state ts) {
          v.*member = VectorAxis(ts.L, value, name);
        });
  };
  sol::usertype<LuaVector> vector = lua.new_usertype<LuaVector>(
      "Vector", sol::call_constructor,
      [](sol::this_state ts, sol::object x, sol::object y, sol::object z) {
        return LuaVector{VectorAxis(ts.L, x, "x"), VectorAxis(ts.L, y, "y"),
                         VectorAxis(ts.L, z, "z")};
      },
      "x", axis(&LuaVector::x, "x"), "y", axis(&LuaVector::y, "y"), "z",
      axis(&LuaVector::z, "z"), sol::meta_function::addition,
      [](sol::this_state ts, sol::object a, sol::object b) {
        const LuaVector l = VectorOperand(ts.L, a, "+");
        const LuaVector r = VectorOperand(ts.L, b, "+");
        return LuaVector{l.x + r.x, l.y + r.y, l.z + r.z};
      },
      sol::meta_function::subtraction,
      [](sol::this_state ts, sol::object a, sol::object b) {
        const LuaVector l = VectorOperand(ts.L, a, "-");
        const LuaVector r = VectorOperand(ts.L, b, "-");
        return LuaVector{l.x - r.x, l.y - r.y, l.z - r.z};
      },
      sol::meta_function::multiplication,
      [](sol::this_state ts, sol::object a, sol::object b) {
        const bool left = a.is<LuaVector>();
        const sol::object &number = left ? b : a;
        if (number.get_type() != sol::type::number)
          Raise(ts.L, "a Vector multiplies only by a number");
        const LuaVector v = (left ? a : b).as<LuaVector>();
        const f32 k = static_cast<f32>(number.as<double>());
        return LuaVector{v.x * k, v.y * k, v.z * k};
      },
      sol::meta_function::equal_to,
      [](sol::object a, sol::object b) {
        if (!a.is<LuaVector>() || !b.is<LuaVector>())
          return false;
        const LuaVector &l = a.as<LuaVector &>();
        const LuaVector &r = b.as<LuaVector &>();
        return l.x == r.x && l.y == r.y && l.z == r.z;
      },
      sol::meta_function::to_string,
      [](const LuaVector &v) {
        return std::format("Vector({}, {}, {})", v.x, v.y, v.z);
      },
      sol::meta_function::index,
      [](const LuaVector &v, sol::object key, sol::this_state ts) {
        const std::optional<i64> at = Whole(key, 1, 3);
        if (!at)
          return Nil(ts.L);
        const f32 axes[] = {v.x, v.y, v.z};
        return sol::make_object(ts.L, axes[*at - 1]);
      });
  BindMethods(vector, kVectorMethods);
}

void LuaVector::Push(lua_State *L, const Vec3 &v) {
  sol::stack::push(L, LuaVector{v[0], v[1], v[2]});
}

Vec3 LuaVector::Read(lua_State *L, const sol::object &value,
                     std::string_view call, std::string_view what) {
  std::array<std::optional<f32>, 3> axes;
  if (value.is<LuaVector>()) {
    const LuaVector &v = value.as<LuaVector &>();
    if (std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z))
      return {v.x, v.y, v.z};
  } else if (value.get_type() == sol::type::table) {
    const sol::table t = value.as<sol::table>();
    if (Given(t.get<sol::object>("x")))
      axes = {Axis(t.get<sol::object>("x")), Axis(t.get<sol::object>("y")),
              Axis(t.get<sol::object>("z"))};
    else if (t.size() == 3)
      axes = {Axis(t.get<sol::object>(1)), Axis(t.get<sol::object>(2)),
              Axis(t.get<sol::object>(3))};
  }
  if (!axes[0] || !axes[1] || !axes[2])
    Raise(L, LuaField::Is(call, what, kVectorWhat));
  return {*axes[0], *axes[1], *axes[2]};
}

bool LuaHandles::IsValid(lua_State *L, const sol::object &value) {
  switch (value.get_type()) {
  case sol::type::none:
  case sol::type::lua_nil:
    return false;
  case sol::type::boolean:
    return value.as<bool>();
  case sol::type::userdata:
    break;
  default:
    return true;
  }
  const int top = lua_gettop(L);
  lua_pushcfunction(L, &CallIsValid);
  value.push(L);
  const bool valid = lua_pcall(L, 1, 1, 0) != LUA_OK || lua_toboolean(L, -1);
  lua_settop(L, top);
  return valid;
}

Chara LuaChara::Resolve() const {
  if (kind == LuaCharaKind::kBattle) {
    const Chara chara(address);
    const Task task = Game::Get().BattleTask().CharaTask(chara);
    return task && task.UID() == uid ? chara : Chara();
  }
  const Task task(address);
  if (!task || task.UID() != uid)
    return {};
  if (kind == LuaCharaKind::kEnemy)
    return EneTask(address).Chara();
  return PlyTask(address).Chara();
}

void PushMember(lua_State *L, const PlyTask &task) {
  const Player player = task.Chara();
  if (!player) {
    lua_pushnil(L);
    return;
  }
  LuaMember member;
  member.address = task.Address();
  member.uid = task.UID();
  member.slotId = player.SlotId();
  sol::stack::push(L, member);
}

void PushEnemy(lua_State *L, const EneTask &task) {
  if (!task.Chara()) {
    lua_pushnil(L);
    return;
  }
  LuaEnemy enemy;
  enemy.address = task.Address();
  enemy.uid = task.UID();
  enemy.kind = LuaCharaKind::kEnemy;
  sol::stack::push(L, enemy);
}

void PushChara(lua_State *L, const Chara &chara) {
  if (!chara) {
    lua_pushnil(L);
    return;
  }
  if (chara.IsEnemy()) {
    if (const EneTask task = EneTask::FromChara(chara)) {
      PushEnemy(L, task);
      return;
    }
    const Task owner = Game::Get().BattleTask().CharaTask(chara);
    if (!owner) {
      lua_pushnil(L);
      return;
    }
    LuaChara part;
    part.address = chara.Address();
    part.uid = owner.UID();
    part.kind = LuaCharaKind::kBattle;
    sol::stack::push(L, part);
    return;
  }
  const PlyTask task = PlyTask::FromChara(chara);
  if (Game::Get().FieldPlayerEntity().Roster().Contains(task.Address()))
    PushMember(L, task);
  else
    lua_pushnil(L);
}

void RunBattleDamage(BattleDamage &damage) {
  LuaMods &mods = LuaMods::Get();
  if (!mods.HasHandlers(kLuaPreDamageAppliedEvent))
    return;
  const DamageInfo info{&damage, &damage, std::make_shared<bool>(true), false};
  mods.Forward(kLuaPreDamageAppliedEvent,
               [&info](lua_State *L) { return PushDamage(L, info); });
  *info.alive = false;
}

void RunBattleDamageDealt(const BattleDamage &damage) {
  LuaMods &mods = LuaMods::Get();
  if (!mods.HasHandlers(kLuaPostDamageAppliedEvent))
    return;
  const DamageInfo info{&damage, nullptr, std::make_shared<bool>(true), true};
  mods.Forward(kLuaPostDamageAppliedEvent,
               [&info](lua_State *L) { return PushDamage(L, info); });
  *info.alive = false;
}

namespace {

i32 PushLuaEffect(lua_State *L, const LuaEffectApply &apply) {
  PushChara(L, apply.target);
  sol::table e = sol::state_view(L).create_table();
  e["value"] = static_cast<Int>(apply.value);
  e["duration"] = static_cast<Int>(apply.duration);
  e["rate"] = static_cast<Int>(apply.rate);
  e["source"] = CharaObject(L, apply.source);
  if (apply.skill)
    if (MirrorRecord row = GameTables::SkillTable().Get(apply.skill))
      e["skill"] = sol::make_object(L, std::move(row));
  if (apply.item)
    if (MirrorRecord row = GameTables::ItemTable().Get(apply.item))
      e["item"] = sol::make_object(L, std::move(row));
  e["in_battle"] = apply.inBattle;
  sol::stack::push(L, e);
  return 2;
}

} // namespace

u32 RunLuaEffect(const LuaEffectApply &apply) {
  const ModRowKey *row =
      GameTables::Get().SessionRow(ModTable::kEffect, apply.effect);
  if (!row)
    return kLuaEffectNone;
  const std::string event = LuaEffectEvent(*row);
  LuaMods &mods = LuaMods::Get();
  if (!mods.HasHandlers(event))
    return kLuaEffectNone;
  std::optional<u32> result;
  std::optional<u32> *const outer = std::exchange(g_luaEffectResult, &result);
  mods.Forward(event,
               [&apply](lua_State *L) { return PushLuaEffect(L, apply); });
  g_luaEffectResult = outer;
  return result.value_or(kLuaEffectNone);
}

void BindStateLibraries(sol::state_view lua) {
  BindParty(lua);
  BindBattle(lua);
  BindDamageInfo(lua);
  BindInventory(lua);
  BindShop(lua);
  BindBGM(lua);
  BindSound(lua);
  BindDB(lua);
  BindGame(lua);
  BindEnum(lua);
}

std::span<const LuaDB::Addable> LuaDB::Addables() {
  static constexpr std::array<LuaField, 1> kSkillArgs{{
      {.name = "definition",
       .type = FieldType::kAny,
       .required = true,
       .text = "The fields of the new skill row.",
       .table = "SkillDefinition"},
  }};
  static constexpr std::array<LuaField, 1> kEffectArgs{{
      {.name = "definition",
       .type = FieldType::kAny,
       .required = true,
       .text = "The fields of the new effect row.",
       .table = "EffectDefinition"},
  }};
  static constexpr std::array<LuaField, 1> kAbilityArgs{{
      {.name = "definition",
       .type = FieldType::kAny,
       .required = true,
       .text = "The fields of the new ability row.",
       .table = "AbilityDefinition"},
  }};
  static constexpr std::array<LuaField, 1> kItemArgs{{
      {.name = "definition",
       .type = FieldType::kAny,
       .required = true,
       .text = "The id of a stock item and the fields to change.",
       .table = "ItemDefinition"},
  }};
  static constexpr std::array<LuaField, 1> kEnemyZakoArgs{{
      {.name = "definition",
       .type = FieldType::kAny,
       .required = true,
       .text = "The key and base of a new variant, or the id of a stock zako, "
               "with the fields to change.",
       .table = "EnemyDefinition"},
  }};
  static constexpr std::array<LuaField, 1> kEnemyBossArgs{{
      {.name = "definition",
       .type = FieldType::kAny,
       .required = true,
       .text = "The id of a stock boss and the fields to change.",
       .table = "EnemyDefinition"},
  }};
  static const std::array<Addable, 6> addables{{
      {&GameTables::SkillTable(), kSkillArgs, &AddSkillRow, &CaptureSkillRow},
      {&GameTables::EffectTable(), kEffectArgs, &AddEffectRow,
       &RefuseCapturedRow},
      {&Player::AbilityTable(), kAbilityArgs, &AddAbilityRow,
       &RefuseCapturedRow},
      {&GameTables::ItemTable(), kItemArgs, &AddItemRow, &RefuseCapturedRow},
      {&ScriptManTask::EnemyZako(), kEnemyZakoArgs, &AddEnemyZakoRow,
       &RefuseCapturedRow},
      {&ScriptManTask::EnemyBoss(), kEnemyBossArgs, &AddEnemyBossRow,
       &RefuseCapturedRow},
  }};
  return addables;
}

void BindSkillFileLibraries(sol::state_view lua,
                            std::vector<SkillCapture> &calls) {
  lua_State *L = lua.lua_state();
  lua_pushlightuserdata(L, &calls);
  lua_setfield(L, LUA_REGISTRYINDEX, kSkillCaptureKey);
  LuaDB::Bind(L, DBCollections(), LuaDB::Mode::kCapture);
  BindEnum(lua);
}

std::optional<u32> AddedEnemyId(const sol::object &value) {
  std::string text;
  if (value.get_type() == sol::type::string)
    text = value.as<std::string>();
  else if (AddedRowMeta(value) == kAddedEnemy)
    text = value.as<sol::table>().raw_get_or<std::string>("key", "");
  else
    return std::nullopt;
  const std::optional<ModRowKey> row = ModRowKey::Parse(text);
  return row ? GameTables::Get().FindEnemyId(*row) : std::nullopt;
}

std::optional<lua_Integer> ItemIdAt(lua_State *L, int index) {
  if (lua_type(L, index) == LUA_TNUMBER) {
    int whole = 0;
    const lua_Integer id = lua_tointegerx(L, index, &whole);
    if (whole)
      return id;
    return std::nullopt;
  }
  if (const auto member = sol::stack::check_get<EnumMember *>(L, index)) {
    if (!*member || (*member)->set != kItemSet.name)
      return std::nullopt;
    return static_cast<lua_Integer>((*member)->value);
  }
  if (LuaAddedRowType(L, index) == kAddedItem) {
    lua_getfield(L, index, "id");
    int whole = 0;
    const lua_Integer id = lua_tointegerx(L, -1, &whole);
    lua_pop(L, 1);
    if (whole)
      return id;
    return std::nullopt;
  }
  const auto row = sol::stack::check_get<MirrorRecord *>(L, index);
  if (!row || !*row || (*row)->Collection() != &GameTables::ItemTable())
    return std::nullopt;
  return static_cast<lua_Integer>((*row)->Id());
}

std::optional<u32> ShopNumberAt(lua_State *L, int index) {
  const sol::object shop(L, index);
  const sol::object number = shop.get_type() == sol::type::table
                                 ? shop.as<sol::table>().get<sol::object>("id")
                                 : shop;
  const std::optional<i64> whole = Whole(number, 1, kShopMax);
  if (!whole)
    return std::nullopt;
  return static_cast<u32>(*whole);
}

std::span<const LuaFunction> LuaFunctions() {
  static const std::vector<LuaFunction> all = [] {
    std::vector<LuaFunction> out;
    for (const std::span<const LuaFunction> part :
         {LuaMod::Functions(), std::span<const LuaFunction>(kPartyFunctions),
          std::span<const LuaFunction>(kBattleFunctions),
          std::span<const LuaFunction>(kInventoryFunctions),
          std::span<const LuaFunction>(kShopFunctions),
          std::span<const LuaFunction>(kSoundFunctions),
          std::span<const LuaFunction>(kBGMFunctions),
          std::span<const LuaFunction>(kGameFunctions),
          std::span<const LuaFunction>(kMapFunctions), LuaMap::Functions(),
          LuaModels::Functions(), std::span<const LuaFunction>(kCharaMethods),
          std::span<const LuaFunction>(kMemberMethods),
          std::span<const LuaFunction>(kEnemyMethods),
          std::span<const LuaFunction>(kDamageMethods),
          std::span<const LuaFunction>(kVectorMethods),
          LuaRunner::Functions(), LuaDB::RowMethods()})
      out.insert(out.end(), part.begin(), part.end());
    return out;
  }();
  return all;
}

} // namespace bd::engine
