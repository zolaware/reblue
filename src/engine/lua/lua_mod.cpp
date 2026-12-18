/**
 * @file    engine/lua/lua_mod.cpp
 * @brief   One mod's Lua scripts: a sandboxed state, the libraries it sees,
 *          and the event handlers it registered.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#include "engine/lua/lua_mod.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <format>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <system_error>
#include <tuple>
#include <utility>
#include <vector>

#include <rex/platform/file.h>
#include <rex/string/text.h>
#include <sol/sol.hpp>

#include "core/build_info.h"
#include "core/logging.h"
#include "core/parse.h"
#include "engine/chara/player.h"
#include "engine/events.h"
#include "engine/graphics/frame_clock.h"
#include "engine/lua/lua_events.h"
#include "engine/lua/lua_map.h"
#include "engine/lua/lua_models.h"
#include "engine/lua/lua_mods.h"
#include "engine/lua/lua_runner.h"
#include "engine/lua/lua_state.h"
#include "engine/script/script.h"
#include "engine/script/script_man_task.h"

namespace bd::engine {

namespace {

// The cap a script is held to, checked between instructions where raising is
// always safe. The allocator itself refuses only at the hard cap, so the host
// side of a call has room to build a payload for a mod sitting at its limit.
constexpr size_t kMemoryCap = 64u * 1024u * 1024u;
constexpr size_t kMemoryHardCap = 2 * kMemoryCap;
constexpr const char *kBudgetSpent = "instruction budget exceeded";
constexpr const char *kMemorySpent = "memory limit exceeded";
constexpr u64 kInstructionBudget = 10'000'000;
constexpr int kHookInterval = 1000;
// Once a limit is spent the hook fires on every instruction, so a pcall in
// the script cannot outrun it.
constexpr int kHookIntervalTripped = 1;
constexpr const char *kForeignYield =
    "coroutine.yield is not available in an entry function";
constexpr char kYieldTag = 0;

constexpr std::string_view kUTF8BOM = "\xEF\xBB\xBF";

std::optional<std::string> ReadText(const std::filesystem::path &path) {
  const auto bytes = rex::platform::ReadHostFile(path);
  if (!bytes)
    return std::nullopt;
  return LuaMod::ModText(*bytes);
}

std::string Join(lua_State *L, const sol::variadic_args &args) {
  std::string out;
  for (int i = args.stack_index(); i <= args.top(); ++i) {
    size_t len = 0;
    const char *s = luaL_tolstring(L, i, &len);
    if (!out.empty())
      out += '\t';
    out.append(s, len);
    lua_pop(L, 1);
  }
  return out;
}

void LogInfo(sol::this_state ts, sol::variadic_args args) {
  REXBD_INFO("lua [{}] {}", LuaFolder(ts.L), Join(ts.L, args));
}

void LogWarn(sol::this_state ts, sol::variadic_args args) {
  REXBD_WARN("lua [{}] {}", LuaFolder(ts.L), Join(ts.L, args));
}

void LogError(sol::this_state ts, sol::variadic_args args) {
  REXBD_ERROR("lua [{}] {}", LuaFolder(ts.L), Join(ts.L, args));
}

constexpr std::string_view kVersionGlobal = "VERSION";

constexpr std::array<LuaField, 1> kGlobalValues{{
    {.name = kVersionGlobal,
     .type = FieldType::kText,
     .text = "The reblue version, such as 1.4.1."},
}};

constexpr std::array<LuaField, 1> kLogArgs{{
    {.name = "...",
     .type = FieldType::kAny,
     .text = "The values to write."},
}};

constexpr std::array<LuaFunction, 3> kLogFunctions{{
    {.owner = "log",
     .name = "Info",
     .args = kLogArgs,
     .call = &LuaBody<&LogInfo>,
     .text = "Writes the arguments to the log at info level, with the mod "
             "folder name. Each argument is converted to text, and tabs "
             "separate them."},
    {.owner = "log",
     .name = "Warn",
     .args = kLogArgs,
     .call = &LuaBody<&LogWarn>,
     .text = "Writes the arguments to the log at warning level, with the mod "
             "folder name. Each argument is converted to text, and tabs "
             "separate them."},
    {.owner = "log",
     .name = "Error",
     .args = kLogArgs,
     .call = &LuaBody<&LogError>,
     .text = "Writes the arguments to the log at error level, with the mod "
             "folder name. Each argument is converted to text, and tabs "
             "separate them."},
}};

std::string TopMessage(lua_State *L) {
  const char *s = lua_tostring(L, -1);
  return s ? s : "(error object is not a string)";
}

// Text chunks only, whatever mode the caller names: a precompiled chunk
// skips the bytecode verifier Lua no longer ships.
std::tuple<sol::object, sol::object>
LoadChunk(sol::this_state ts, sol::object chunk,
          sol::optional<std::string> name, sol::object, sol::object env) {
  lua_State *L = ts.L;
  if (!chunk.is<std::string>())
    return {sol::make_object(L, sol::lua_nil),
            sol::make_object(L, "load takes a string of Lua source")};
  const std::string text = chunk.as<std::string>();
  const std::string chunkName = name.value_or("=(load)");
  if (luaL_loadbufferx(L, text.data(), text.size(), chunkName.c_str(), "t") !=
      LUA_OK) {
    std::string message = TopMessage(L);
    lua_pop(L, 1);
    return {sol::make_object(L, sol::lua_nil), sol::make_object(L, message)};
  }
  if (env.valid() && !env.is<sol::lua_nil_t>()) {
    env.push(L);
    if (!lua_setupvalue(L, -2, 1))
      lua_pop(L, 1);
  }
  sol::object fn = sol::stack::pop<sol::object>(L);
  return {fn, sol::make_object(L, sol::lua_nil)};
}

bool IsValidValue(sol::this_state ts, sol::object value) {
  return LuaHandles::IsValid(ts.L, value);
}

constexpr std::array<LuaField, 4> kLoadArgs{{
    {.name = "chunk",
     .type = FieldType::kAny,
     .required = true,
     .text = "The Lua source text."},
    {.name = "chunkname",
     .type = FieldType::kText,
     .fallback = "=(load)",
     .lenient = true,
     .text = "The chunk name shown in error messages."},
    {.name = "mode",
     .type = FieldType::kAny,
     .text = "Unused. Only text chunks load."},
    {.name = "env",
     .type = FieldType::kAny,
     .text = "The value the chunk reads its globals from. nil uses the globals "
             "of the mod."},
}};
constexpr std::array<LuaField, 1> kIsValidArgs{{
    {.name = "value", .type = FieldType::kAny, .text = "The value to test."},
}};

constexpr std::array<LuaReturn, 2> kLoadReturns{{
    {"function?", "The compiled chunk, or nil when the text does not compile."},
    {"string?", "The compile error, or nil when the text compiled."},
}};
constexpr std::array<LuaReturn, 1> kIsValidReturns{{
    {"boolean", "True when the value is valid."},
}};

constexpr std::array<LuaFunction, 2> kBaseFunctions{{
    {.name = "print",
     .args = kLogArgs,
     .call = &LuaBody<&LogInfo>,
     .text = "Writes the arguments to the log at info level, with the mod "
             "folder name. Each argument is converted to text, and tabs "
             "separate them."},
    {.name = "load",
     .args = kLoadArgs,
     .call = &LuaBody<&LoadChunk>,
     .returns = kLoadReturns,
     .text = "Compiles Lua source text and returns it as a function."},
}};

constexpr std::array<LuaFunction, 1> kIsValidFunctions{{
    {.name = "IsValid",
     .args = kIsValidArgs,
     .call = &LuaBody<&IsValidValue>,
     .returns = kIsValidReturns,
     .text = "Reports whether a value is valid. A handle is valid while its "
             "object exists. nil and false are not valid, and any other value "
             "is valid."},
}};

bool IsModuleName(std::string_view name) {
  size_t start = 0;
  while (true) {
    const size_t dot = name.find('.', start);
    const std::string_view segment = name.substr(
        start, dot == std::string_view::npos ? dot : dot - start);
    if (segment.empty() || rex::platform::IsDeviceName(segment))
      return false;
    for (char c : segment) {
      const bool word = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                        (c >= '0' && c <= '9') || c == '_';
      if (!word)
        return false;
    }
    if (dot == std::string_view::npos)
      return true;
    start = dot + 1;
  }
}

constexpr std::string_view kTracebackStart = "\nstack traceback:";

std::string KeyText(const sol::object &key) {
  return key.get_type() == sol::type::string ? key.as<std::string>()
                                             : std::string("?");
}

std::string CaptureRefusal(std::string_view what) {
  return std::format("{} is not available in a dev panel skill file, which "
                     "may use only db, log, print and the enum constants",
                     what);
}

// What a capture state holds in place of a library it does not bind. Reading
// a member of it or calling it raises, naming what the script asked for.
sol::table Unavailable(lua_State *L, const std::string &path) {
  sol::state_view lua(L);
  sol::table meta = lua.create_table();
  meta.set_function("__index",
                    [path](sol::this_state ts, sol::object,
                           sol::object key) -> sol::object {
                      Raise(ts.L, CaptureRefusal(path + "." + KeyText(key)));
                    });
  meta.set_function("__call",
                    [path](sol::this_state ts, sol::variadic_args) {
                      Raise(ts.L, CaptureRefusal(path));
                    });
  sol::table library = lua.create_table();
  library[sol::metatable_key] = meta;
  return library;
}

int ReturnCount(std::string_view event) {
  const LuaHook *hook = FindLuaHook(event);
  return hook ? static_cast<int>(hook->returns.size()) : 0;
}

bool IsHookEvent(std::string_view name) {
  return FindLuaHook(name) != nullptr;
}

struct HookId {
  std::string key;
  sol::main_object subject;
};

HookId ReadHookId(lua_State *L, const sol::object &value, const char *call) {
  if (value.get_type() == sol::type::string)
    return {value.as<std::string>(), sol::main_object()};
  if (!value.is<Entity>() && !value.is<ModelHandle>() &&
      !value.is<LuaMember>() && !value.is<LuaEnemy>())
    Raise(L, std::format("{} needs a string, an Entity, a Model, a Member or "
                         "an Enemy",
                         call));
  value.push(L);
  sol::main_object subject(L, -1);
  lua_pop(L, 1);
  return {std::string(), std::move(subject)};
}

bool HasSubject(const sol::main_object &subject) {
  return subject.valid() && subject.get_type() != sol::type::lua_nil;
}

bool SubjectValid(lua_State *L, const sol::main_object &subject) {
  subject.push(L);
  const sol::object value(L, -1);
  lua_pop(L, 1);
  return LuaHandles::IsValid(L, value);
}

bool SameSubject(lua_State *L, const sol::main_object &a,
                 const sol::main_object &b) {
  if (!HasSubject(a) || !HasSubject(b))
    return false;
  a.push(L);
  b.push(L);
  const bool same = lua_compare(L, -1, -2, LUA_OPEQ) != 0;
  lua_pop(L, 2);
  return same;
}

constexpr double kTickEpsilon = 1e-6;

u64 TimerTicks(lua_State *L, double seconds, const char *call) {
  if (!(seconds >= 0.0))
    Raise(L, std::format("{} needs a delay of zero or more seconds", call));
  const double ticks =
      std::min(std::ceil(seconds / kTickSeconds - kTickEpsilon), 4294967295.0);
  return std::max<u64>(1, static_cast<u64>(ticks));
}

u32 TimerRepetitions(lua_State *L, double count, const char *call) {
  if (!(count >= 0.0) || count != std::floor(count))
    Raise(L, std::format("{} needs a repetition count that is a whole number "
                         "of zero or more",
                         call));
  return static_cast<u32>(std::min(count, 4294967295.0));
}

std::string TimerName(lua_State *L, bool simple, const std::string &id,
                      const sol::main_object &subject) {
  if (simple)
    return "Simple";
  if (!HasSubject(subject))
    return id;
  subject.push(L);
  size_t length = 0;
  const char *text = luaL_tolstring(L, -1, &length);
  std::string name(text, length);
  lua_pop(L, 2);
  return name;
}

constexpr const char *kHandleIdText = "The id the timer is created under.";
constexpr const char *kEventNameText = "The event name.";

constexpr std::array<LuaField, 1> kRequireArgs{{
    {.name = "name",
     .type = FieldType::kText,
     .required = true,
     .text = "The module name. A dot separates folders."},
}};
constexpr std::array<LuaField, 3> kHookAddArgs{{
    {.name = "name",
     .type = FieldType::kText,
     .required = true,
     .text = kEventNameText},
    {.name = "id",
     .type = FieldType::kAny,
     .required = true,
     .text = "The id the function is added under. With a handle, the "
             "function receives the handle before the event arguments and no "
             "longer runs once the handle is not valid.",
     .typeText = kLuaHandleIdText,
     .luaType = kLuaHandleIdType},
    {.name = "fn",
     .type = FieldType::kFunction,
     .required = true,
     .text = "The function the event runs."},
}};
constexpr std::array<LuaField, 2> kHookRemoveArgs{{
    {.name = "name",
     .type = FieldType::kText,
     .required = true,
     .text = kEventNameText},
    {.name = "id",
     .type = FieldType::kAny,
     .required = true,
     .text = "The id the function was added under.",
     .typeText = kLuaHandleIdText,
     .luaType = kLuaHandleIdType},
}};
constexpr std::array<LuaField, 2> kHookRunArgs{{
    {.name = "name",
     .type = FieldType::kText,
     .required = true,
     .text = kEventNameText},
    {.name = "...",
     .type = FieldType::kAny,
     .text = "The values passed to each function."},
}};
constexpr std::array<LuaField, 2> kTimerSimpleArgs{{
    {.name = "delay",
     .type = FieldType::kNumber,
     .required = true,
     .text = "The delay in seconds. 0 or more. The delay rounds up to whole "
             "game ticks, at least one."},
    {.name = "fn",
     .type = FieldType::kFunction,
     .required = true,
     .text = "The function to call."},
}};
constexpr std::array<LuaField, 4> kTimerCreateArgs{{
    {.name = "id",
     .type = FieldType::kAny,
     .required = true,
     .text = kHandleIdText,
     .typeText = kLuaHandleIdText,
     .luaType = kLuaHandleIdType},
    {.name = "delay",
     .type = FieldType::kNumber,
     .required = true,
     .text = "The seconds between calls. 0 or more. The interval rounds up "
             "to whole game ticks, at least one."},
    {.name = "repetitions",
     .type = FieldType::kNumber,
     .required = true,
     .text = "The number of calls. An integer, 0 or more. 0 repeats until "
             "the timer is removed."},
    {.name = "fn",
     .type = FieldType::kFunction,
     .required = true,
     .text = "The function to call."},
}};
constexpr std::array<LuaField, 1> kTimerIdArgs{{
    {.name = "id",
     .type = FieldType::kAny,
     .required = true,
     .text = "The id the timer was created under.",
     .typeText = kLuaHandleIdText,
     .luaType = kLuaHandleIdType},
}};

constexpr std::array<LuaReturn, 1> kRequireReturns{{
    {"any", "The value the module returned, or true when it returned nil."},
}};
constexpr std::array<LuaReturn, 1> kModFolderReturns{{
    {"string", "The folder name of the mod."},
}};
constexpr std::array<LuaReturn, 1> kModIdReturns{{
    {"string",
     "The id of the mod, from mod.toml or made from its folder name. An "
     "empty string in the state of lua_run and lua_exec."},
}};
constexpr std::array<LuaReturn, 1> kModNameReturns{{
    {"string", "The name of the mod, or its folder name when it has none."},
}};
constexpr std::array<LuaReturn, 1> kModVersionReturns{{
    {"string", "The version of the mod, or an empty string when it has none."},
}};
constexpr std::array<LuaReturn, 1> kTimerActiveReturns{{
    {"boolean", "True when a timer exists under the id."},
}};
constexpr std::string_view kOwnStateOnly =
    "works in the state of a mod, not in lua_run or lua_exec";

constexpr std::array<LuaReturn, 2> kModSaveDataValidReturns{{
    {"boolean", "True when the save table can be saved as it is."},
    {"string?",
     "The reason when the table cannot be saved or the state is that of "
     "lua_run and lua_exec, such as 'bad: a function cannot be saved'."},
}};

constexpr std::array<LuaReturn, 2> kModSaveDataReturns{{
    {"table?",
     "The save table of the mod, or nil in the state of lua_run and "
     "lua_exec."},
    {"string?",
     "The reason in that state, 'mod.GetSaveData works in the state of a mod, "
     "not in lua_run or lua_exec'."},
}};

constexpr size_t kSaveDataLimit = 1024 * 1024;
constexpr size_t kSaveDataDepth = 32;

bool IsUTF8(std::string_view text) {
  constexpr std::array<u32, 5> kShortest{0, 0, 0x80, 0x800, 0x10000};
  size_t i = 0;
  while (i < text.size()) {
    const auto lead = static_cast<u8>(text[i]);
    size_t length = 0;
    u32 point = 0;
    if (lead < 0x80) {
      ++i;
      continue;
    }
    if ((lead & 0xE0) == 0xC0) {
      length = 2;
      point = lead & 0x1F;
    } else if ((lead & 0xF0) == 0xE0) {
      length = 3;
      point = lead & 0x0F;
    } else if ((lead & 0xF8) == 0xF0) {
      length = 4;
      point = lead & 0x07;
    } else {
      return false;
    }
    if (i + length > text.size())
      return false;
    for (size_t k = 1; k < length; ++k) {
      const auto next = static_cast<u8>(text[i + k]);
      if ((next & 0xC0) != 0x80)
        return false;
      point = (point << 6) | (next & 0x3F);
    }
    if (point < kShortest[length] || point > 0x10FFFF ||
        (point >= 0xD800 && point <= 0xDFFF))
      return false;
    i += length;
  }
  return true;
}

std::optional<i64> IntegerKey(std::string_view text) {
  const std::optional<i64> value = ParseNumber<i64>(text);
  if (!value || std::to_string(*value) != text)
    return std::nullopt;
  return value;
}

struct SaveEncode {
  lua_State *L = nullptr;
  std::vector<const void *> open;
  std::vector<std::string> keys;
  std::string error;

  bool Refuse(std::string_view why) {
    std::string path;
    for (const std::string &key : keys) {
      if (!path.empty() && !key.starts_with('['))
        path += '.';
      path += key;
    }
    error = path.empty() ? std::string(why) : std::format("{}: {}", path, why);
    return false;
  }
};

struct SaveTarget {
  toml::array *array = nullptr;
  toml::table *table = nullptr;
  std::string key;

  template <class V> void Put(V &&value) {
    if (array)
      array->push_back(std::forward<V>(value));
    else
      table->insert_or_assign(key, std::forward<V>(value));
  }
};

constexpr std::string_view kSaveRowKey = "$row";
constexpr std::array<std::string_view, 5> kSaveRowKinds{
    "skill", "effect", "ability", "item", "enemy"};
constexpr size_t kSaveRowItem = 3;
constexpr size_t kSaveRowEnemy = 4;

bool EncodeSaveValue(SaveEncode &e, int index, SaveTarget &target);

bool EncodeSaveEntries(SaveEncode &e, int index, toml::table &out) {
  lua_State *L = e.L;
  lua_pushnil(L);
  while (lua_next(L, index) != 0) {
    std::string key;
    if (lua_type(L, -2) == LUA_TNUMBER && lua_isinteger(L, -2)) {
      key = std::to_string(lua_tointeger(L, -2));
      e.keys.push_back("[" + key + "]");
    } else if (lua_type(L, -2) == LUA_TSTRING) {
      size_t length = 0;
      const char *text = lua_tolstring(L, -2, &length);
      key.assign(text, length);
      e.keys.push_back(key);
      if (IntegerKey(key)) {
        lua_pop(L, 2);
        return e.Refuse("a text key that reads as an integer cannot be saved");
      }
      if (!IsUTF8(key)) {
        lua_pop(L, 2);
        return e.Refuse("a text key that is not UTF-8 cannot be saved");
      }
      if (key == kSaveRowKey) {
        lua_pop(L, 2);
        return e.Refuse("a key named '$row' cannot be saved, the save table "
                        "uses it for rows");
      }
    } else {
      e.keys.push_back("[?]");
      const std::string why =
          std::format("a {} key cannot be saved", luaL_typename(L, -2));
      lua_pop(L, 2);
      return e.Refuse(why);
    }
    SaveTarget target{.table = &out, .key = std::move(key)};
    if (!EncodeSaveValue(e, lua_gettop(L), target)) {
      lua_pop(L, 2);
      return false;
    }
    e.keys.pop_back();
    lua_pop(L, 1);
  }
  return true;
}

lua_Integer SequenceLength(lua_State *L, int index) {
  lua_Integer count = 0;
  lua_Integer highest = 0;
  bool sequence = true;
  lua_pushnil(L);
  while (lua_next(L, index) != 0) {
    lua_pop(L, 1);
    ++count;
    if (!sequence)
      continue;
    if (lua_type(L, -1) != LUA_TNUMBER || !lua_isinteger(L, -1) ||
        lua_tointeger(L, -1) < 1)
      sequence = false;
    else
      highest = std::max(highest, lua_tointeger(L, -1));
  }
  return sequence && highest == count ? count : 0;
}

bool EncodeSaveTable(SaveEncode &e, int index, SaveTarget &target) {
  lua_State *L = e.L;
  const void *id = lua_topointer(L, index);
  if (std::find(e.open.begin(), e.open.end(), id) != e.open.end())
    return e.Refuse("a table that holds itself cannot be saved");
  if (e.open.size() >= kSaveDataDepth)
    return e.Refuse(std::format("tables nested deeper than {} cannot be saved",
                                kSaveDataDepth));
  luaL_checkstack(L, 4, "save data");
  e.open.push_back(id);
  bool ok = true;
  if (const lua_Integer length = SequenceLength(L, index); length > 0) {
    toml::array array;
    for (lua_Integer i = 1; i <= length && ok; ++i) {
      lua_rawgeti(L, index, i);
      e.keys.push_back(std::format("[{}]", i));
      SaveTarget item{.array = &array};
      ok = EncodeSaveValue(e, lua_gettop(L), item);
      if (ok)
        e.keys.pop_back();
      lua_pop(L, 1);
    }
    if (ok)
      target.Put(std::move(array));
  } else {
    toml::table table;
    ok = EncodeSaveEntries(e, index, table);
    if (ok)
      target.Put(std::move(table));
  }
  e.open.pop_back();
  return ok;
}

toml::table SaveRow(size_t kind) {
  toml::table row;
  row.insert(std::string(kSaveRowKey), std::string(kSaveRowKinds[kind]));
  return row;
}

bool EncodeAddedRow(SaveEncode &e, int index, SaveTarget &target, size_t kind) {
  lua_State *L = e.L;
  lua_getfield(L, index, "key");
  const bool hasKey = lua_type(L, -1) == LUA_TSTRING;
  const std::string text = hasKey ? lua_tostring(L, -1) : std::string();
  lua_pop(L, 1);
  toml::table row = SaveRow(kind);
  if (hasKey) {
    if (!ModRowKey::Parse(text))
      return e.Refuse("a row key that is not 'mod id:key' cannot be saved");
    row.insert("key", text);
    target.Put(std::move(row));
    return true;
  }
  lua_getfield(L, index, "id");
  const bool whole = lua_isinteger(L, -1) != 0;
  const i64 id = whole ? static_cast<i64>(lua_tointeger(L, -1)) : 0;
  lua_pop(L, 1);
  const bool stockEffect = kind == 1 && whole && id > 0 &&
                           !GameTables::Get()
                                .StockEffectCells(static_cast<u32>(id))
                                .empty();
  if (stockEffect) {
    row.insert("id", id);
    target.Put(std::move(row));
    return true;
  }
  return e.Refuse(kind == 1 ? "an effect with no key cannot be saved"
                            : "a row with no key cannot be saved");
}

bool EncodeRecord(SaveEncode &e, int index, SaveTarget &target) {
  lua_State *L = e.L;
  const sol::object object(L, index);
  if (!object.is<MirrorRecord>())
    return e.Refuse(
        std::format("a {} cannot be saved", luaL_typename(L, index)));
  const MirrorRecord &record = object.as<MirrorRecord &>();
  const MirrorCollection *rows = record.Collection();
  GameTables &tables = GameTables::Get();
  const bool skill = rows == &GameTables::SkillTable();
  const bool effect = rows == &GameTables::EffectTable();
  const bool ability = rows == &Player::AbilityTable();
  const bool item = rows == &GameTables::ItemTable();
  const bool enemy = rows == &ScriptManTask::EnemyZako();
  if (!skill && !effect && !ability && !item && !enemy)
    return e.Refuse(
        std::format("a {} cannot be saved", luaL_typename(L, index)));
  if (!record)
    return e.Refuse("a row that no longer exists cannot be saved");

  toml::table row = SaveRow(skill     ? 0
                            : effect  ? 1
                            : ability ? 2
                            : item    ? kSaveRowItem
                                      : kSaveRowEnemy);
  const ModRowKey *key = nullptr;
  if (skill)
    key = tables.SessionRow(ModTable::kSkill, record.Id());
  else if (effect)
    key = tables.SessionRow(ModTable::kEffect, record.Id());
  else if (item)
    key = tables.ItemRow(record.Id());
  else if (enemy)
    key = tables.EnemyRow(record.Id());
  else
    key = Player::AbilityRow(record);
  if (key) {
    row.insert("key", key->Text());
  } else if (ability) {
    const MirrorField *rankField = rows->Type().Field("rank");
    const std::optional<f64> rank =
        rankField ? MirrorCollection::NumberAt(
                        record.Address() + rankField->offset, rankField->kind)
                  : std::nullopt;
    const std::optional<u32> classId = Player::AbilityClass(record);
    if (!rank || *rank < 1 || !classId)
      return e.Refuse("an ability row with no rank cannot be saved");
    row.insert("class", static_cast<i64>(*classId));
    row.insert("rank", static_cast<i64>(*rank));
  } else if (effect && tables.StockEffectCells(record.Id()).empty()) {
    return e.Refuse("an effect with no key cannot be saved");
  } else {
    row.insert("id", static_cast<i64>(record.Id()));
  }
  target.Put(std::move(row));
  return true;
}

bool EncodeSaveValue(SaveEncode &e, int index, SaveTarget &target) {
  lua_State *L = e.L;
  switch (lua_type(L, index)) {
  case LUA_TBOOLEAN:
    target.Put(lua_toboolean(L, index) != 0);
    return true;
  case LUA_TNUMBER: {
    if (lua_isinteger(L, index)) {
      target.Put(static_cast<i64>(lua_tointeger(L, index)));
      return true;
    }
    const double value = lua_tonumber(L, index);
    if (!std::isfinite(value))
      return e.Refuse("a number that is not finite cannot be saved");
    target.Put(value);
    return true;
  }
  case LUA_TSTRING: {
    size_t length = 0;
    const char *text = lua_tolstring(L, index, &length);
    std::string value(text, length);
    if (!IsUTF8(value))
      return e.Refuse("text that is not UTF-8 cannot be saved");
    target.Put(std::move(value));
    return true;
  }
  case LUA_TTABLE:
    if (const std::optional<size_t> kind = LuaAddedRowType(L, index))
      return EncodeAddedRow(e, index, target, *kind);
    return EncodeSaveTable(e, index, target);
  case LUA_TUSERDATA:
    return EncodeRecord(e, index, target);
  default:
    return e.Refuse(
        std::format("a {} cannot be saved", luaL_typename(L, index)));
  }
}

std::optional<toml::table> EncodeSaveData(lua_State *L, int index,
                                          std::string &error) {
  SaveEncode e{.L = L};
  index = lua_absindex(L, index);
  luaL_checkstack(L, 4, "save data");
  e.open.push_back(lua_topointer(L, index));
  toml::table data;
  if (!EncodeSaveEntries(e, index, data)) {
    error = std::move(e.error);
    return std::nullopt;
  }
  std::ostringstream text;
  text << data;
  if (text.view().size() > kSaveDataLimit) {
    error = std::format("the save table is larger than {} bytes as TOML",
                        kSaveDataLimit);
    return std::nullopt;
  }
  return data;
}

bool PushRow(lua_State *L, const toml::table &row, std::string_view kind) {
  const auto found =
      std::find(kSaveRowKinds.begin(), kSaveRowKinds.end(), kind);
  if (found == kSaveRowKinds.end())
    return false;
  const size_t type = static_cast<size_t>(found - kSaveRowKinds.begin());
  const MirrorCollection &rows =
      type == 0               ? GameTables::SkillTable()
      : type == 1             ? GameTables::EffectTable()
      : type == kSaveRowItem  ? GameTables::ItemTable()
      : type == kSaveRowEnemy ? ScriptManTask::EnemyZako()
                              : Player::AbilityTable();
  const std::optional<std::string> keyText = row["key"].value<std::string>();
  if (!keyText) {
    MirrorRecord record;
    if (const std::optional<i64> id = row["id"].value<i64>();
        type != 2 && id && *id >= 0)
      record = rows.Get(static_cast<u32>(*id));
    const std::optional<i64> classId = row["class"].value<i64>();
    const std::optional<i64> rank = row["rank"].value<i64>();
    if (type == 2 && classId && rank && *classId >= 0 && *rank >= 0)
      record = Player::Ability(static_cast<u32>(*classId),
                               static_cast<u32>(*rank));
    if (!record)
      return false;
    sol::make_object(L, std::move(record)).push(L);
    return true;
  }

  const std::optional<ModRowKey> key = ModRowKey::Parse(*keyText);
  if (!key)
    return false;
  sol::table added = sol::state_view(L).create_table();
  added["key"] = *keyText;
  if (type == 2) {
    if (const auto place = Player::AddedAbilityPlace(*key)) {
      added["class"] = static_cast<lua_Integer>(place->first);
      added["rank"] = static_cast<lua_Integer>(place->second);
      if (const MirrorRecord record = Player::Ability(*key)) {
        const sol::object shown = sol::make_object(L, record);
        shown.push(L);
        const int at = lua_gettop(L);
        for (const char *field :
             {"name", "description", "ability", "ability_id", "param"}) {
          lua_getfield(L, at, field);
          added[field] = sol::stack::pop<sol::object>(L);
        }
        lua_pop(L, 1);
      }
    }
  } else if (type != kSaveRowItem && type != kSaveRowEnemy) {
    if (const std::optional<u32> number = GameTables::Get().FindSessionNumber(
            type == 0 ? ModTable::kSkill : ModTable::kEffect, *key))
      added["id"] = static_cast<lua_Integer>(*number);
  }
  added.push(L);
  LuaSetAddedRow(L, -1, type);
  return true;
}

bool PushSaveValue(lua_State *L, const toml::node &node, size_t depth,
                   std::string_view folder);

void FillSaveTable(lua_State *L, int index, const toml::table &data,
                   size_t depth, std::string_view folder) {
  luaL_checkstack(L, 4, "save data");
  for (auto &&[key, node] : data) {
    if (const std::optional<i64> integer = IntegerKey(key.str()))
      lua_pushinteger(L, static_cast<lua_Integer>(*integer));
    else
      lua_pushlstring(L, key.str().data(), key.str().size());
    if (!PushSaveValue(L, node, depth, folder)) {
      lua_pop(L, 1);
      REXBD_WARN("lua [{}] save data '{}' skipped, a save table cannot hold "
                 "it",
                 folder, key.str());
      continue;
    }
    lua_rawset(L, index);
  }
}

bool PushSaveValue(lua_State *L, const toml::node &node, size_t depth,
                   std::string_view folder) {
  if (const auto *text = node.as_string()) {
    const std::string &value = text->get();
    lua_pushlstring(L, value.data(), value.size());
  } else if (const auto *integer = node.as_integer()) {
    lua_pushinteger(L, static_cast<lua_Integer>(integer->get()));
  } else if (const auto *number = node.as_floating_point()) {
    lua_pushnumber(L, number->get());
  } else if (const auto *flag = node.as_boolean()) {
    lua_pushboolean(L, flag->get());
  } else if (const toml::array *array = node.as_array()) {
    if (depth >= kSaveDataDepth)
      return false;
    luaL_checkstack(L, 4, "save data");
    lua_createtable(L, static_cast<int>(array->size()), 0);
    const int table = lua_gettop(L);
    for (size_t i = 0; i < array->size(); ++i)
      if (PushSaveValue(L, *array->get(i), depth + 1, folder))
        lua_rawseti(L, table, static_cast<lua_Integer>(i + 1));
  } else if (const toml::table *table = node.as_table()) {
    if (const std::optional<std::string> kind =
            (*table)[kSaveRowKey].value<std::string>())
      return PushRow(L, *table, *kind);
    if (depth >= kSaveDataDepth)
      return false;
    lua_createtable(L, 0, static_cast<int>(table->size()));
    FillSaveTable(L, lua_gettop(L), *table, depth + 1, folder);
  } else {
    return false;
  }
  return true;
}

} // namespace

const void *LuaYieldMarker() { return &kYieldTag; }

struct LuaMod::State {
  struct Handler {
    sol::main_protected_function fn;
    bool dead = false;
    std::string owner;
    std::string id;
    bool internal = false;
    sol::main_object subject;
  };

  struct Timer {
    sol::main_protected_function fn;
    bool dead = false;
    std::string owner;
    std::string id;
    bool simple = false;
    sol::main_object subject;
    u64 interval = 1;
    u64 remaining = 1;
    bool forever = false;
    u32 repetitions = 1;
    u64 born = 0;
  };

  lua_State *L = nullptr;
  LuaMod *mod = nullptr;
  std::string owner; // what the run or handler on the stack belongs to
  std::set<std::string, std::less<>> ranOwners; // every owner a run named
  std::map<std::string, std::vector<Handler>, std::less<>> handlers;
  sol::table loaded;
  sol::main_table saveData;
  LuaMap map;

  // A scene script file waits until its scene first loads, then keeps the
  // function it returned. A file that fails is not tried again.
  enum class SceneState { Pending, Ready, Dead };
  struct SceneScript {
    std::string folder;
    std::string stem;
    std::filesystem::path path;
    SceneState state = SceneState::Pending;
    sol::main_protected_function fn;
  };
  std::vector<SceneScript> scenes;

  std::set<std::string, std::less<>> loading;
  const size_t *used = nullptr;
  std::vector<LuaBudget *> budgets; // the one on top is charged
  std::vector<Dialog *> dialogs;
  int dispatchDepth = 0;
  std::vector<Timer> timers;
  bool stepping = false;

  struct Scope {
    State &state;
    Scope(State &s, LuaBudget &budget) : state(s) {
      state.budgets.push_back(&budget);
    }
    ~Scope() { state.budgets.pop_back(); }
    Scope(const Scope &) = delete;
    Scope &operator=(const Scope &) = delete;
  };

  static State *Of(lua_State *L) {
    return *static_cast<State **>(lua_getextraspace(L));
  }

  static bool Matches(lua_State *L, const std::string &storedId,
                      const sol::main_object &storedSubject, bool internal,
                      const HookId &id) {
    if (internal)
      return false;
    if (HasSubject(id.subject))
      return SameSubject(L, storedSubject, id.subject);
    return !HasSubject(storedSubject) && storedId == id.key;
  }

  static bool Matches(lua_State *L, const Handler &handler,
                      const HookId &id) {
    return Matches(L, handler.id, handler.subject, handler.internal, id);
  }

  static bool Matches(lua_State *L, const Timer &timer, const HookId &id) {
    return Matches(L, timer.id, timer.subject, timer.simple, id);
  }

  void AddTimer(lua_State *L, HookId id, u64 ticks, u32 repetitions,
                sol::main_protected_function fn, bool simple) {
    Timer timer;
    timer.fn = std::move(fn);
    timer.owner = owner;
    timer.simple = simple;
    timer.interval = ticks;
    timer.remaining = ticks;
    timer.forever = repetitions == 0 && !simple;
    timer.repetitions = simple ? 1 : repetitions;
    timer.born = TickCount();
    Timer *replaced = nullptr;
    if (!simple)
      for (Timer &existing : timers)
        if (!existing.dead && Matches(L, existing, id)) {
          replaced = &existing;
          break;
        }
    timer.id = std::move(id.key);
    timer.subject = std::move(id.subject);
    if (replaced)
      *replaced = std::move(timer);
    else
      timers.push_back(std::move(timer));
  }

  void RemoveTimers(lua_State *L, const HookId &id) {
    for (Timer &timer : timers)
      if (!timer.dead && Matches(L, timer, id))
        timer.dead = true;
    if (!stepping)
      std::erase_if(timers, [](const Timer &t) { return t.dead; });
  }

  bool HasTimer(lua_State *L, const HookId &id) {
    return std::any_of(timers.begin(), timers.end(), [&](const Timer &t) {
      return !t.dead && Matches(L, t, id);
    });
  }

  void AddHandler(lua_State *L, std::string_view event, HookId id,
                  sol::main_protected_function fn, bool internal) {
    std::vector<Handler> &list = handlers[std::string(event)];
    if (!internal)
      for (Handler &handler : list)
        if (!handler.dead && Matches(L, handler, id)) {
          handler.fn = std::move(fn);
          handler.owner = owner;
          return;
        }
    list.push_back({std::move(fn), false, owner, std::move(id.key), internal,
                    std::move(id.subject)});
  }

  void RemoveHandler(lua_State *L, std::string_view event, const HookId &id) {
    const auto it = handlers.find(event);
    if (it == handlers.end())
      return;
    for (Handler &handler : it->second)
      if (Matches(L, handler, id))
        handler.dead = true;
    if (dispatchDepth == 0)
      std::erase_if(it->second, [](const Handler &h) { return h.dead; });
  }

  static void Hook(lua_State *L, lua_Debug *) {
    State *self = Of(L);
    if (self->budgets.empty())
      return;
    LuaBudget &budget = *self->budgets.back();
    if (!budget.tripped) {
      budget.instructions += kHookInterval;
      if (budget.instructions > kInstructionBudget)
        budget.tripped = kBudgetSpent;
      else if (*self->used > kMemoryCap)
        budget.tripped = kMemorySpent;
      else
        return;
    }
    // Hooks are per coroutine, so this one is switched over wherever the limit
    // is noticed, not only where it was first spent.
    lua_sethook(L, Hook, LUA_MASKCOUNT, kHookIntervalTripped);
    luaL_error(L, "%s", budget.tripped);
  }

  // An error outside a protected call would otherwise abort the process.
  static int Panic(lua_State *L) { throw std::runtime_error(TopMessage(L)); }

  static int Traceback(lua_State *L) {
    luaL_traceback(L, L, TopMessage(L).c_str(), 1);
    return 1;
  }

  // Calls the function sitting under its nargs arguments. Leaves the stack as
  // it was below the function either way, with nresults values on top of it
  // after a call that succeeded.
  bool Call(int nargs, std::string &error, int nresults = 0) {
    const int fn = lua_gettop(L) - nargs;
    lua_pushcfunction(L, Traceback);
    lua_insert(L, fn);
    LuaBudget budget;
    Scope scope(*this, budget);
    lua_sethook(L, Hook, LUA_MASKCOUNT, kHookInterval);
    const int rc = lua_pcall(L, nargs, nresults, fn);
    if (rc != LUA_OK)
      error = TopMessage(L);
    if (rc == LUA_OK && nresults > 0)
      lua_remove(L, fn);
    else
      lua_settop(L, fn - 1);
    if (rc != LUA_OK)
      return false;

    if (*used > kMemoryCap)
      lua_gc(L, LUA_GCCOLLECT, 0);
    if (*used > kMemoryCap) {
      error = kMemorySpent;
      lua_settop(L, fn - 1);
      return false;
    }
    return true;
  }

  enum class ChunkResult { Ok, LoadFailed, CallFailed };

  // Compiles a text chunk and calls it with no arguments. error holds the load
  // message or the call message. After a success nresults values are on top of
  // the stack.
  ChunkResult LoadAndCall(const std::string &text, const std::string &chunk,
                          std::string &error, int nresults = 0) {
    if (luaL_loadbufferx(L, text.data(), text.size(), chunk.c_str(), "t") !=
        LUA_OK) {
      error = TopMessage(L);
      lua_pop(L, 1);
      return ChunkResult::LoadFailed;
    }
    return Call(0, error, nresults) ? ChunkResult::Ok : ChunkResult::CallFailed;
  }

  static sol::object Require(sol::this_state ts, std::string name) {
    lua_State *L = ts.L;
    State &self = *Of(L);
    const LuaModInfo &info = self.mod->info_;
    if (!IsModuleName(name))
      Raise(L, "invalid module name '" + name + "'");

    sol::object cached = self.loaded[name];
    if (cached.valid() && !cached.is<sol::lua_nil_t>())
      return cached;
    if (self.loading.contains(name))
      Raise(L, "module '" + name + "' is required while still loading");

    std::string relative = name;
    std::replace(relative.begin(), relative.end(), '.', '/');
    relative += ".lua";
    const auto text = ReadText(info.luaRoot / relative);
    if (!text)
      Raise(L, "module '" + name + "' not found");

    const std::string chunk = "@" + info.folder + "/lua/" + relative;
    if (luaL_loadbufferx(L, text->data(), text->size(), chunk.c_str(), "t") !=
        LUA_OK) {
      std::string message = TopMessage(L);
      lua_pop(L, 1);
      Raise(L, message);
    }

    self.loading.insert(name);
    lua_pushlstring(L, name.data(), name.size());
    const int rc = lua_pcall(L, 1, 1, 0);
    self.loading.erase(name);
    if (rc != LUA_OK) {
      std::string message = TopMessage(L);
      lua_pop(L, 1);
      Raise(L, message);
    }

    sol::object module = sol::stack::pop<sol::object>(L);
    if (module.is<sol::lua_nil_t>())
      module = sol::make_object(L, true);
    self.loaded[name] = module;
    return module;
  }

  static std::string ModFolder(sol::this_state ts) {
    return Of(ts.L)->mod->info_.folder;
  }

  static std::string ModId(sol::this_state ts) {
    return Of(ts.L)->mod->info_.id;
  }

  static std::string ModName(sol::this_state ts) {
    return Of(ts.L)->mod->info_.name;
  }

  static std::string ModVersion(sol::this_state ts) {
    return Of(ts.L)->mod->info_.version;
  }

  static sol::object ModSaveData(sol::this_state ts) {
    const State &self = *Of(ts.L);
    if (!self.saveData.valid())
      return Refuse(ts.L, kOwnStateOnly, Nil(ts.L));
    return sol::make_object(ts.L, self.saveData);
  }

  static int ModSaveDataValid(lua_State *L) {
    if (!Of(L)->saveData.valid()) {
      Refuse(L, kOwnStateOnly);
      lua_pushboolean(L, 0);
      return 1;
    }
    std::string error;
    if (Of(L)->mod->SaveData(error)) {
      lua_pushboolean(L, 1);
      return 1;
    }
    lua_pushboolean(L, 0);
    lua_pushlstring(L, error.data(), error.size());
    return 2;
  }

  static void HookAdd(sol::this_state ts, std::string event, sol::object id,
                      sol::object fn) {
    if (!IsHookEvent(event))
      Raise(ts.L, std::format("hook.Add: '{}' is not an event", event));
    HookId key = ReadHookId(ts.L, id, "hook.Add");
    Of(ts.L)->AddHandler(ts.L, event, std::move(key),
                         fn.as<sol::main_protected_function>(), false);
  }

  static void HookRemove(sol::this_state ts, std::string event,
                         sol::object id) {
    Of(ts.L)->RemoveHandler(ts.L, event, ReadHookId(ts.L, id, "hook.Remove"));
  }

  static void HookRun(sol::this_state ts, std::string event,
                      sol::variadic_args args) {
    std::vector<sol::object> values;
    for (int i = 0; i < static_cast<int>(args.size()); ++i)
      values.push_back(args.get<sol::object>(i));
    Of(ts.L)->mod->Dispatch(event, [&values](lua_State *L) {
      luaL_checkstack(L, static_cast<int>(values.size()), "hook.Run");
      for (const sol::object &value : values)
        value.push(L);
      return static_cast<i32>(values.size());
    });
  }

  static void TimerSimple(sol::this_state ts, double delay, sol::object fn) {
    const u64 ticks = TimerTicks(ts.L, delay, "timer.Simple");
    Of(ts.L)->AddTimer(ts.L, HookId{}, ticks, 1,
                       fn.as<sol::main_protected_function>(), true);
  }

  static void TimerCreate(sol::this_state ts, sol::object id, double delay,
                          double repetitions, sol::object fn) {
    HookId key = ReadHookId(ts.L, id, "timer.Create");
    const u64 ticks = TimerTicks(ts.L, delay, "timer.Create");
    const u32 count = TimerRepetitions(ts.L, repetitions, "timer.Create");
    Of(ts.L)->AddTimer(ts.L, std::move(key), ticks, count,
                       fn.as<sol::main_protected_function>(), false);
  }

  static void TimerRemove(sol::this_state ts, sol::object id) {
    Of(ts.L)->RemoveTimers(ts.L, ReadHookId(ts.L, id, "timer.Remove"));
  }

  static bool TimerActive(sol::this_state ts, sol::object id) {
    return Of(ts.L)->HasTimer(ts.L, ReadHookId(ts.L, id, "timer.IsActive"));
  }
};

LuaMod::LuaMod(LuaModInfo info) : info_(std::move(info)) {}

LuaMod::~LuaMod() { Close(); }

void *LuaMod::Alloc(void *ud, void *ptr, size_t osize, size_t nsize) {
  auto *self = static_cast<LuaMod *>(ud);
  // For a fresh block Lua passes a type tag where the old size would be.
  const size_t old = ptr ? osize : 0;
  if (nsize == 0) {
    std::free(ptr);
    self->used_ -= old;
    return nullptr;
  }
  if (nsize > old && self->used_ - old + nsize > kMemoryHardCap)
    return nullptr;
  void *block = std::realloc(ptr, nsize);
  if (block)
    self->used_ = self->used_ - old + nsize;
  return block;
}

void LuaMod::Close() {
  if (!state_)
    return;
  // A capture state shares the dev panel mod's folder, and GameTables answers
  // PreModUnloaded by removing that mod's rows.
  if (!capture_) {
    Events::Publish(PreModUnloaded{info_.folder, std::nullopt});
    for (const std::string &owner : state_->ranOwners)
      Events::Publish(PreModUnloaded{info_.folder, owner});
  }
  Discard();
}

void LuaMod::Discard() {
  if (!state_)
    return;
  for (Dialog *c : state_->dialogs) {
    c->owner_ = nullptr;
    c->thread_ = nullptr;
  }
  state_->dialogs.clear();
  state_->handlers.clear();
  state_->timers.clear();
  state_->map.Clear();
  state_->scenes.clear();
  state_->loaded = sol::table();
  state_->saveData = sol::main_table();
  if (state_->L)
    lua_close(state_->L);
  state_.reset();
}

void LuaMod::Fail(std::string_view why) {
  REXBD_ERROR("lua [{}] {}", info_.folder, why);
  REXBD_ERROR("lua [{}] unloaded until the next reload", info_.folder);
  failed_ = true;
  Close();
}

std::string LuaMod::ModText(std::span<const u8> bytes) {
  std::string text(bytes.begin(), bytes.end());
  if (text.starts_with(kUTF8BOM))
    text.erase(0, kUTF8BOM.size());
  return text;
}

bool LuaMod::Load(const toml::table &saveData) {
  if (!Init())
    return false;
  SetSaveData(saveData);
  if (!state_)
    return false;
  std::error_code ec;
  const std::filesystem::path main = info_.luaRoot / "main.lua";
  if (!std::filesystem::is_regular_file(main, ec))
    return true;
  return RunFile(main, "@" + info_.folder + "/lua/main.lua");
}

bool LuaMod::Init() {
  Close();
  capture_ = false;
  return Open([this] { Bind(); });
}

std::optional<toml::table> LuaMod::SaveData(std::string &error) const {
  if (!state_ || !state_->saveData.valid()) {
    error = "the mod has no save table";
    return std::nullopt;
  }
  lua_State *L = state_->L;
  const int top = lua_gettop(L);
  try {
    state_->saveData.push(L);
    std::optional<toml::table> data = EncodeSaveData(L, -1, error);
    lua_settop(L, top);
    return data;
  } catch (const std::exception &e) {
    lua_settop(L, top);
    error = e.what();
    return std::nullopt;
  }
}

void LuaMod::SetSaveData(const toml::table &data) {
  if (!state_)
    return;
  lua_State *L = state_->L;
  const int top = lua_gettop(L);
  try {
    if (!state_->saveData.valid()) {
      lua_newtable(L);
      state_->saveData = sol::main_table(L, -1);
      lua_pop(L, 1);
    }
    state_->saveData.push(L);
    const int table = lua_gettop(L);
    lua_pushnil(L);
    while (lua_next(L, table) != 0) {
      lua_pop(L, 1);
      lua_pushvalue(L, -1);
      lua_pushnil(L);
      lua_rawset(L, table);
    }
    FillSaveTable(L, table, data, 1, info_.folder);
    lua_settop(L, top);
  } catch (const std::exception &e) {
    lua_settop(L, top);
    Fail(e.what());
  }
}

bool LuaMod::InitCapture(std::vector<SkillCapture> &calls) {
  Close();
  capture_ = true;
  return Open([this, &calls] { BindCapture(calls); });
}

bool LuaMod::Capture(const std::string &text, const std::string &chunk,
                     std::string &error) {
  if (!state_) {
    error = "the Lua state could not be opened";
    return false;
  }
  try {
    if (state_->LoadAndCall(text, chunk, error) == State::ChunkResult::Ok)
      return true;
  } catch (const std::exception &e) {
    error = e.what();
  }
  if (const size_t traceback = error.find(kTracebackStart);
      traceback != std::string::npos)
    error.erase(traceback);
  return false;
}

bool LuaMod::Open(const std::function<void()> &bind) {
  Close();
  failed_ = false;
  state_ = std::make_unique<State>();
  state_->used = &used_;
  state_->mod = this;
  for (const SceneScriptFile &file : info_.sceneScripts)
    state_->scenes.push_back({file.folder, file.stem, file.path});
  state_->L = lua_newstate(Alloc, this);
  if (!state_->L) {
    Fail("could not create a Lua state");
    return false;
  }
  *static_cast<State **>(lua_getextraspace(state_->L)) = state_.get();
  lua_atpanic(state_->L, State::Panic);

  try {
    bind();
  } catch (const std::exception &e) {
    Fail(e.what());
    return false;
  }
  return true;
}

bool LuaMod::Run(const std::string &text, const std::string &chunk,
                 const std::string &owner) {
  if (!state_)
    return false;
  state_->owner = owner;
  if (!owner.empty())
    state_->ranOwners.insert(owner);
  const bool ok = RunChunk(text, chunk);
  if (state_)
    state_->owner.clear();
  return ok;
}

bool LuaMod::RunChunk(const std::string &text, const std::string &chunk) {
  try {
    std::string error;
    if (state_->LoadAndCall(text, chunk, error) != State::ChunkResult::Ok) {
      REXBD_ERROR("lua [{}] {}", info_.folder, error);
      return false;
    }
  } catch (const std::exception &e) {
    Fail(e.what());
    return false;
  }
  return true;
}

bool LuaMod::RunPath(const std::filesystem::path &path,
                     const std::string &owner) {
  const auto text = ReadText(path);
  if (!text) {
    REXBD_ERROR("lua [{}] could not read {}", info_.folder,
                rex::string::PathToUTF8(path));
    return false;
  }
  return Run(*text, "@" + rex::string::PathToUTF8(path), owner);
}

bool LuaMod::RunFile(const std::filesystem::path &path,
                     const std::string &chunk) {
  const auto text = ReadText(path);
  if (!text) {
    Fail("could not read " + chunk.substr(1));
    return false;
  }
  try {
    std::string error;
    if (state_->LoadAndCall(*text, chunk, error) != State::ChunkResult::Ok) {
      Fail(error);
      return false;
    }
  } catch (const std::exception &e) {
    Fail(e.what());
    return false;
  }
  return true;
}

std::span<const LuaFunction> LuaMod::RequireFunctions() {
  static constexpr std::array<LuaFunction, 1> functions{{
      {.name = "require",
       .args = kRequireArgs,
       .call = &LuaBody<&State::Require>,
       .returns = kRequireReturns,
       .text = "Runs lua/<name>.lua of the mod once and returns its result. A "
               "later call with the same name returns the result of the first "
               "call."},
  }};
  return functions;
}

std::span<const LuaFunction> LuaMod::ModFunctions() {
  static constexpr std::array<LuaFunction, 6> functions{{
      {.owner = "mod",
       .name = "GetFolder",
       .call = &LuaBody<&State::ModFolder>,
       .returns = kModFolderReturns,
       .text = "Returns the folder name of the running mod."},
      {.owner = "mod",
       .name = "GetID",
       .call = &LuaBody<&State::ModId>,
       .returns = kModIdReturns,
       .text = "Returns the id of the running mod. The save holds the save "
               "table of the mod under this id."},
      {.owner = "mod",
       .name = "GetName",
       .call = &LuaBody<&State::ModName>,
       .returns = kModNameReturns,
       .text = "Returns the name of the running mod."},
      {.owner = "mod",
       .name = "GetVersion",
       .call = &LuaBody<&State::ModVersion>,
       .returns = kModVersionReturns,
       .text = "Returns the version of the running mod."},
      {.owner = "mod",
       .name = "GetSaveData",
       .call = &LuaBody<&State::ModSaveData>,
       .returns = kModSaveDataReturns,
       .text = "Returns the save table of the running mod. The table is the "
               "same for the whole session. Every save writes it, and it is "
               "filled again when play starts, before OnSaveLoaded. The table "
               "holds tables, strings, numbers and booleans. A string key that "
               "reads as an integer cannot be saved. A save holds at most 1 "
               "MiB of the table and 32 levels of nested tables. A db row, or "
               "a table an Add returns, is saved by its key and loads back as "
               "one. A table that cannot be saved is logged, and the mod keeps "
               "the data of its last capture."},
      {.owner = "mod",
       .name = "IsSaveDataValid",
       .call = &State::ModSaveDataValid,
       .returns = kModSaveDataValidReturns,
       .text = "Reports whether the save table of the running mod can be "
               "saved."},
  }};
  return functions;
}

std::span<const LuaFunction> LuaMod::HookFunctions() {
  static constexpr std::array<LuaFunction, 3> functions{{
      {.owner = "hook",
       .name = "Add",
       .args = kHookAddArgs,
       .call = &LuaBody<&State::HookAdd>,
       .text = "Adds a function to an event under an id. It replaces the "
               "function of the event under the same id. A function that "
               "raises an error is removed."},
      {.owner = "hook",
       .name = "Remove",
       .args = kHookRemoveArgs,
       .call = &LuaBody<&State::HookRemove>,
       .text = "Removes the function added to an event under an id."},
      {.owner = "hook",
       .name = "Run",
       .args = kHookRunArgs,
       .call = &LuaBody<&State::HookRun>,
       .text = "Runs the functions this mod added to an event, with the "
               "given values as arguments."},
  }};
  return functions;
}

std::span<const LuaFunction> LuaMod::TimerFunctions() {
  static constexpr std::array<LuaFunction, 4> functions{{
      {.owner = "timer",
       .name = "Simple",
       .args = kTimerSimpleArgs,
       .call = &LuaBody<&State::TimerSimple>,
       .text = "Calls a function once after a delay."},
      {.owner = "timer",
       .name = "Create",
       .args = kTimerCreateArgs,
       .call = &LuaBody<&State::TimerCreate>,
       .text = "Calls a function at an interval. It replaces the timer under "
               "the same id."},
      {.owner = "timer",
       .name = "Remove",
       .args = kTimerIdArgs,
       .call = &LuaBody<&State::TimerRemove>,
       .text = "Removes the timer created under an id."},
      {.owner = "timer",
       .name = "IsActive",
       .args = kTimerIdArgs,
       .call = &LuaBody<&State::TimerActive>,
       .returns = kTimerActiveReturns,
       .text = "Reports whether a timer is active under an id."},
  }};
  return functions;
}

std::span<const LuaField> LuaGlobalValues() { return kGlobalValues; }

std::span<const LuaFunction> LuaMod::Functions() {
  static const std::vector<LuaFunction> all = [] {
    std::vector<LuaFunction> out;
    for (const std::span<const LuaFunction> part :
         {std::span<const LuaFunction>(kBaseFunctions),
          std::span<const LuaFunction>(kIsValidFunctions), RequireFunctions(),
          std::span<const LuaFunction>(kLogFunctions), ModFunctions(),
          HookFunctions(), TimerFunctions()})
      out.insert(out.end(), part.begin(), part.end());
    return out;
  }();
  return all;
}

void LuaMod::OpenSandbox(lua_State *L) {
  sol::state_view lua(L);
  lua.open_libraries(sol::lib::base, sol::lib::table, sol::lib::string,
                     sol::lib::math, sol::lib::utf8, sol::lib::coroutine);
  lua["dofile"] = sol::lua_nil;
  lua["loadfile"] = sol::lua_nil;
  lua["collectgarbage"] = sol::lua_nil;
  lua["string"]["dump"] = sol::lua_nil;
}

void LuaMod::BindBase() {
  OpenSandbox(state_->L);
  sol::state_view lua(state_->L);
  sol::table globals = lua.globals();
  LuaFunction::Bind(globals, kBaseFunctions);
}

void LuaMod::BindCapture(std::vector<SkillCapture> &calls) {
  BindBase();
  sol::state_view lua(state_->L);

  lua.set_function("require", [](sol::this_state ts, sol::variadic_args) {
    Raise(ts.L, CaptureRefusal("require"));
  });

  sol::table log = lua.create_table();
  LuaFunction::Bind(log, kLogFunctions);
  lua["log"] = log;
  for (const char *name : {"game", "map", "party", "inventory", "shop",
                           "battle", "bgm", "sound", "mod", "hook", "timer",
                           "IsValid", "Vector"})
    lua[name] = Unavailable(state_->L, name);
  lua.registry()[kLuaFolderKey] = info_.folder;
  if (!info_.id.empty())
    lua.registry()[kLuaModIdKey] = info_.id;
  BindSkillFileLibraries(lua, calls);
}

void LuaMod::Bind() {
  BindBase();
  lua_State *L = state_->L;
  sol::state_view lua(L);
  state_->loaded = lua.create_table();
  LuaVector::Bind(lua);
  sol::table globals = lua.globals();
  LuaFunction::Bind(globals, kIsValidFunctions);

  LuaFunction::Bind(globals, RequireFunctions());

  lua[kVersionGlobal] = REBLUE_VERSION_STRING;
  lua.registry()[kLuaFolderKey] = info_.folder;
  if (!info_.id.empty())
    lua.registry()[kLuaModIdKey] = info_.id;

  sol::table mod = lua.create_table();
  LuaFunction::Bind(mod, ModFunctions());
  lua["mod"] = mod;

  sol::table log = lua.create_table();
  LuaFunction::Bind(log, kLogFunctions);
  lua["log"] = log;

  lua["map"] = lua.create_table();

  BindStateLibraries(lua);
  lua_pushlightuserdata(L, &state_->owner);
  lua_setfield(L, LUA_REGISTRYINDEX, kLuaRunOwnerKey);
  LuaRunner::BindMenu(L);
  LuaModels::Bind(L);
  state_->map.Bind(lua, info_.folder);

  sol::table hook = lua.create_named_table("hook");
  LuaFunction::Bind(hook, HookFunctions());

  sol::table timer = lua.create_named_table("timer");
  LuaFunction::Bind(timer, TimerFunctions());
}

void LuaMod::AddInternalHandler(lua_State *L, std::string_view event) {
  State *state = State::Of(L);
  sol::main_protected_function fn =
      sol::stack::pop<sol::main_protected_function>(L);
  state->AddHandler(L, event, HookId{}, std::move(fn), true);
}

size_t LuaMod::HandlerCount(std::string_view event) const {
  if (!state_)
    return 0;
  const auto it = state_->handlers.find(event);
  if (it == state_->handlers.end())
    return 0;
  return static_cast<size_t>(
      std::count_if(it->second.begin(), it->second.end(),
                    [](const State::Handler &h) { return !h.dead; }));
}

bool LuaMod::Dispatch(
    std::string_view event, const std::function<i32(lua_State *)> &fill,
    const std::function<void(lua_State *)> &after,
    const std::function<std::optional<std::string>(lua_State *)> &result) {
  if (!state_)
    return false;
  const auto it = state_->handlers.find(event);
  if (it == state_->handlers.end() || it->second.empty())
    return false;

  lua_State *L = state_->L;
  const std::string previous = state_->owner;
  const int returns = ReturnCount(event);
  bool stopped = false;
  ++state_->dispatchDepth;
  // Counted up front and indexed: a handler may register another for the same
  // event, which grows the vector and waits for the next publish.
  const size_t count = it->second.size();
  for (size_t i = 0; i < count; ++i) {
    if (it->second[i].dead)
      continue;
    try {
      const bool subject = HasSubject(it->second[i].subject);
      if (subject && !SubjectValid(L, it->second[i].subject)) {
        it->second[i].dead = true;
        continue;
      }
      state_->owner = it->second[i].owner;
      it->second[i].fn.push(L);
      if (subject)
        it->second[i].subject.push(L);
      const i32 nargs = fill(L);
      const i32 total = nargs + (subject ? 1 : 0);
      const bool keep = after && nargs > 0;
      if (keep) {
        lua_pushvalue(L, -nargs);
        lua_insert(L, -(total + 2));
      }
      std::string error;
      bool ok = state_->Call(total, error, returns);
      state_->owner = previous;
      if (ok && returns > 0) {
        if (!lua_isnil(L, -returns)) {
          std::optional<std::string> refused;
          if (result) {
            const int top = lua_gettop(L);
            refused = result(L);
            lua_settop(L, top);
          }
          if (refused) {
            ok = false;
            error = std::move(*refused);
          } else {
            stopped = true;
          }
        }
        lua_pop(L, returns);
      }
      if (!ok) {
        REXBD_ERROR("lua [{}] {} handler removed: {}", info_.folder, event,
                    error);
        it->second[i].dead = true;
      }
      if (keep) {
        if (ok) {
          const int top = lua_gettop(L);
          after(L);
          lua_settop(L, top);
        }
        lua_pop(L, 1);
      }
    } catch (const std::exception &e) {
      Fail(e.what());
      return false;
    }
    if (stopped)
      break;
  }

  if (--state_->dispatchDepth == 0)
    std::erase_if(it->second, [](const State::Handler &h) { return h.dead; });
  return stopped;
}

std::vector<SceneScriptFile>
LuaMod::FindSceneScripts(const std::filesystem::path &modFolder) {
  std::vector<SceneScriptFile> found;
  std::error_code ec;
  for (std::filesystem::directory_iterator folders(modFolder / "script", ec);
       !ec && folders != std::filesystem::directory_iterator();
       folders.increment(ec)) {
    try {
      std::error_code kind;
      if (!folders->is_directory(kind) || kind)
        continue;
      const std::string folder = rex::string::utf8_lower_ascii(
          rex::string::PathToUTF8(folders->path().filename()));
      std::error_code inner;
      for (std::filesystem::directory_iterator files(folders->path(), inner);
           !inner && files != std::filesystem::directory_iterator();
           files.increment(inner)) {
        try {
          std::error_code regular;
          if (!files->is_regular_file(regular) || regular ||
              !rex::string::utf8_equal_case(
                  rex::string::PathToUTF8(files->path().extension()), ".lua"))
            continue;
          found.push_back(
              {folder,
               rex::string::utf8_lower_ascii(
                   rex::string::PathToUTF8(files->path().stem())),
               files->path()});
        } catch (const std::system_error &e) {
          REXBD_WARN("lua scene scripts: skipped a file in {}: {}", folder,
                     e.what());
        }
      }
    } catch (const std::system_error &e) {
      REXBD_WARN("lua scene scripts: skipped a folder: {}", e.what());
    }
  }
  std::sort(found.begin(), found.end(),
            [](const SceneScriptFile &a, const SceneScriptFile &b) {
              return std::tie(a.folder, a.stem) < std::tie(b.folder, b.stem);
            });
  return found;
}

bool LuaMod::HasSceneScript(std::string_view folder,
                            std::string_view stem) const {
  if (failed_)
    return false;
  const std::string wantFolder = rex::string::utf8_lower_ascii(folder);
  const std::string wantStem = rex::string::utf8_lower_ascii(stem);
  return std::any_of(info_.sceneScripts.begin(), info_.sceneScripts.end(),
                     [&](const SceneScriptFile &file) {
                       return file.folder == wantFolder &&
                              file.stem == wantStem;
                     });
}

bool LuaMod::LoadSceneScript(size_t index) {
  State::SceneScript &scene = state_->scenes[index];
  scene.state = State::SceneState::Dead;
  const std::string name = "script/" + scene.folder + "/" + scene.stem + ".lua";

  const auto text = ReadText(scene.path);
  if (!text) {
    REXBD_ERROR("lua [{}] could not read {}", info_.folder, name);
    return false;
  }
  lua_State *L = state_->L;
  try {
    const std::string chunk = "@" + info_.folder + "/" + name;
    std::string error;
    switch (state_->LoadAndCall(*text, chunk, error, 1)) {
    case State::ChunkResult::LoadFailed:
      REXBD_ERROR("lua [{}] {}", info_.folder, error);
      return false;
    case State::ChunkResult::CallFailed:
      REXBD_ERROR("lua [{}] {}: {}", info_.folder, name, error);
      return false;
    case State::ChunkResult::Ok:
      break;
    }
    if (!lua_isfunction(L, -1)) {
      REXBD_ERROR("lua [{}] {} must return a function, it returned a {}",
                  info_.folder, name, luaL_typename(L, -1));
      lua_pop(L, 1);
      return false;
    }
    scene.fn = sol::stack::get<sol::main_protected_function>(L, -1);
    lua_pop(L, 1);
    scene.state = State::SceneState::Ready;
    return true;
  } catch (const std::exception &e) {
    Fail(e.what());
    return false;
  }
}

void LuaMod::RunMapInit(const Script &script, std::string_view folder,
                        std::string_view stem, bool rebind) {
  if (!state_)
    return;

  lua_State *L = state_->L;
  LuaMap &map = state_->map;

  const std::string wantFolder = rex::string::utf8_lower_ascii(folder);
  const std::string wantStem = rex::string::utf8_lower_ascii(stem);
  std::optional<size_t> scene;
  for (size_t i = 0; i < state_->scenes.size(); ++i)
    if (state_->scenes[i].folder == wantFolder &&
        state_->scenes[i].stem == wantStem &&
        state_->scenes[i].state != State::SceneState::Dead)
      scene = i;

  const auto hooks = state_->handlers.find(kLuaPreMapLoadedEvent);
  const bool hooked = HandlerCount(kLuaPreMapLoadedEvent) != 0;
  if (rebind) {
    if (!scene && !hooked)
      return;
    map.BeginRebind(script);
  }

  MapTable(sol::state_view(L), script).push(L);
  const int info = lua_gettop(L);

  // Calls fn with the map table and ends it. False when fn errored.
  const auto call = [&](const sol::main_protected_function &fn,
                        const sol::main_object *subject, std::string &error) {
    map.Begin(script);
    fn.push(L);
    if (subject)
      subject->push(L);
    lua_pushvalue(L, info);
    const bool ok = state_->Call(subject ? 2 : 1, error);
    map.End();
    return ok;
  };

  if (hooked) {
    std::vector<State::Handler> &list = hooks->second;
    const std::string previous = state_->owner;
    ++state_->dispatchDepth;
    const size_t count = list.size();
    for (size_t i = 0; i < count; ++i) {
      if (list[i].dead)
        continue;
      try {
        const bool subject = HasSubject(list[i].subject);
        if (subject && !SubjectValid(L, list[i].subject)) {
          list[i].dead = true;
          continue;
        }
        state_->owner = list[i].owner;
        std::string error;
        const bool ok =
            call(list[i].fn, subject ? &list[i].subject : nullptr, error);
        state_->owner = previous;
        if (!ok) {
          REXBD_ERROR("lua [{}] {} removed: {}", info_.folder,
                      kLuaPreMapLoadedEvent, error);
          list[i].dead = true;
        }
      } catch (const std::exception &e) {
        Fail(e.what());
        return;
      }
    }
    if (--state_->dispatchDepth == 0)
      std::erase_if(list, [](const State::Handler &h) { return h.dead; });
  }

  if (scene) {
    State::SceneScript &file = state_->scenes[*scene];
    if (file.state == State::SceneState::Pending && !LoadSceneScript(*scene))
      scene.reset();
    if (!state_)
      return;
    if (scene && file.state == State::SceneState::Ready) {
      try {
        std::string error;
        if (!call(file.fn, nullptr, error)) {
          REXBD_ERROR("lua [{}] script/{}/{}.lua removed: {}", info_.folder,
                      file.folder, file.stem, error);
          file.state = State::SceneState::Dead;
          file.fn = sol::main_protected_function();
        }
      } catch (const std::exception &e) {
        Fail(e.what());
        return;
      }
    }
  }

  lua_settop(L, info - 1);
  if (rebind && !map.EndRebind(script))
    REXBD_WARN("lua [{}] {} entries changed in count or type, they stay "
               "inert until the map loads again",
               info_.folder, script.Name());
}

void LuaMod::RemoveOwned(std::string_view owner) {
  if (!state_)
    return;
  const auto ran = state_->ranOwners.find(owner);
  if (ran != state_->ranOwners.end()) {
    state_->ranOwners.erase(ran);
  }
  Events::Publish(PreModUnloaded{info_.folder, owner});
  for (auto &[event, list] : state_->handlers) {
    for (State::Handler &handler : list)
      if (handler.owner == owner)
        handler.dead = true;
    if (state_->dispatchDepth == 0)
      std::erase_if(list, [](const State::Handler &h) { return h.dead; });
  }
  for (State::Timer &timer : state_->timers)
    if (timer.owner == owner)
      timer.dead = true;
  if (!state_->stepping)
    std::erase_if(state_->timers, [](const State::Timer &t) { return t.dead; });
}

void LuaMod::StepTimers() {
  if (!state_ || state_->timers.empty())
    return;
  State &state = *state_;
  lua_State *L = state.L;
  const std::string previous = state.owner;
  const u64 tick = TickCount();
  state.stepping = true;
  const size_t count = state.timers.size();
  for (size_t i = 0; i < count; ++i) {
    try {
      State::Timer &timer = state.timers[i];
      if (timer.dead || timer.born == tick)
        continue;
      const bool subject = HasSubject(timer.subject);
      if (subject && !SubjectValid(L, timer.subject)) {
        timer.dead = true;
        continue;
      }
      if (--timer.remaining > 0)
        continue;
      state.owner = timer.owner;
      timer.fn.push(L);
      if (subject)
        timer.subject.push(L);
      std::string error;
      const bool ok = state.Call(subject ? 1 : 0, error);
      state.owner = previous;
      State::Timer &ran = state.timers[i];
      if (!ok)
        REXBD_ERROR("lua [{}] timer '{}' removed: {}", info_.folder,
                    TimerName(L, ran.simple, ran.id, ran.subject), error);
      if (ran.born == tick)
        continue;
      if (!ok || (!ran.forever && --ran.repetitions == 0))
        ran.dead = true;
      else
        ran.remaining = ran.interval;
    } catch (const std::exception &e) {
      Fail(e.what());
      return;
    }
  }
  state.stepping = false;
  std::erase_if(state.timers, [](const State::Timer &t) { return t.dead; });
}

void LuaMod::DropEntries(const Script &script) {
  if (state_)
    state_->map.Drop(script);
}

bool LuaMod::HasEntry(const Script &script, u32 entryId) const {
  return state_ && state_->map.Has(script, entryId);
}

void LuaMod::RemoveEntry(const Script &script, u32 entryId) {
  if (state_)
    state_->map.Remove(script, entryId);
}

std::unique_ptr<Dialog> LuaMod::StartDialog(
    const Script &script, u32 entryId,
    const std::function<void(lua_State *)> &pushArg) {
  if (!state_)
    return nullptr;
  const sol::main_protected_function *fn =
      state_->map.Function(script, entryId);
  if (!fn)
    return nullptr;

  lua_State *L = state_->L;
  try {
    lua_State *thread = lua_newthread(L);
    const int ref = luaL_ref(L, LUA_REGISTRYINDEX);
    fn->push(L);
    lua_xmove(L, thread, 1);
    pushArg(L);
    lua_xmove(L, thread, 1);

    std::unique_ptr<Dialog> c(new Dialog());
    c->owner_ = this;
    c->thread_ = thread;
    c->ref_ = ref;
    state_->dialogs.push_back(c.get());
    return c;
  } catch (const std::exception &e) {
    Fail(e.what());
    return nullptr;
  }
}

ResumeResult LuaMod::Resume(Dialog &c, int nargs, std::string &error) {
  if (!state_ || c.owner_ != this || !c.thread_) {
    error = "the dialog is closed";
    return ResumeResult::Failed;
  }

  lua_State *L = state_->L;
  lua_State *thread = c.thread_;
  ResumeResult result = ResumeResult::Failed;
  try {
    {
      State::Scope scope(*state_, c.budget_);
      lua_sethook(thread, State::Hook, LUA_MASKCOUNT,
                  c.budget_.tripped ? kHookIntervalTripped : kHookInterval);
      int results = 0;
      const int rc = lua_resume(thread, L, nargs, &results);
      if (rc == LUA_YIELD) {
        const bool marked = results == 1 && lua_islightuserdata(thread, -1) &&
                            lua_touserdata(thread, -1) == LuaYieldMarker();
        lua_pop(thread, results);
        if (marked)
          result = ResumeResult::Yielded;
        else
          error = kForeignYield;
      } else if (rc == LUA_OK) {
        lua_pop(thread, results);
        result = ResumeResult::Finished;
      } else {
        luaL_traceback(L, thread, TopMessage(thread).c_str(), 0);
        error = TopMessage(L);
        lua_pop(L, 1);
      }
    }

    if (*state_->used > kMemoryCap)
      lua_gc(L, LUA_GCCOLLECT, 0);
    if (result != ResumeResult::Failed && *state_->used > kMemoryCap) {
      error = kMemorySpent;
      result = ResumeResult::Failed;
    }
  } catch (const std::exception &e) {
    Fail(e.what());
    error = e.what();
    return ResumeResult::Failed;
  }

  if (result != ResumeResult::Yielded)
    EndDialog(c);
  return result;
}

void LuaMod::EndDialog(Dialog &c) {
  if (state_ && c.owner_ == this && c.thread_) {
    lua_closethread(c.thread_, state_->L);
    luaL_unref(state_->L, LUA_REGISTRYINDEX, c.ref_);
    std::erase(state_->dialogs, &c);
  }
  c.thread_ = nullptr;
  c.owner_ = nullptr;
}

void LuaMod::Release(int ref) {
  if (state_ && state_->L && ref)
    luaL_unref(state_->L, LUA_REGISTRYINDEX, ref);
}

bool LuaMod::CallDescription(int ref, int index, std::string &text,
                             std::string &error) {
  if (!state_ || !state_->L) {
    error = "the mod's Lua state is gone";
    return false;
  }
  lua_State *L = state_->L;
  const int base = lua_gettop(L);
  try {
    lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
    if (!lua_istable(L, -1)) {
      lua_settop(L, base);
      error = "the list was released";
      return false;
    }
    lua_getfield(L, -1, "description");
    lua_getfield(L, -2, "items");
    lua_rawgeti(L, -1, index);
    lua_remove(L, -2);
    lua_pushinteger(L, index);
    if (!state_->Call(2, error, 1)) {
      lua_settop(L, base);
      return false;
    }
    const int type = lua_type(L, -1);
    bool ok = true;
    if (type == LUA_TSTRING || type == LUA_TNUMBER) {
      size_t length = 0;
      const char *chars = lua_tolstring(L, -1, &length);
      text.assign(chars, length);
    } else if (type == LUA_TNIL) {
      text.clear();
    } else {
      error = "a list description must return text";
      ok = false;
    }
    lua_settop(L, base);
    return ok;
  } catch (const std::exception &e) {
    lua_settop(L, base);
    error = e.what();
    return false;
  }
}

Dialog::~Dialog() {
  if (owner_)
    owner_->EndDialog(*this);
}

} // namespace bd::engine
