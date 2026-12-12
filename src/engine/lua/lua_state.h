/**
 * @file    engine/lua/lua_state.h
 * @brief   The state libraries a mod's script sees: party, battle,
 *          inventory, bgm, sound, game and the enum constants, each returning
 *          handles or plain values copied at the call.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#pragma once

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <rex/types.h>
#include <sol/sol.hpp>

#include "engine/chara/chara.h"
#include "engine/mirror.h"
#include "engine/script/script.h"

namespace bd::engine {

// Registry key of the pointer to the owner of the run or handler in progress.
inline constexpr const char *kLuaRunOwnerKey = "reblue.run_owner";

[[noreturn]] void Raise(lua_State *L, const std::string &message);

inline constexpr const char *kLuaRefusalKey = "reblue.refusal";
inline constexpr const char *kLuaRefusalSitesKey = "reblue.refusal_sites";

inline constexpr std::string_view kLuaNeedsSave = "works while a save is in play";
inline constexpr std::string_view kLuaNeedsMap = "works while a map is loaded";
inline constexpr std::string_view kLuaNeedsBattle = "works during a battle";

void Refuse(lua_State *L, std::string_view reason);

template <typename T> T Refuse(lua_State *L, std::string_view reason, T fail) {
  Refuse(L, reason);
  return fail;
}

sol::object Nil(lua_State *L);

// A Lua number with no fraction from min to max, empty for anything else.
std::optional<i64> Whole(const sol::object &value, i64 min, i64 max);

// The id a script names a row of rows with: the row itself, or a whole number
// from min to max. Empty for anything else.
std::optional<u32> IdOf(const sol::object &value, const MirrorCollection &rows,
                        i64 min, i64 max);

// Registry key of the mod folder the state was bound for.
inline constexpr const char *kLuaFolderKey = "reblue.owner";

// The mod folder the state was bound for.
std::string LuaFolder(lua_State *L);

inline constexpr const char *kLuaModIdKey = "reblue.mod_id";

std::string LuaModId(lua_State *L);

std::optional<size_t> LuaAddedRowType(lua_State *L, int index);
void LuaSetAddedRow(lua_State *L, int index, size_t type);

enum class LuaKind : u8 { kFunction, kMethod };

enum class LuaCallout : u32 {
  kInfo = 1 << 0,
  kWarning = 1 << 1,
  kDeprecated = 1 << 2,
  kInternal = 1 << 3,
};

} // namespace bd::engine

template <>
inline constexpr bool rex::is_flags_enum<bd::engine::LuaCallout> = true;

namespace bd::engine {

struct LuaReturn {
  const char *type;
  const char *text;
  // The LuaStruct a returned table is.
  std::string_view table = {};
};

inline constexpr const char *kLuaPositionText = "Vector or table";
inline constexpr const char *kLuaPositionType =
    "Vector|number[]|{x:number,y:number,z:number}";
inline constexpr const char *kLuaModelText = "string, integer or DBRow";
inline constexpr const char *kLuaModelType = "string|integer|DBRow";
inline constexpr const char *kLuaHandleIdText =
    "string, Entity, Model, Member or Enemy";
inline constexpr const char *kLuaHandleIdType =
    "string|Entity|Model|Member|Enemy";
inline constexpr const char *kLuaEntityText = "Entity or integer";
inline constexpr const char *kLuaEntityType = "Entity|integer";

// Every LuaStruct of the Lua API.
std::span<const LuaStruct> LuaStructs();

// One function of a library, or one method of an object, with its arguments
// described. Its closure checks each argument against args, raising
// the messages LuaField words, and then runs call. A method's self is not in
// args.
struct LuaFunction {
  LuaKind kind = LuaKind::kFunction;
  std::string_view owner; // "party", "db.skill", empty for a global
  std::string_view name;  // "GetLowestHP"
  std::span<const LuaField> args;
  lua_CFunction call = nullptr;
  std::span<const LuaReturn> returns;
  const char *text = nullptr;
  LuaCallout callouts = {};
  const char *calloutText = nullptr;
  const char *added = nullptr;

  // "party.GetLowestHP", "db.skill:Add"
  std::string Call() const;

  // Pushes the closure. The entry must outlive the state.
  void Push(lua_State *L) const;

  // Sets each entry on the table under its name.
  static void Bind(sol::table table, std::span<const LuaFunction> functions);

  // The entry whose closure is running, for a call that words its own
  // message.
  static const LuaFunction &Running(lua_State *L);
};

// Every LuaFunction of the Lua API except the methods of the db collections.
std::span<const LuaFunction> LuaFunctions();

std::span<const LuaField> LuaGlobalValues();

struct LuaOperator {
  const char *expression;
  const char *result;
  const char *text;
  const char *luaName = nullptr;
  const char *luaOperand = nullptr;
};

struct LuaClass {
  std::string_view name;
  std::span<const LuaFunction> constructors;
  std::span<const LuaField> fields;
  std::span<const LuaOperator> operators;
};

std::span<const LuaClass> LuaClasses();

// The lua_CFunction sol builds for a plain function.
template <auto Fn> int LuaBody(lua_State *L) {
  return sol::c_call<decltype(Fn), Fn>(L);
}

// Sets each method on the usertype under its name. A usertype with a base
// holds only its own methods, and the base holds the rest.
template <typename T>
void BindMethods(sol::usertype<T> &type,
                 std::span<const LuaFunction> methods) {
  lua_State *L = type.lua_state();
  for (const LuaFunction &method : methods) {
    method.Push(L);
    type.set(std::string(method.name), sol::stack::pop<sol::object>(L));
  }
}

// One value of an enum set. Two members are equal when they name the
// same value of the same set.
struct EnumMember {
  static EnumMember Of(const EnumSet &set, const EnumEntry &entry);

  std::string set;
  u32 value = 0;
  std::string name;
};

// How a script's print shows a member: ATTRIBUTE_FIRE (2).
std::string EnumMemberText(const EnumMember &member);

// Adds party, battle, inventory, bgm, sound, db, game, the enum constants and
// map.GetInfo. map must exist already.
void BindStateLibraries(sol::state_view lua);

struct SkillCapture;

// Adds the enum constants, and db with its read methods and a skill:Add that
// reads its definition with every issue collected and appends it to calls
// instead of adding it. Every other add raises. calls must outlive the state.
void BindSkillFileLibraries(sol::state_view lua,
                            std::vector<SkillCapture> &calls);

// The item id an argument names: an ITEM_ member, a db.item row or a whole
// number. Empty
// for anything else. The ids are not checked against the item table.
std::optional<lua_Integer> ItemIdAt(lua_State *L, int index);

// bdShopDataLoad reads the shop number from the second word of shop_open.
std::optional<u32> ShopNumberAt(lua_State *L, int index);

// The id of a zako variant an argument names: what db.enemy_zako:Add
// returned or its 'mod id:key' text. Empty for anything else.
std::optional<u32> AddedEnemyId(const sol::object &value);

// What the loader stores in an effect row differs from the file: the type
// and, for a status, state, ability, flag, removes, swap, removal, row,
// counter, class or race row, the param are the engine's own numbers. These
// read a stored number as the enum member the file and the Lua API call it,
// followed by the file number, and are empty for a number
// the loader maps nothing to. The ability param is the engine's ability code
// and reads as its keyword.
std::string EngineEffectTypeLabel(u32 engineType);
std::string EngineEffectParamLabel(u32 engineType, u32 engineParam);

std::span<const LuaField> EffectReadFields();
sol::object EffectRowField(lua_State *L, const MirrorRecord &row,
                           std::string_view name);

const LuaField &SkillScriptRead();
sol::object SkillRowScript(lua_State *L, const MirrorRecord &row);

struct LuaVector {
  f32 x = 0;
  f32 y = 0;
  f32 z = 0;

  static void Bind(sol::state_view lua);
  static void Push(lua_State *L, const Vec3 &v);
  static Vec3 Read(lua_State *L, const sol::object &value,
                   std::string_view call, std::string_view what);
};

struct LuaHandles {
  static bool IsValid(lua_State *L, const sol::object &value);
};

// The fields every map table carries: name, category, area, sub.
sol::table MapTable(sol::state_view lua, const Script &script);
sol::table MapTable(sol::state_view lua, u32 category, u32 combinedNum);

void PushSaveInfo(lua_State *L);

class PlyTask;
class EneTask;

enum class LuaCharaKind : u8 { kPlayer, kEnemy, kBattle };

struct LuaChara {
  u32 address = 0;
  u64 uid = 0;
  LuaCharaKind kind = LuaCharaKind::kPlayer;

  Chara Resolve() const;
};

struct LuaMember : LuaChara {
  u32 slotId = 0;
};

struct LuaEnemy : LuaChara {};

void PushMember(lua_State *L, const PlyTask &task);
void PushEnemy(lua_State *L, const EneTask &task);
void PushChara(lua_State *L, const Chara &chara);

} // namespace bd::engine
