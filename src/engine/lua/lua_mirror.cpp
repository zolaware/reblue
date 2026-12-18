/**
 * @file    engine/lua/lua_mirror.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#include "engine/lua/lua_mirror.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <sol/sol.hpp>

#include "core/logging.h"
#include "engine/db/game_tables.h"
#include "engine/lua/lua_state.h"
#include "engine/chara/player.h"
#include "engine/save/save.h"
#include "engine/script/script_man_task.h"

namespace bd::engine {

namespace {

using Int = lua_Integer;

constexpr f64 kIdMax = 4294967295.0;

bool HasRowKey(const MirrorCollection *rows) {
  return rows == &GameTables::SkillTable() ||
         rows == &GameTables::EffectTable() ||
         rows == &Player::AbilityTable() ||
         rows == &GameTables::ItemTable() ||
         rows == &ScriptManTask::EnemyZako();
}

const ModRowKey *RowKeyOf(const MirrorRecord &record) {
  const MirrorCollection *rows = record.Collection();
  if (rows == &GameTables::SkillTable())
    return GameTables::Get().SessionRow(ModTable::kSkill, record.Id());
  if (rows == &GameTables::EffectTable())
    return GameTables::Get().SessionRow(ModTable::kEffect, record.Id());
  if (rows == &Player::AbilityTable())
    return Player::AbilityRow(record);
  if (rows == &GameTables::ItemTable())
    return GameTables::Get().ItemRow(record.Id());
  if (rows == &ScriptManTask::EnemyZako())
    return GameTables::Get().EnemyRow(record.Id());
  return nullptr;
}

// methods holds the collection's own closures, which name it in their
// messages.
struct LuaCollection {
  const MirrorCollection *rows = nullptr;
  void (*add)(lua_State *L, int definition) = nullptr;
  sol::table methods;
};

sol::object RecordObject(lua_State *L, const MirrorRecord &record) {
  return record ? sol::make_object(L, record) : Nil(L);
}

sol::table RecordArray(lua_State *L, const std::vector<MirrorRecord> &records) {
  sol::table out = sol::state_view(L).create_table(
      static_cast<int>(records.size()), 0);
  Int n = 0;
  for (const MirrorRecord &record : records)
    out[++n] = record;
  return out;
}

sol::object ElementObject(lua_State *L, u32 va, const MirrorField &field);

sol::object StructObject(lua_State *L, u32 va, const MirrorType &type) {
  sol::table out = sol::state_view(L).create_table();
  for (const MirrorField &field : type.fields) {
    const u32 at = va + field.offset;
    if (field.count == 1) {
      out[field.lua] = ElementObject(L, at, field);
      continue;
    }
    sol::table elements = sol::state_view(L).create_table();
    for (u32 i = 0; i < field.count; ++i)
      elements[static_cast<Int>(i) + 1] =
          ElementObject(L, at + i * MirrorCollection::ElementSize(field), field);
    out[field.lua] = elements;
  }
  return out;
}

sol::object ElementObject(lua_State *L, u32 va, const MirrorField &field) {
  if (field.kind == MirrorKind::kStruct)
    return field.element ? StructObject(L, va, *field.element) : Nil(L);
  if (MirrorCollection::IsText(field.kind)) {
    std::optional<std::string> text = MirrorCollection::TextAt(va, field);
    return text ? sol::make_object(L, std::move(*text)) : Nil(L);
  }
  const std::optional<f64> number = MirrorCollection::NumberAt(va, field.kind);
  if (!number)
    return Nil(L);
  if (field.kind == MirrorKind::kF32)
    return sol::make_object(L, *number);
  return sol::make_object(L, static_cast<Int>(*number));
}

sol::object FieldObject(lua_State *L, u32 record, const MirrorField &field) {
  const u32 va = record + field.offset;
  if (field.count == 1)
    return ElementObject(L, va, field);
  sol::table out = sol::state_view(L).create_table();
  for (u32 i = 0; i < field.count; ++i)
    out[static_cast<Int>(i) + 1] =
        ElementObject(L, va + i * MirrorCollection::ElementSize(field), field);
  return out;
}

constexpr LuaField kEnemyBaseRead{
    .name = "base",
    .type = FieldType::kWhole,
    .text = "The stock zako row that a variant from db.enemy_zako:Add "
            "copies. nil for a stock row."};

const LuaField *RowReadNamed(const MirrorCollection *rows,
                             std::string_view name) {
  if (rows == &GameTables::SkillTable())
    return SkillScriptRead().name == name ? &SkillScriptRead() : nullptr;
  if (rows == &ScriptManTask::EnemyZako())
    return kEnemyBaseRead.name == name ? &kEnemyBaseRead : nullptr;
  if (rows != &GameTables::EffectTable())
    return nullptr;
  for (const LuaField &read : EffectReadFields())
    if (read.name == name)
      return &read;
  return nullptr;
}

sol::object RowRead(lua_State *L, const MirrorRecord &record,
                    std::string_view name) {
  if (record.Collection() == &GameTables::SkillTable())
    return SkillRowScript(L, record);
  if (record.Collection() == &ScriptManTask::EnemyZako()) {
    const std::optional<u32> base = GameTables::Get().EnemyBase(record.Id());
    return base ? sol::make_object(L, static_cast<Int>(*base)) : Nil(L);
  }
  return EffectRowField(L, record, name);
}

struct ReadMatch {
  std::string name;
  sol::object value;
};

bool ReadEquals(const sol::object &got, const sol::object &wanted) {
  if (wanted.is<EnumMember>()) {
    if (!got.is<EnumMember>())
      return false;
    const EnumMember &a = got.as<EnumMember &>();
    const EnumMember &b = wanted.as<EnumMember &>();
    return a.set == b.set && a.value == b.value;
  }
  if (wanted.get_type() == sol::type::boolean)
    return got.get_type() == sol::type::boolean &&
           got.as<bool>() == wanted.as<bool>();
  return got.get_type() == sol::type::number &&
         got.as<f64>() == wanted.as<f64>();
}

sol::object RecordIndex(const MirrorRecord &record, sol::object key,
                        sol::this_state ts) {
  const MirrorCollection *collection = record.Collection();
  if (!collection || key.get_type() != sol::type::string)
    return Nil(ts.L);
  const std::string name = key.as<std::string>();
  const MirrorType &type = collection->Type();
  const MirrorField *field = type.Field(name);
  const MirrorComputed *computed =
      field ? nullptr : collection->Computed(name);
  const bool keyed = name == "key" && HasRowKey(collection);
  const bool rowRead = !field && !computed && RowReadNamed(collection, name);
  if (!field && !computed && name != "id" && !keyed && !rowRead)
    Raise(ts.L, std::format("'{}' is not a field of {}", name, type.lua));
  const u32 address = record.Address();
  if (!address)
    return Nil(ts.L);
  if (field)
    return FieldObject(ts.L, address, *field);
  if (rowRead)
    return RowRead(ts.L, record, name);
  if (computed && computed->number) {
    const std::optional<u32> number = computed->number(record);
    return number ? sol::make_object(ts.L, static_cast<Int>(*number))
                  : Nil(ts.L);
  }
  if (computed) {
    std::optional<std::string> text = computed->text(record);
    return text ? sol::make_object(ts.L, std::move(*text)) : Nil(ts.L);
  }
  if (keyed) {
    const ModRowKey *row = RowKeyOf(record);
    return row ? sol::make_object(ts.L, row->Text()) : Nil(ts.L);
  }
  if (collection->TextKeyed())
    return sol::make_object(ts.L, record.Key());
  if (!record.HasId())
    return Nil(ts.L);
  return sol::make_object(ts.L, static_cast<Int>(record.Id()));
}

void RecordNewIndex(const MirrorRecord &record, sol::object key, sol::object,
                    sol::this_state ts) {
  const MirrorCollection *collection = record.Collection();
  Raise(ts.L, std::format("{} of {} is read only",
                          key.get_type() == sol::type::string
                              ? key.as<std::string>()
                              : std::string("a field"),
                          collection ? collection->Type().lua
                                     : std::string_view("a record")));
}

std::vector<MirrorMatch> Matches(lua_State *L, const MirrorCollection &rows,
                                 const sol::table &filter,
                                 std::vector<ReadMatch> &reads) {
  const MirrorType &type = rows.Type();
  std::vector<MirrorMatch> matches;
  for (const auto &entry : filter) {
    const sol::object &key = entry.first;
    const sol::object &value = entry.second;
    if (key.get_type() != sol::type::string)
      Raise(L, std::format("a filter on {} takes field names as its keys",
                           type.lua));
    const std::string name = key.as<std::string>();
    const MirrorField *field = type.Field(name);
    const MirrorComputed *computed = field ? nullptr : rows.Computed(name);
    const LuaField *read =
        field || computed ? nullptr : RowReadNamed(&rows, name);
    if (read) {
      const bool member = read->set && value.is<EnumMember>() &&
                          value.as<EnumMember &>().set == read->set->name;
      const bool truth = !read->set && read->type == FieldType::kAny &&
                         value.get_type() == sol::type::boolean;
      const bool number = !read->set && read->type != FieldType::kAny &&
                          value.get_type() == sol::type::number;
      if (!member && !truth && !number)
        Raise(L, std::format("'{}' of {} is matched with {}", name, type.lua,
                             read->set ? "a member of " + read->set->Prefix()
                             : read->type == FieldType::kAny
                                 ? std::string("true or false")
                                 : std::string("a number")));
      reads.push_back({name, value});
      continue;
    }
    if (!field && !computed && name != "id")
      Raise(L, std::format("'{}' is not a field of {}", name, type.lua));
    MirrorMatch match;
    match.field = field;
    match.computed = computed;
    if (field && !MirrorCollection::IsScalar(*field)) {
      Raise(L, std::format("'{}' of {} is not a single value and cannot be "
                           "matched",
                           name, type.lua));
    } else if (computed ? !computed->number
                        : field ? MirrorCollection::IsText(field->kind)
                                : rows.TextKeyed()) {
      if (value.get_type() != sol::type::string)
        Raise(L, std::format("'{}' of {} is matched with text", name,
                             type.lua));
      match.text = value.as<std::string>();
    } else {
      if (value.get_type() != sol::type::number)
        Raise(L, std::format("'{}' of {} is matched with a number", name,
                             type.lua));
      match.number = value.as<f64>();
    }
    matches.push_back(std::move(match));
  }
  return matches;
}

bool Truthy(const sol::object &value) {
  const sol::type type = value.get_type();
  if (type == sol::type::none || type == sol::type::lua_nil)
    return false;
  return type != sol::type::boolean || value.as<bool>();
}

bool Passes(lua_State *L, const MirrorCollection &rows,
            const sol::protected_function &predicate,
            const MirrorRecord &record) {
  sol::protected_function_result result = predicate(record);
  if (!result.valid()) {
    const sol::error error = result;
    const std::string what = error.what();
    Raise(L, what.empty()
                 ? std::format("the filter function of {} raised a value "
                               "that is not text",
                               rows.Lua())
                 : what);
  }
  return Truthy(result.get<sol::object>());
}

std::vector<MirrorRecord> Filtered(lua_State *L, const MirrorCollection &rows,
                                   const sol::object &filter, bool firstOnly) {
  if (filter.get_type() == sol::type::table) {
    std::vector<ReadMatch> reads;
    const std::vector<MirrorMatch> matches =
        Matches(L, rows, filter.as<sol::table>(), reads);
    std::vector<MirrorRecord> out;
    if (reads.empty()) {
      if (!firstOnly)
        return rows.Where(matches);
      if (MirrorRecord record = rows.First(matches))
        out.push_back(std::move(record));
      return out;
    }
    for (MirrorRecord &record : rows.Where(matches)) {
      if (!std::all_of(reads.begin(), reads.end(),
                       [&](const ReadMatch &read) {
                         return ReadEquals(RowRead(L, record, read.name),
                                           read.value);
                       }))
        continue;
      out.push_back(std::move(record));
      if (firstOnly)
        break;
    }
    return out;
  }
  if (filter.get_type() != sol::type::function)
    Raise(L, LuaField::Is(LuaFunction::Running(L).Call(), "filter",
                          "a table of field values or a function"));
  const sol::protected_function predicate =
      filter.as<sol::protected_function>();
  std::vector<MirrorRecord> out;
  for (MirrorRecord &record : rows.All()) {
    if (!Passes(L, rows, predicate, record))
      continue;
    out.push_back(std::move(record));
    if (firstOnly)
      break;
  }
  return out;
}

sol::object CollectionGet(const LuaCollection &self, sol::object key,
                          sol::this_state ts) {
  const MirrorCollection &rows = *self.rows;
  if (HasRowKey(&rows)) {
    if (key.get_type() == sol::type::string) {
      const std::optional<ModRowKey> row =
          ModRowKey::Parse(key.as<std::string>());
      if (!row)
        return Nil(ts.L);
      if (&rows == &Player::AbilityTable())
        return RecordObject(ts.L, Player::Ability(*row));
      if (&rows == &GameTables::ItemTable()) {
        const std::optional<u32> id = GameTables::Get().FindItemId(*row);
        return id ? RecordObject(ts.L, rows.Get(*id)) : Nil(ts.L);
      }
      if (&rows == &ScriptManTask::EnemyZako()) {
        const std::optional<u32> id = GameTables::Get().FindEnemyId(*row);
        return id ? RecordObject(ts.L, rows.Get(*id)) : Nil(ts.L);
      }
      const ModTable table = &rows == &GameTables::SkillTable()
                                 ? ModTable::kSkill
                                 : ModTable::kEffect;
      const std::optional<u32> number =
          GameTables::Get().FindSessionNumber(table, *row);
      return number ? RecordObject(ts.L, rows.Get(*number)) : Nil(ts.L);
    }
    if (key.get_type() != sol::type::number)
      return Nil(ts.L);
  }
  if (rows.TextKeyed())
    return RecordObject(ts.L, rows.Get(key.as<std::string>()));
  const f64 id = key.as<f64>();
  if (id != std::floor(id) || id < 0 || id > kIdMax)
    return Nil(ts.L);
  return RecordObject(ts.L, rows.Get(static_cast<u32>(id)));
}

sol::object CollectionFind(const LuaCollection &self, sol::object name,
                           sol::this_state ts) {
  const MirrorCollection &rows = *self.rows;
  if (!rows.Named())
    Raise(ts.L, std::format("{} has no name field to find by", rows.Lua()));
  return RecordObject(ts.L, rows.Find(name.as<std::string>()));
}

sol::table CollectionWhere(const LuaCollection &self, sol::object filter,
                           sol::this_state ts) {
  return RecordArray(ts.L, Filtered(ts.L, *self.rows, filter, false));
}

sol::object CollectionFirst(const LuaCollection &self, sol::object filter,
                            sol::this_state ts) {
  const std::vector<MirrorRecord> found =
      Filtered(ts.L, *self.rows, filter, true);
  return found.empty() ? Nil(ts.L) : RecordObject(ts.L, found.front());
}

sol::table CollectionRows(const LuaCollection &self, sol::this_state ts) {
  return RecordArray(ts.L, self.rows->All());
}

sol::table CollectionBuiltInRows(const LuaCollection &self,
                                 sol::this_state ts) {
  return RecordArray(ts.L, self.rows->RowsWithNoId());
}

sol::object CollectionAdd(const LuaCollection &self, sol::object definition,
                          sol::this_state ts) {
  lua_State *L = ts.L;
  if (definition.get_type() != sol::type::table)
    Raise(L, std::format("Add on {} takes a table of fields",
                         self.rows->Lua()));
  definition.push(L);
  self.add(L, lua_gettop(L));
  sol::object added = sol::stack::pop<sol::object>(L);
  lua_pop(L, 1);
  return added;
}

Int CollectionCount(const LuaCollection &self) {
  return static_cast<Int>(self.rows->Size());
}

sol::object CollectionIndex(const LuaCollection &self, sol::object key) {
  return self.methods.get<sol::object>(key);
}

constexpr std::array<LuaField, 1> kTextKeyArgs{{
    {.name = "key",
     .type = FieldType::kText,
     .required = true,
     .text = "The text key of the row."},
}};
constexpr std::array<LuaField, 1> kNumberKeyArgs{{
    {.name = "id",
     .type = FieldType::kNumber,
     .required = true,
     .text = "The id of the row. 0 or more."},
}};
constexpr std::array<LuaField, 1> kAddedKeyArgs{{
    {.name = "id",
     .type = FieldType::kAny,
     .required = true,
     .text = "The id of the row. A row a mod added can be given by its key "
             "instead, as 'mod id:key'."},
}};
constexpr std::array<LuaField, 1> kFindArgs{{
    {.name = "name",
     .type = FieldType::kText,
     .required = true,
     .text = "The name of the row, ignoring case."},
}};
constexpr std::array<LuaField, 1> kFilterArgs{{
    {.name = "filter",
     .type = FieldType::kAny,
     .required = true,
     .text = "The filter. A table of field values that a matching row "
             "equals, or a function that receives a row and returns true for a "
             "match."},
}};
constexpr std::array<LuaReturn, 1> kGetReturns{{
    {"DBRow?", "The row, or nil when the collection has no such row."},
}};
constexpr std::array<LuaReturn, 1> kFindReturns{{
    {"DBRow?", "The first row with that name, or nil when there is none."},
}};
constexpr std::array<LuaReturn, 1> kWhereReturns{{
    {"table", "A list of DBRow. Empty when no row matches."},
}};
constexpr std::array<LuaReturn, 1> kFirstReturns{{
    {"DBRow?", "The first matching row, or nil when no row matches."},
}};
constexpr std::array<LuaReturn, 1> kRowsReturns{{
    {"table", "A list of DBRow."},
}};
constexpr std::array<LuaReturn, 1> kAddReturns{{
    {"table",
     "A table that names the added row. Its fields depend on the "
     "collection. A key field, when present, is 'mod id:key'."},
}};
constexpr std::array<LuaReturn, 1> kBuiltInRowsReturns{{
    {"table", "A list of DBRow in pool order. Each row is read-only, and "
              "its id is nil."},
}};
constexpr std::array<LuaReturn, 1> kCountReturns{{
    {"number", "The number of rows in the collection."},
}};

struct CollectionFunctions {
  std::string owner;
  std::vector<LuaFunction> functions;
};

// One set of entries per collection, kept for the life of the process, since
// a closure holds its entry by address.
std::span<const LuaFunction> FunctionsOf(const MirrorCollection &rows) {
  static std::map<const MirrorCollection *, std::unique_ptr<CollectionFunctions>>
      made;
  std::unique_ptr<CollectionFunctions> &entry = made[&rows];
  if (!entry) {
    entry = std::make_unique<CollectionFunctions>();
    entry->owner = std::format("db.{}", rows.Lua());
    const std::string_view owner = entry->owner;
    const auto method = [owner](std::string_view name,
                                std::span<const LuaField> args,
                                lua_CFunction call,
                                std::span<const LuaReturn> returns,
                                const char *text) {
      return LuaFunction{LuaKind::kMethod, owner, name,
                         args,             call,  returns,
                         text};
    };
    entry->functions = {
        method("Get",
               rows.TextKeyed()    ? std::span<const LuaField>(kTextKeyArgs)
               : HasRowKey(&rows) ? std::span<const LuaField>(kAddedKeyArgs)
                                  : std::span<const LuaField>(kNumberKeyArgs),
               &LuaBody<&CollectionGet>, kGetReturns,
               "Returns the row with the given key or id."),
        method("Find", kFindArgs, &LuaBody<&CollectionFind>, kFindReturns,
               "Returns the first row with the given name. Raises an error "
               "when the collection has no name field."),
        method("Where", kFilterArgs, &LuaBody<&CollectionWhere>,
               kWhereReturns, "Returns every row that matches the filter."),
        method("First", kFilterArgs, &LuaBody<&CollectionFirst>,
               kFirstReturns, "Returns the first row that matches the filter."),
        method("GetRows", {}, &LuaBody<&CollectionRows>, kRowsReturns,
               "Returns every row of the collection."),
        method("GetCount", {}, &LuaBody<&CollectionCount>, kCountReturns,
               "Returns the number of rows in the collection."),
    };
    if (&rows == &GameTables::EffectTable())
      entry->functions.push_back(method(
          "GetBuiltInRows", {}, &LuaBody<&CollectionBuiltInRows>,
          kBuiltInRowsReturns,
          "Returns the built-in effect rows. The game adds them to the "
          "effect table. GetRows, Where, First, Get, GetCount and the length "
          "operator exclude them."));
    for (const LuaDB::Addable &addable : LuaDB::Addables()) {
      if (addable.collection != &rows)
        continue;
      if (!ModRowSwap::Lists(rows)) {
        REXBD_ERROR("db.{}: Add is off, the save block locations of its "
                    "numbers are not listed",
                    rows.Lua());
        continue;
      }
      entry->functions.push_back(
          method("Add", addable.args, &LuaBody<&CollectionAdd>, kAddReturns,
                 "Adds a row built from a table of fields."));
    }
  }
  return entry->functions;
}

bool RecordValid(const MirrorRecord &record) { return record.Address() != 0; }

constexpr std::array<LuaReturn, 1> kRecordValidReturns{{
    {"boolean", "True while the row exists."},
}};

constexpr std::array<LuaFunction, 1> kRecordMethods{{
    {.kind = LuaKind::kMethod,
     .owner = "DBRow",
     .name = "IsValid",
     .call = &LuaBody<&RecordValid>,
     .returns = kRecordValidReturns,
     .text = "Reports whether the row exists."},
}};

} // namespace

void LuaDB::Bind(lua_State *L,
                 std::span<const MirrorCollection *const> collections,
                 Mode mode) {
  sol::state_view lua(L);

  sol::usertype<MirrorRecord> row = lua.new_usertype<MirrorRecord>(
      "DBRow", sol::no_constructor, sol::meta_function::index, &RecordIndex,
      sol::meta_function::new_index, &RecordNewIndex,
      sol::meta_function::equal_to,
      [](const MirrorRecord &a, const MirrorRecord &b) {
        const u32 address = a.Address();
        return address != 0 && a.Collection() == b.Collection() &&
               address == b.Address();
      });
  BindMethods(row, kRecordMethods);

  lua.new_usertype<LuaCollection>(
      "DBTable", sol::no_constructor,
      sol::meta_function::index, &CollectionIndex,
      sol::meta_function::length,
      [](const LuaCollection &self) {
        return static_cast<Int>(self.rows->Size());
      });

  sol::table db = lua.create_table();
  for (const MirrorCollection *collection : collections) {
    LuaCollection bound{collection};
    for (const Addable &addable : Addables())
      if (addable.collection == collection)
        bound.add = mode == Mode::kCapture ? addable.capture : addable.run;
    bound.methods = lua.create_table();
    LuaFunction::Bind(bound.methods, FunctionsOf(*collection));
    db[collection->Lua()] = bound;
  }
  lua["db"] = db;
}

std::span<const LuaFunction> LuaDB::Methods(const MirrorCollection &rows) {
  return FunctionsOf(rows);
}

std::span<const LuaFunction> LuaDB::RowMethods() { return kRecordMethods; }

} // namespace bd::engine
