/**
 * @file    engine/lua/lua_runner.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#include "engine/lua/lua_runner.h"

#include <array>
#include <cstdint>
#include <cstring>
#include <format>
#include <initializer_list>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <rex/memory/endian.h>
#include <sol/sol.hpp>

#include "core/logging.h"
#include "core/mem.h"
#include "engine/battle/battle_task.h"
#include "engine/db/game_tables.h"
#include "engine/events.h"
#include "engine/game/game.h"
#include "engine/lua/lua_mod.h"
#include "engine/lua/lua_mods.h"
#include "engine/lua/lua_script_op.h"
#include "engine/lua/lua_state.h"
#include "engine/script/scene_file.h"
#include "engine/script/script_man_task.h"
#include "engine/script/script_opcodes.h"

namespace bd::engine {

namespace {

constexpr u32 kBufferBytes = 2 * ScriptOpRecord_t::kMaxBytes;
constexpr u32 kBufferAlignment = 16;

constexpr u32 kMaxInstructionsPerFrame = 256;

constexpr u32 kMinOpArgs = 6;
constexpr u32 kMaxOpArgs =
    ScriptOpRecord_t::ArgCount(ScriptOpRecord_t::kMaxBytes);

constexpr u32 kSayPagesMax = 16;
constexpr lua_Integer kListItemsMax = 2000;
constexpr u32 kCloseDialogueArgs = 2;
constexpr u32 kParkFrames = INT32_MAX;
constexpr u32 kPromptMin = 2;
constexpr u32 kPromptMax = 4;
constexpr u32 kChoiceArgs = 10;
constexpr u32 kChoiceHasDestination = 0;
constexpr u32 kChoiceDestination = 1;
constexpr u32 kChoiceFirstPair = 2;
constexpr u32 kShowMessageArgs = 6;
constexpr u32 kLabelArgs = 2;
constexpr u32 kJumpAction = 2;

constexpr u32 kWaitFrames = 0;
constexpr u32 kGiveItemAdd = 1;
constexpr u32 kGiveItemPopup = 1;
constexpr u32 kGiveGoldPopup = 0x10000;
constexpr u32 kBattleArgs = 14;
constexpr u32 kBattleFlags = 1;
constexpr u32 kBattleResume = 0;
constexpr u32 kOpenStepSelf = 0;
constexpr u32 kOpenStepAction = 1;
constexpr u32 kOpenStepWait = 1;
// bdShopDataLoad 0x821B67B0 reads the shop kind from bits 16 to 23 of word 0.
constexpr u32 kShopKindItems = 0;

constexpr u32 kChoiceUnused = 0xFFFFFFFF;
constexpr u32 kStockPromptCount = 2;
constexpr u32 kMaxMessageWindows = 16;

// The model number a record names when the speaker has none. It only has to be
// nonzero, so the window asks for the plate's name and gets the blank one.
constexpr u32 kUnknownSpeakerModel = 1;

constexpr lua_Integer kMessageIdMax = INT32_MAX;
constexpr lua_Integer kItemIdMax = INT32_MAX;
constexpr lua_Integer kItemCountMax = 99;
constexpr lua_Integer kGoldMax = 99999999;
constexpr lua_Integer kFramesMax = INT32_MAX;
constexpr lua_Integer kArgMin = INT32_MIN;
constexpr lua_Integer kArgMax = UINT32_MAX;

constexpr std::string_view kDialogEnded =
    "works inside the entry function that received the Dialog, while that "
    "function runs";
constexpr const char *kDialogMeta = "Dialog";

// Opcodes that search the block for a label, change which block runs, or leave
// the scene. A one instruction block cannot honor them.
constexpr std::array<SceneOp, 13> kRefusedOps = {
    SceneOp::IfExtended,
    SceneOp::GotoLabel,
    SceneOp::Battle,
    SceneOp::MapChange,
    SceneOp::EndScript,
    SceneOp::Choice,
    SceneOp::IfOverflow,
    SceneOp::Gosub,
    SceneOp::MinigameStart,
    SceneOp::ShopInn,
    SceneOp::Transition2B,
    SceneOp::IfChest,
    SceneOp::OpenBook,
};

void AppendRecord(std::vector<u32> &words, SceneOp opcode,
                  std::span<const u32> args) {
  words.push_back(static_cast<u32>(opcode));
  words.push_back(ScriptOpRecord_t::Bytes(args.size()));
  words.insert(words.end(), args.begin(), args.end());
}

LuaRunner::Request PlainRequest(SceneOp opcode, std::span<const u32> args) {
  LuaRunner::Request request;
  AppendRecord(request.words, opcode, args);
  request.doneOffset = static_cast<u32>(request.words.size() * sizeof(u32));
  return request;
}

u32 Argument(lua_State *L, int index, lua_Integer low, lua_Integer high,
             const char *what) {
  const lua_Integer v = luaL_checkinteger(L, index);
  if (v < low || v > high)
    luaL_error(L, "%s must be a whole number from %I to %I", what, low, high);
  return static_cast<u32>(v);
}

void CheckYieldable(lua_State *L) {
  if (!lua_isyieldable(L))
    luaL_error(L, "an s: call cannot run here, because this function was "
                  "called from C (a list callback, table.sort, "
                  "string.gsub or a metamethod)");
}

int Ended(lua_State *L) {
  Refuse(L, kDialogEnded);
  lua_pushnil(L);
  return 1;
}

int YieldRequest(lua_State *L, LuaRunner::Request request) {
  LuaRunner &runner = LuaRunner::Get();
  if (!runner.Accepts(L))
    return Ended(L);
  CheckYieldable(L);
  runner.Stage(std::move(request));
  lua_pushlightuserdata(L, const_cast<void *>(LuaYieldMarker()));
  return lua_yield(L, 1);
}

void AppendShowMessage(LuaRunner::Request &request, u32 id) {
  const std::array<u32, kShowMessageArgs> args{id, 0, 0, 0, 0, 0};
  AppendRecord(request.words, SceneOp::ShowMessage, args);
}

u32 WindowCount(const LuaRunner::Request &request) {
  return static_cast<u32>(request.words.size() * sizeof(u32) /
                          ScriptOpRecord_t::Bytes(kShowMessageArgs));
}

// Adds the window or windows for the message at index, which is a map message
// id or a string of the script's own that pages over as many windows as it
// needs.
void AppendMessage(lua_State *L, int index, LuaRunner::Request &request,
                   bool &altered) {
  if (lua_type(L, index) != LUA_TSTRING) {
    const u32 id = Argument(L, index, 0, kMessageIdMax, "message id");
    if (WindowCount(request) >= kMaxMessageWindows)
      luaL_error(L, "a call shows at most %d message windows",
                 static_cast<int>(kMaxMessageWindows));
    AppendShowMessage(request, id);
    return;
  }

  size_t length = 0;
  const char *chars = lua_tolstring(L, index, &length);
  std::vector<std::u16string> pages =
      MessageRecord::TextPages(std::string_view(chars, length), &altered);
  if (pages.empty())
    luaL_error(L, "message text is empty");
  for (std::u16string &page : pages) {
    if (WindowCount(request) >= kMaxMessageWindows)
      luaL_error(L, "a call shows at most %d message windows",
                 static_cast<int>(kMaxMessageWindows));
    AppendShowMessage(request,
                      MessageRecord::kTextIdFirst +
                          static_cast<u32>(request.text.messages.size()));
    request.text.messages.push_back(std::move(page));
  }
}

// Reads the optional speaker of a text call into the request. A request with
// no host text has only map messages, whose records name their own speaker.
void TakeSpeaker(lua_State *L, int index, LuaRunner::Request &request) {
  if (lua_type(L, index) != LUA_TTABLE) {
    request.speaker = LuaRunner::Get().Speaker(L, index);
  } else {
    const int options = lua_absindex(L, index);
    lua_pushnil(L);
    while (lua_next(L, options)) {
      lua_pop(L, 1);
      if (lua_type(L, -1) != LUA_TSTRING ||
          std::string_view(lua_tostring(L, -1)) != "speaker")
        luaL_error(L, "the options table takes only speaker");
    }
    lua_getfield(L, options, "speaker");
    if (lua_type(L, -1) == LUA_TBOOLEAN) {
      if (lua_toboolean(L, -1))
        luaL_error(L, "speaker is false, an entity or a model");
      request.blankPlate = true;
    } else {
      request.speaker = LuaRunner::Get().Speaker(L, lua_gettop(L));
    }
    lua_pop(L, 1);
  }
  if ((request.speaker || request.blankPlate) &&
      request.text.messages.empty())
    luaL_error(L, "a speaker needs text of the script's own, a map message "
                  "id keeps the speaker the map gave it");
}

int Say(lua_State *L) {
  if (!LuaRunner::Get().Accepts(L))
    return Ended(L);
  LuaRunner::Request request;
  bool altered = false;
  if (lua_type(L, 2) == LUA_TTABLE) {
    const lua_Integer count = luaL_len(L, 2);
    if (count < 1 || count > kSayPagesMax)
      return luaL_error(L, "Say takes from 1 to %d pages",
                        static_cast<int>(kSayPagesMax));
    for (lua_Integer i = 1; i <= count; ++i) {
      lua_rawgeti(L, 2, i);
      int whole = 0;
      const lua_Integer id = lua_tointegerx(L, -1, &whole);
      if (lua_type(L, -1) != LUA_TSTRING &&
          (!whole || id < 0 || id > kMessageIdMax))
        return luaL_error(L, "Say page %I must be a message id or text", i);
      AppendMessage(L, -1, request, altered);
      lua_pop(L, 1);
    }
  } else {
    AppendMessage(L, 2, request, altered);
  }
  TakeSpeaker(L, 3, request);
  if (altered)
    LuaRunner::Get().WarnAlteredText();
  request.doneOffset = static_cast<u32>(request.words.size() * sizeof(u32));
  return YieldRequest(L, std::move(request));
}

int AddItem(lua_State *L) {
  const std::optional<lua_Integer> given = ItemIdAt(L, 2);
  if (!given || *given < 1 || *given > kItemIdMax)
    return luaL_error(
        L, "item must be a member of %s, an item or an item id from 1 to %I",
        kItemSet.Prefix().c_str(), kItemIdMax);
  const u32 item = static_cast<u32>(*given);
  const u32 count = static_cast<u32>(lua_tointeger(L, 3));
  const std::array<u32, 6> args{item, kGiveItemAdd, count, kGiveItemPopup,
                                0,    0};
  return YieldRequest(L, PlainRequest(SceneOp::GiveItem, args));
}

int AddGold(lua_State *L) {
  const u32 amount = static_cast<u32>(lua_tointeger(L, 2));
  const std::array<u32, 2> args{kGiveGoldPopup, amount};
  return YieldRequest(L, PlainRequest(SceneOp::GiveGold, args));
}

int OpenShop(lua_State *L) {
  const std::string call = LuaFunction::Running(L).Call();
  const std::optional<u32> shop = ShopNumberAt(L, 2);
  if (!shop)
    Raise(L, LuaField::Is(call, "shop",
                          "a whole number from 1 to 999 or what shop.Add "
                          "returned"));
  if (const std::optional<std::string> refused =
          GameTables::Get().ShopRefused(*shop))
    Raise(L, std::format("{} {}", call, *refused));
  const std::array<u32, 2> args{kShopKindItems, *shop};
  return YieldRequest(L, PlainRequest(SceneOp::ShopOpen, args));
}

int Wait(lua_State *L) {
  const u32 frames = static_cast<u32>(lua_tointeger(L, 2));
  const std::array<u32, 6> args{kWaitFrames, frames, 0, 0, 0, 0};
  return YieldRequest(L, PlainRequest(SceneOp::Wait, args));
}

int Battle(lua_State *L) {
  if (!LuaRunner::Get().Accepts(L))
    return Ended(L);
  const u32 entry = LuaRunner::Get().Enemy(L, 2);
  const u32 map = Game::Get().ScriptManTask().BattleMap();
  LuaRunner::Request request;
  const std::array<u32, kCloseDialogueArgs> closeArgs{0, 0};
  AppendRecord(request.words, SceneOp::CloseDialogue, closeArgs);
  const std::array<u32, kBattleArgs> args{
      entry, 0, map, 0, kBattleFlags, kBattleResume, 0, kBattleResume,
      0,     0, 0,   0, 0,            0};
  AppendRecord(request.words, SceneOp::Battle, args);
  request.doneOffset = static_cast<u32>(request.words.size() * sizeof(u32));
  request.battleReturns = ScriptManTask::BattleReturns();
  return YieldRequest(L, std::move(request));
}

int Prompt(lua_State *L) {
  if (!LuaRunner::Get().Accepts(L))
    return Ended(L);
  LuaRunner::Request request;
  bool altered = false;
  AppendMessage(L, 2, request, altered);

  const bool texts = lua_type(L, 3) == LUA_TTABLE;
  u32 count = 0;
  if (texts) {
    const lua_Integer length = luaL_len(L, 3);
    if (length < kPromptMin || length > kPromptMax)
      return luaL_error(L, "a prompt takes from %d to %d options",
                        static_cast<int>(kPromptMin),
                        static_cast<int>(kPromptMax));
    count = static_cast<u32>(length);
    for (lua_Integer i = 1; i <= length; ++i) {
      lua_rawgeti(L, 3, i);
      if (lua_type(L, -1) != LUA_TSTRING)
        return luaL_error(L, "prompt option %I must be a string", i);
      size_t size = 0;
      const char *chars = lua_tolstring(L, -1, &size);
      std::u16string option = MessageRecord::OptionText(std::string_view(chars, size), &altered);
      lua_pop(L, 1);
      if (option.empty())
        return luaL_error(L, "prompt option %I is empty", i);
      request.text.options.push_back(std::move(option));
    }
  } else {
    count = Argument(L, 3, kPromptMin, kPromptMax, "option count");
    if (count != kStockPromptCount)
      return luaL_error(L,
                        "a number of options only gives the stock Yes and "
                        "No, so it must be 2. Pass an array of strings for "
                        "more");
  }
  TakeSpeaker(L, 4, request);
  if (altered)
    LuaRunner::Get().WarnAlteredText();
  request.text.choiceFollows = !request.text.messages.empty();

  std::array<u32, kChoiceArgs> pairs;
  pairs.fill(kChoiceUnused);
  pairs[kChoiceHasDestination] = texts ? 1 : 0;
  pairs[kChoiceDestination] = texts ? MessageRecord::kChoiceDestination : 0;
  for (u32 i = 0; i < count; ++i) {
    pairs[kChoiceFirstPair + 2 * i] = kJumpAction;
    pairs[kChoiceFirstPair + 2 * i + 1] = i + 1;
  }
  request.choiceOffset = static_cast<u32>(request.words.size() * sizeof(u32));
  request.choiceCount = count;
  AppendRecord(request.words, SceneOp::Choice, pairs);

  request.doneOffset = static_cast<u32>(request.words.size() * sizeof(u32));
  for (u32 i = 0; i < count; ++i) {
    const std::array<u32, kLabelArgs> label{i + 1, 0};
    AppendRecord(request.words, SceneOp::Label, label);
  }
  return YieldRequest(L, std::move(request));
}

int Op(lua_State *L) {
  const std::string name = lua_tostring(L, 2);
  u32 index = kScriptOpCount;
  for (u32 i = 0; i < kScriptOpCount; ++i) {
    if (name == kScriptOpNames[i]) {
      index = i;
      break;
    }
  }
  if (index == kScriptOpCount)
    return luaL_error(L, "unknown opcode '%s'", name.c_str());

  const u32 opcode = kScriptOpFirst + index;
  for (SceneOp refused : kRefusedOps)
    if (static_cast<u32>(refused) == opcode)
      return luaL_error(L,
                        "'%s' cannot run from an entry function, use an if "
                        "or a loop in Lua instead",
                        name.c_str());

  const int count = lua_gettop(L) - 2;
  if (count > static_cast<int>(kMaxOpArgs))
    return luaL_error(L, "'%s' takes at most %d argument words", name.c_str(),
                      static_cast<int>(kMaxOpArgs));

  std::vector<u32> args;
  for (int i = 0; i < count; ++i)
    args.push_back(Argument(L, 3 + i, kArgMin, kArgMax, "argument word"));
  if (args.size() < kMinOpArgs)
    args.resize(kMinOpArgs, 0);
  return YieldRequest(L, PlainRequest(static_cast<SceneOp>(opcode), args));
}

// Calls fn(item, i) with a plain protected call, which is not a yield point, so
// a callback that calls an s: function or yields raises an error.
void CallListFunction(lua_State *L, int fn, int item, lua_Integer i,
                      const char *what) {
  lua_pushvalue(L, fn);
  lua_pushvalue(L, item);
  lua_pushinteger(L, i);
  if (lua_pcall(L, 2, 1, 0) != LUA_OK) {
    const char *message = lua_tostring(L, -1);
    luaL_error(L, "list %s for item %I: %s", what, i,
               message ? message : "error");
  }
}

std::string ListText(lua_State *L, int index, const char *what, lua_Integer i) {
  const int type = lua_type(L, index);
  if (type == LUA_TNIL)
    return {};
  if (type != LUA_TSTRING && type != LUA_TNUMBER)
    luaL_error(L, "list %s for item %I must return text", what, i);
  size_t length = 0;
  const char *chars = lua_tolstring(L, index, &length);
  return std::string(chars, length);
}

int ListFunction(lua_State *L, const char *key) {
  lua_getfield(L, 2, key);
  if (lua_isnil(L, -1)) {
    lua_pop(L, 1);
    return 0;
  }
  if (!lua_isfunction(L, -1))
    luaL_error(L, "list %s must be a function", key);
  return lua_gettop(L);
}

std::string ListOption(lua_State *L, const char *key) {
  lua_getfield(L, 2, key);
  std::string out;
  if (!lua_isnil(L, -1)) {
    if (lua_type(L, -1) != LUA_TSTRING)
      luaL_error(L, "list %s must be text", key);
    size_t length = 0;
    const char *chars = lua_tolstring(L, -1, &length);
    out.assign(chars, length);
  }
  lua_pop(L, 1);
  return out;
}

// The row text of an item with no label function: a string or number is its own
// text, and a table or object reads its name field.
std::string DefaultLabel(lua_State *L, int item, lua_Integer i) {
  const int type = lua_type(L, item);
  if (type == LUA_TSTRING || type == LUA_TNUMBER)
    return ListText(L, item, "label", i);
  if (type == LUA_TTABLE || type == LUA_TUSERDATA) {
    lua_getfield(L, item, "name");
    const int named = lua_type(L, -1);
    if (named == LUA_TSTRING || named == LUA_TNUMBER) {
      std::string out = ListText(L, -1, "label", i);
      lua_pop(L, 1);
      return out;
    }
    lua_pop(L, 1);
  }
  luaL_error(L, "list item %I has no text, pass label or give it a name", i);
  return {};
}

int OpenList(lua_State *L) {
  LuaRunner &runner = LuaRunner::Get();
  if (!runner.Accepts(L))
    return Ended(L);
  CheckYieldable(L);
  return YieldRequest(L, runner.BuildList(L));
}

int GetEntity(lua_State *L) {
  luaL_checkudata(L, 1, kDialogMeta);
  const u32 entryId = *static_cast<const u32 *>(lua_touserdata(L, 1));
  if (!LuaRunner::Get().Accepts(L))
    return Ended(L);
  LuaMap::MakeLive(L, entryId).push(L);
  return 1;
}

constexpr std::array<LuaField, 1> kDialogBattleArgs{{
    {.name = "enemy",
     .type = FieldType::kAny,
     .text = "The enemy entry. An integer is an enemy entry id.",
     .typeText = kLuaEntityText,
     .luaType = kLuaEntityType},
}};
constexpr std::array<LuaField, 2> kDialogSayArgs{{
    {.name = "message",
     .type = FieldType::kAny,
     .text = "The message. A message id, a string, or a list of 1 to 16 "
             "message ids and strings, one per page."},
    {.name = "speaker",
     .type = FieldType::kAny,
     .text = "The speaker of a string message. An Entity of an NPC on the "
             "map, or a model as map.AddNPC takes it. A table { speaker = "
             "false } shows a blank name plate."},
}};
constexpr std::array<LuaField, 2> kDialogAddItemArgs{{
    {.name = "item",
     .type = FieldType::kAny,
     .text = "The item. An ITEM_ member, a db.item row or an item id."},
    {.name = "count",
     .low = 1,
     .high = kItemCountMax,
     .required = true,
     .text = "The number to add. 1 to 99."},
}};
constexpr std::array<LuaField, 1> kDialogAddGoldArgs{{
    {.name = "amount",
     .low = 1,
     .high = kGoldMax,
     .required = true,
     .text = "The gold to add. 1 to 99999999."},
}};
constexpr std::array<LuaField, 1> kDialogWaitArgs{{
    {.name = "frames",
     .low = 0,
     .high = kFramesMax,
     .required = true,
     .text = "The number of frames to wait. 0 or more."},
}};
constexpr std::array<LuaField, 1> kDialogOpArgs{{
    {.name = "name",
     .type = FieldType::kText,
     .required = true,
     .text = "The name of the opcode. The arguments after it are its "
             "argument words, each -2147483648 to 4294967295."},
}};
constexpr std::array<LuaField, 1> kDialogOpenShopArgs{{
    {.name = "shop",
     .type = FieldType::kAny,
     .required = true,
     .text = "The shop. A shop number from 1 to 999 or the table shop.Add "
             "returns."},
}};
constexpr std::array<LuaField, 3> kDialogPromptArgs{{
    {.name = "message",
     .type = FieldType::kAny,
     .text = "The message. A message id or a string."},
    {.name = "options",
     .type = FieldType::kAny,
     .text = "The options. A list of 2 to 4 strings, or of 2 to 4 tables of "
             "a label and a function. A list of two functions, or the "
             "number 2, gives the stock Yes and No."},
    {.name = "speaker",
     .type = FieldType::kAny,
     .text = "The speaker of a string message. An Entity of an NPC on the "
             "map, or a model as map.AddNPC takes it. A table { speaker = "
             "false } shows a blank name plate."},
}};
constexpr std::array<LuaField, 1> kDialogListArgs{{
    {.name = "spec",
     .type = FieldType::kBlock,
     .required = true,
     .text = "The items of the list and how each row reads.",
     .table = "ListOptions"},
}};

constexpr std::array<LuaField, 9> kListOptionFields{{
    {.name = "items",
     .type = FieldType::kList,
     .required = true,
     .text = "The items of the list. 1 to 2000 values of any kind."},
    {.name = "title",
     .type = FieldType::kText,
     .text = "The text at the top of the list."},
    {.name = "label",
     .type = FieldType::kFunction,
     .text = "The function that returns the text of a row. It receives the "
             "item and its position. When nil, a string or number item is its "
             "own text, and a table or row item shows its name."},
    {.name = "value",
     .type = FieldType::kFunction,
     .text = "The function that returns the text at the right of a row, in "
             "the number font. It receives the item and its position. A nil "
             "result shows none."},
    {.name = "enabled",
     .type = FieldType::kFunction,
     .text = "The function that returns false to gray out a row. It "
             "receives the item and its position. The user cannot pick a gray "
             "row."},
    {.name = "description",
     .type = FieldType::kFunction,
     .text = "The function that returns the text under the list, at most "
             "two lines. It receives the item and its position, and runs when "
             "the cursor first reaches the row."},
    {.name = "start",
     .type = FieldType::kWhole,
     .low = 1,
     .high = kListItemsMax,
     .fallback = "1",
     .text = "The position the cursor starts on. 1 to the number of "
             "items."},
    {.name = "confirm",
     .type = FieldType::kText,
     .fallback = "Select",
     .text = "The footer text of the confirm button."},
    {.name = "cancel",
     .type = FieldType::kText,
     .fallback = "Back",
     .text = "The footer text of the cancel button."},
}};

constexpr std::array<LuaStruct, 1> kListStructs{{
    {.name = "ListOptions",
     .text = "The table Dialog:List takes. It sets the items of the "
             "list menu and how each row reads.",
     .fields = kListOptionFields},
}};

constexpr std::array<LuaReturn, 2> kDialogBattleReturns{{
    {"BATTLE_RESULT?",
     "The result of the battle, or nil when the battle did not run."},
    {"string?",
     "The reason outside the entry function that received the Dialog, 'Dialog:Battle works "
     "inside the entry function that received the Dialog, while that function "
     "runs'."},
}};
constexpr std::array<LuaReturn, 2> kDialogDoneReturns{{
    {"boolean?", "True when the call finished, or nil when the user skipped "
                "it."},
    {"string?",
     "The reason outside the entry function that received the Dialog, "
     "'Dialog:<method> works inside the entry function that received the "
     "Dialog, while that function runs'."},
}};
constexpr std::array<LuaReturn, 2> kDialogPromptReturns{{
    {"number?",
     "The position of the picked option, or the return value of the picked "
     "option function. nil when the user skipped the prompt."},
    {"string?",
     "The reason outside the entry function that received the Dialog, 'Dialog:Prompt works "
     "inside the entry function that received the Dialog, while that function "
     "runs'."},
}};
constexpr std::array<LuaReturn, 2> kDialogListReturns{{
    {"any?", "The picked item, or nil when the user canceled the list."},
    {"string?",
     "The reason outside the entry function that received the Dialog, 'Dialog:List works "
     "inside the entry function that received the Dialog, while that function "
     "runs'."},
}};
constexpr std::array<LuaReturn, 2> kDialogEntityReturns{{
    {"Entity?", "The entity the entry function runs for."},
    {"string?",
     "The reason outside the entry function that received the Dialog, 'Dialog:GetEntity works "
     "inside the entry function that received the Dialog, while that function "
     "runs'."},
}};

constexpr std::array<LuaFunction, 10> kDialogMethods{{
    {.kind = LuaKind::kMethod,
     .owner = "Dialog",
     .name = "Battle",
     .args = kDialogBattleArgs,
     .call = &Battle,
     .returns = kDialogBattleReturns,
     .text = "Starts a battle with an enemy and waits for it to end."},
    {.kind = LuaKind::kMethod,
     .owner = "Dialog",
     .name = "Say",
     .args = kDialogSayArgs,
     .call = &Say,
     .returns = kDialogDoneReturns,
     .text = "Shows message windows and waits until the user closes them."},
    {.kind = LuaKind::kMethod,
     .owner = "Dialog",
     .name = "AddItem",
     .args = kDialogAddItemArgs,
     .call = &AddItem,
     .returns = kDialogDoneReturns,
     .text = "Adds items to the inventory with the item popup."},
    {.kind = LuaKind::kMethod,
     .owner = "Dialog",
     .name = "AddGold",
     .args = kDialogAddGoldArgs,
     .call = &AddGold,
     .returns = kDialogDoneReturns,
     .text = "Adds gold to the party with the gold popup."},
    {.kind = LuaKind::kMethod,
     .owner = "Dialog",
     .name = "Wait",
     .args = kDialogWaitArgs,
     .call = &Wait,
     .returns = kDialogDoneReturns,
     .text = "Waits for a number of frames."},
    {.kind = LuaKind::kMethod,
     .owner = "Dialog",
     .name = "Op",
     .args = kDialogOpArgs,
     .call = &Op,
     .returns = kDialogDoneReturns,
     .text = "Runs one script opcode by name and waits for it to finish."},
    {.kind = LuaKind::kMethod,
     .owner = "Dialog",
     .name = "GetEntity",
     .call = &GetEntity,
     .returns = kDialogEntityReturns,
     .text = "Returns the entity the entry function runs for."},
    {.kind = LuaKind::kMethod,
     .owner = "Dialog",
     .name = "Prompt",
     .args = kDialogPromptArgs,
     .call = &Prompt,
     .returns = kDialogPromptReturns,
     .text = "Shows a message with options and waits for the user to pick "
             "one."},
    {.kind = LuaKind::kMethod,
     .owner = "Dialog",
     .name = "List",
     .args = kDialogListArgs,
     .call = &OpenList,
     .returns = kDialogListReturns,
     .text = "Opens a scrolling list menu and waits for the user to pick an "
             "item."},
    {.kind = LuaKind::kMethod,
     .owner = "Dialog",
     .name = "OpenShop",
     .args = kDialogOpenShopArgs,
     .call = &OpenShop,
     .returns = kDialogDoneReturns,
     .text = "Opens the item shop window with the buy list of a shop and "
             "waits until it closes."},
}};

// s:List is Lua around the C function so the call returns the picked item and
// not its index. The C function yields without a continuation, so the resume
// value comes back as its return value inside this wrapper.
constexpr const char *kListSource = R"(
local rawget = rawget
return function(raw)
  return function(s, spec)
    local index = raw(s, spec)
    if index then
      return rawget(spec.items, index)
    end
  end
end
)";

// s:Prompt is Lua around the C function so an option that carries a function
// runs it in the dialog, where it can yield again, and the call returns
// what it returned. The chunk is compiled in each state before a mod runs, so a
// mod that replaces a global cannot change what it calls.
constexpr const char *kPromptSource = R"(
local type, error = type, error
return function(raw)
  return function(s, prompt, options, speaker)
    local first = type(options) == "table" and options[1]
    if type(first) ~= "table" and type(first) ~= "function" then
      return raw(s, prompt, options, speaker)
    end
    local count = #options
    local labeled = type(first) == "table"
    local labels, functions = {}, {}
    for i = 1, count do
      local option = options[i]
      if labeled then
        if type(option) ~= "table" or type(option[1]) ~= "string" or type(option[2]) ~= "function" then
          error("prompt option " .. i .. " must be {label, function}", 2)
        end
        labels[i], functions[i] = option[1], option[2]
      else
        if type(option) ~= "function" then
          error("prompt option " .. i .. " must be a function", 2)
        end
        functions[i] = option
      end
    end
    local picked
    if labeled then
      picked = raw(s, prompt, labels, speaker)
    else
      picked = raw(s, prompt, count, speaker)
    end
    local fn = functions[picked]
    if fn then
      return fn()
    end
  end
end
)";

void SetDialogMethod(lua_State *L, const char *name) {
  luaL_getmetatable(L, kDialogMeta);
  lua_getfield(L, -1, "__index");
  lua_pushvalue(L, -3);
  lua_setfield(L, -2, name);
  lua_pop(L, 3);
}

void PushMethod(lua_State *L, const char *name) {
  luaL_getmetatable(L, kDialogMeta);
  lua_getfield(L, -1, "__index");
  lua_getfield(L, -1, name);
  lua_replace(L, -3);
  lua_pop(L, 1);
}

void PushArgument(lua_State *L, u32 entryId) {
  *static_cast<u32 *>(lua_newuserdatauv(L, sizeof(u32), 0)) = entryId;
  luaL_setmetatable(L, kDialogMeta);
}

} // namespace

std::span<const LuaStruct> LuaRunner::Structs() { return kListStructs; }

std::span<const LuaFunction> LuaRunner::Functions() { return kDialogMethods; }

void LuaRunner::BindMenu(lua_State *L) {
  luaL_newmetatable(L, kDialogMeta);
  lua_createtable(L, 0, static_cast<int>(kDialogMethods.size()));
  {
    sol::table methods(L, -1);
    LuaFunction::Bind(methods, kDialogMethods);
  }
  lua_setfield(L, -2, "__index");
  lua_pop(L, 1);

  if (luaL_loadbufferx(L, kPromptSource, std::strlen(kPromptSource), "=prompt",
                       "t") != LUA_OK ||
      lua_pcall(L, 0, 1, 0) != LUA_OK) {
    REXBD_ERROR("lua s:Prompt could not be built: {}", lua_tostring(L, -1));
    lua_pop(L, 1);
    return;
  }
  PushMethod(L, "Prompt");
  if (lua_pcall(L, 1, 1, 0) != LUA_OK) {
    REXBD_ERROR("lua s:Prompt could not be built: {}", lua_tostring(L, -1));
    lua_pop(L, 1);
    return;
  }
  SetDialogMethod(L, "Prompt");

  if (luaL_loadbufferx(L, kListSource, std::strlen(kListSource), "=list",
                       "t") != LUA_OK ||
      lua_pcall(L, 0, 1, 0) != LUA_OK) {
    REXBD_ERROR("lua s:List could not be built: {}", lua_tostring(L, -1));
    lua_pop(L, 1);
    return;
  }
  PushMethod(L, "List");
  if (lua_pcall(L, 1, 1, 0) != LUA_OK) {
    REXBD_ERROR("lua s:List could not be built: {}", lua_tostring(L, -1));
    lua_pop(L, 1);
    return;
  }
  SetDialogMethod(L, "List");
}

LuaRunner::ListRequest::~ListRequest() {
  if (mod && ref)
    mod->Release(ref);
}

LuaRunner::Request LuaRunner::BuildList(lua_State *L) const {
  LuaMod *mod = Owner();
  if (!mod)
    luaL_error(L, "the mod's Lua state is gone");
  luaL_checkstack(L, 16, "list");

  lua_getfield(L, 2, "items");
  if (!lua_istable(L, -1))
    luaL_error(L, "list items must be an array");
  const int items = lua_gettop(L);
  const lua_Integer count = luaL_len(L, items);
  if (count < 1 || count > kListItemsMax)
    luaL_error(L, "list takes from 1 to %I items", kListItemsMax);

  const int label = ListFunction(L, "label");
  const int value = ListFunction(L, "value");
  const int enabled = ListFunction(L, "enabled");
  const int description = ListFunction(L, "description");

  lua_Integer start = 1;
  lua_getfield(L, 2, "start");
  if (!lua_isnil(L, -1)) {
    int whole = 0;
    start = lua_tointegerx(L, -1, &whole);
    if (!whole || start < 1 || start > count)
      luaL_error(L, "list start must be a whole number from 1 to %I", count);
  }
  lua_pop(L, 1);

  ListMenu::Spec spec;
  spec.title = ListOption(L, "title");
  spec.confirm = ListOption(L, "confirm");
  spec.cancel = ListOption(L, "cancel");
  spec.start = static_cast<int>(start - 1);
  spec.rows.reserve(static_cast<size_t>(count));
  for (lua_Integer i = 1; i <= count; ++i) {
    lua_rawgeti(L, items, i);
    const int item = lua_gettop(L);
    ListMenu::Row row;
    if (label) {
      CallListFunction(L, label, item, i, "label");
      row.label = ListText(L, -1, "label", i);
      lua_pop(L, 1);
    } else {
      row.label = DefaultLabel(L, item, i);
    }
    if (value) {
      CallListFunction(L, value, item, i, "value");
      row.value = ListText(L, -1, "value", i);
      lua_pop(L, 1);
    }
    if (enabled) {
      CallListFunction(L, enabled, item, i, "enabled");
      row.enabled = lua_toboolean(L, -1) != 0;
      lua_pop(L, 1);
    }
    spec.rows.push_back(std::move(row));
    lua_pop(L, 1);
  }

  Request request;
  const std::array<u32, kCloseDialogueArgs> closeArgs{0, 0};
  AppendRecord(request.words, SceneOp::CloseDialogue, closeArgs);
  const std::array<u32, 6> parkArgs{kWaitFrames, kParkFrames, 0, 0, 0, 0};
  AppendRecord(request.words, SceneOp::Wait, parkArgs);
  request.doneOffset = static_cast<u32>(request.words.size() * sizeof(u32));

  request.list = std::make_shared<ListRequest>();
  request.list->spec = std::move(spec);
  if (description) {
    lua_createtable(L, 0, 2);
    lua_pushvalue(L, items);
    lua_setfield(L, -2, "items");
    lua_pushvalue(L, description);
    lua_setfield(L, -2, "description");
    request.list->ref = luaL_ref(L, LUA_REGISTRYINDEX);
    request.list->mod = mod;
  }
  return request;
}

LuaRunner &LuaRunner::Get() {
  static LuaRunner instance;
  return instance;
}

bool LuaRunner::HoldsTeardown(const Script &script) const {
  return phase_ == Phase::Running && script.UID() == active_.script.UID();
}

bool LuaRunner::OwnsRecord(u32 record) const {
  return buffer_ && record >= buffer_ && record - buffer_ < kBufferBytes;
}

bool LuaRunner::Accepts(lua_State *L) const {
  return phase_ == Phase::Running && active_.dialog &&
         active_.dialog->Thread() == L && !staged_;
}

void LuaRunner::Stage(Request request) { staged_ = std::move(request); }

std::optional<EntrySpeaker> LuaRunner::Speaker(lua_State *L, int index) const {
  if (lua_isnoneornil(L, index))
    return std::nullopt;
  if (!Accepts(L))
    luaL_error(L, "%s", kDialogEnded.data());
  return LuaMap::Speaker(L, index, active_.script);
}

u32 LuaRunner::Enemy(lua_State *L, int index) const {
  if (!Accepts(L))
    luaL_error(L, "%s", kDialogEnded.data());
  return LuaMap::EnemyEntry(L, index, active_.script);
}

void LuaRunner::WarnAlteredText() const {
  REXBD_WARN("lua [{}] text had characters the message window cannot "
             "draw, which were dropped or shown as ?",
             active_.folder);
}

LuaMod *LuaRunner::Owner() const {
  return active_.dialog ? active_.dialog->Owner() : nullptr;
}

void LuaRunner::Reset() {
  EndList();
  MessageRecord::CloseText();
  active_ = Active{};
  staged_.reset();
  phase_ = Phase::Idle;
}

void LuaRunner::DetachTitle() {
  active_ = Active{};
  staged_.reset();
  phase_ = Phase::Idle;
  buffer_ = 0;
  listError_.clear();
}

void LuaRunner::Close() {
  Script script = active_.script;
  const u32 entryId = active_.entryId;
  const bool hide = active_.hideOnClose;
  Reset();
  if (hide)
    script.HideEntry(entryId);
}

bool LuaRunner::HideDeferred(const Script &script, u32 entryId) const {
  return phase_ != Phase::Idle && active_.hideOnClose &&
         script.UID() == active_.script.UID() && entryId == active_.entryId;
}

bool LuaRunner::DeferHide(const Script &script, u32 entryId) {
  if (phase_ == Phase::Idle || active_.hideOnClose ||
      script.UID() != active_.script.UID() || entryId != active_.entryId ||
      script.EntryType(entryId) != SceneEntryType::Spawn)
    return false;
  active_.hideOnClose = true;
  return true;
}

bool LuaRunner::CancelHide(const Script &script, u32 entryId) {
  if (!HideDeferred(script, entryId))
    return false;
  active_.hideOnClose = false;
  return true;
}

bool LuaRunner::Execute(const Script &script, u32 mode, u32 &result) {
  switch (phase_) {
  case Phase::Idle:
    if (!LuaEntries::Get().Any() || !Start(script))
      return false;
    break;
  case Phase::Running:
    if (script.UID() != active_.script.UID())
      return false;
    break;
  case Phase::Finishing:
    if (script.UID() != active_.script.UID())
      return false;
    // A battle returns to the instruction buffer, wherever the program was.
    if (const u32 counter = active_.script.CurrentOp().Address();
        active_.request.battleReturns && counter >= buffer_ &&
        counter - buffer_ <= kBufferBytes)
      active_.script.SetProgram(active_.codeStart, active_.codeSize,
                                active_.codeStart + active_.codeSize);
    result = Script::ExecuteStock(script.Address(), mode);
    if (!active_.script.Entry())
      Close();
    return true;
  }
  result = RunFrame(mode);
  return true;
}

bool LuaRunner::PrepareBuffer() {
  if (buffer_)
    return true;
  buffer_ = mem::SystemAlloc(kBufferBytes, kBufferAlignment);
  if (!buffer_) {
    REXBD_ERROR("lua entries: could not allocate the instruction buffer");
    return false;
  }
  mem::Zero(buffer_, kBufferBytes);
  return true;
}

bool LuaRunner::Start(const Script &script) {
  const u32 entryId = script.EntryId();
  if (!entryId)
    return false;
  const DefinedEntry *entry = LuaEntries::Get().Find(script, entryId);
  if (!entry)
    return false;
  LuaMod *mod = LuaMods::Get().EntryOwner(script, entryId);
  if (!mod)
    return false;
  if (entry->stock && entry->definition.kind != EntryKind::Npc &&
      LuaEntries::Get().Spent(script, entryId))
    return false;

  const u32 codeStart = script.BlockCodeStart();
  const u32 codeSize = script.BlockCodeSize();
  if (!codeStart || !codeSize || script.BlockStart() != codeStart ||
      script.BlockSize() != codeSize ||
      script.CurrentOp().Address() != codeStart)
    return false;
  if (!PrepareBuffer())
    return false;

  const std::string map = script.Name();
  auto dialog = mod->StartDialog(
      script, entryId,
      [&](lua_State *L) { PushArgument(L, entryId); });
  if (!dialog)
    return false;

  Reset();
  active_.script = script;
  active_.entryId = entryId;
  active_.kind = entry->definition.kind;
  active_.local = entry->local;
  active_.spendOnce = entry->stock && entry->definition.kind != EntryKind::Npc;
  active_.opensLink =
      !entry->stock && entry->definition.kind == EntryKind::Link;
  active_.folder = mod->Info().folder;
  active_.map = map;
  active_.speaker = entry->definition.name;
  active_.gameNamed = entry->definition.kind == EntryKind::Npc &&
                      entry->definition.model && entry->definition.name.empty();
  active_.speakerModel =
      entry->definition.model ? entry->definition.model : kUnknownSpeakerModel;
  active_.codeStart = codeStart;
  active_.codeSize = codeSize;
  active_.dialog = std::move(dialog);
  phase_ = Phase::Running;
  if (active_.kind == EntryKind::Npc)
    active_.script.HoldEntryForTalk(entryId);
  return true;
}

u32 LuaRunner::RunFrame(u32 mode) {
  active_.dialog->NewFrame();
  u32 result = 0;
  u32 instructions = 0;
  while (phase_ == Phase::Running) {
    if (!active_.pending) {
      if (++instructions > kMaxInstructionsPerFrame) {
        Fail("more than " + std::to_string(kMaxInstructionsPerFrame) +
             " instructions in one frame");
        break;
      }
      if (!Advance())
        break;
    }
    if (active_.pending && active_.request.list && !TickList())
      break;
    result = Script::ExecuteStock(active_.script.Address(), mode);
    const Outcome outcome = Collect();
    if (outcome != Outcome::Continue)
      return result;
  }

  result = Script::ExecuteStock(active_.script.Address(), mode);
  if (!active_.script.Entry())
    Close();
  return result;
}

bool LuaRunner::Advance() {
  if (active_.opensLink && !active_.opened)
    return BeginOpenStep();

  Dialog &dialog = *active_.dialog;
  lua_State *thread = dialog.Thread();
  LuaMod *mod = Owner();
  if (!thread || !mod) {
    Fail("the mod's Lua state is gone");
    return false;
  }

  if (active_.started) {
    switch (active_.reply) {
    case Reply::Index:
      lua_pushinteger(thread, active_.replyIndex);
      break;
    case Reply::Nil:
      lua_pushnil(thread);
      break;
    case Reply::Won:
      sol::stack::push(
          thread, EnumMember::Of(kBattleResultSet, kBattleResultEntries[0]));
      break;
    case Reply::Lost:
      sol::stack::push(
          thread, EnumMember::Of(kBattleResultSet, kBattleResultEntries[1]));
      break;
    default:
      lua_pushboolean(thread, 1);
      break;
    }
  }
  active_.started = true;
  active_.reply = Reply::None;

  std::string error;
  switch (mod->Resume(dialog, 1, error)) {
  case ResumeResult::Yielded: {
    if (!staged_) {
      Fail("an entry function yielded without an instruction");
      return false;
    }
    Request request = std::move(*staged_);
    staged_.reset();
    if (!Write(request)) {
      Fail("the instruction could not be written");
      return false;
    }
    active_.request = std::move(request);
    active_.pending = true;
    if (active_.request.list)
      BeginList();
    return true;
  }
  case ResumeResult::Finished:
    return Finish();
  case ResumeResult::Failed:
    break;
  }
  Fail(error);
  return false;
}

bool LuaRunner::Write(const Request &request) {
  const std::string_view name =
      request.blankPlate ? std::string_view()
      : request.speaker  ? std::string_view(request.speaker->name)
                         : std::string_view(active_.speaker);
  const bool gameNamed =
      !request.blankPlate &&
      (request.speaker ? name.empty() : active_.gameNamed);
  const u32 model = request.blankPlate ? kUnknownSpeakerModel
                    : request.speaker  ? request.speaker->model
                                       : active_.speakerModel;
  if ((!request.text.messages.empty() || !request.text.options.empty()) &&
      !MessageRecord::OpenText(request.text,
                        gameNamed ? std::nullopt
                                  : std::optional<std::string_view>(name),
                        model))
    return false;
  ReleaseTrackedScriptOp();
  mem::Zero(buffer_, kBufferBytes);
  const u32 bytes = static_cast<u32>(request.words.size() * sizeof(u32));
  if (bytes) {
    auto *dest = mem::try_at<u32>(buffer_);
    if (!dest || !mem::readable(buffer_, bytes))
      return false;
    rex::memory::copy_and_swap(dest, request.words.data(),
                               request.words.size());
  }
  if (!active_.script.SetProgram(buffer_, bytes, buffer_))
    return false;
  active_.script.ClearPhase();
  return true;
}

LuaRunner::Outcome LuaRunner::Collect() {
  const u32 counter = active_.script.CurrentOp().Address();
  if (!counter) {
    Close();
    return Outcome::Gone;
  }
  if (active_.request.list) {
    if (active_.listState == ListMenu::State::Open)
      return Outcome::Waiting;
    active_.pending = false;
    if (active_.listState == ListMenu::State::Picked) {
      active_.reply = Reply::Index;
      active_.replyIndex = ListMenu::Get().Picked() + 1;
    } else {
      active_.reply = Reply::Nil;
    }
    EndList();
    active_.openStep = false;
    return Outcome::Continue;
  }

  const u32 done = buffer_ + active_.request.doneOffset;
  if (counter < done)
    return Outcome::Waiting;

  active_.pending = false;
  const bool skipped = TakeSkippedScriptOp(
      buffer_ + (active_.request.choiceCount ? active_.request.choiceOffset : 0));
  if (active_.request.battleReturns) {
    if (ScriptManTask::BattleReturns() == *active_.request.battleReturns)
      active_.reply = Reply::Nil;
    else
      active_.reply = ScriptManTask::BattleLost() ? Reply::Lost : Reply::Won;
  } else if (active_.request.choiceCount == 0) {
    active_.reply = skipped ? Reply::Nil : Reply::Done;
  } else {
    const i64 picked = (counter - done) / ScriptOpRecord_t::Bytes(kLabelArgs);
    if (skipped || picked < 1 || picked > active_.request.choiceCount) {
      active_.reply = Reply::Nil;
    } else {
      active_.reply = Reply::Index;
      active_.replyIndex = picked;
    }
  }

  active_.openStep = false;
  return Outcome::Continue;
}

bool LuaRunner::Finish() {
  SetReservedLocal();
  Conclude();
  return false;
}

bool LuaRunner::BeginOpenStep() {
  const std::array<u32, 6> args{kOpenStepSelf, kOpenStepAction, kOpenStepWait,
                                0,             0,               0};
  Request open = PlainRequest(SceneOp::NPCAction, args);
  if (!Write(open)) {
    Fail("the open step could not be written");
    return false;
  }
  active_.request = std::move(open);
  active_.pending = true;
  active_.openStep = true;
  active_.opened = true;
  return true;
}

void LuaRunner::Fail(const std::string &error) {
  REXBD_ERROR("lua [{}] {} entry {} removed: {}", active_.folder,
              active_.map, active_.entryId, error);
  if (LuaMod *mod = Owner())
    mod->RemoveEntry(active_.script, active_.entryId);
  SetReservedLocal();
  Conclude();
}

void LuaRunner::End(std::string_view reason) {
  if (phase_ != Phase::Running)
    return;
  REXBD_WARN("lua [{}] {} entry {} ended: {}", active_.folder, active_.map,
             active_.entryId, reason);
  SetReservedLocal();
  Conclude();
}

void LuaRunner::Init() {
  Events::Subscribe<PreModUnloaded>([this](const PreModUnloaded &e) {
    if (!e.owner)
      EndOwnedBy(e.folder, "its mod state closed");
  });
}

void LuaRunner::EndOwnedBy(std::string_view folder, std::string_view reason) {
  if (phase_ == Phase::Running && active_.folder == folder)
    End(reason);
}

void LuaRunner::SetReservedLocal() {
  if (active_.local)
    active_.script.SetLocalVar(active_.local, 1);
  else if (active_.spendOnce) {
    LuaEntries::Get().SetSpent(active_.script, active_.entryId);
    if (active_.kind == EntryKind::Zone)
      active_.script.HideEntry(active_.entryId);
  }
}

void LuaRunner::Conclude() {
  EndList();
  active_.dialog.reset();
  staged_.reset();
  ReleaseTrackedScriptOp();
  active_.script.SetProgram(active_.codeStart, active_.codeSize,
                            active_.codeStart + active_.codeSize);
  active_.script.ClearPhase();
  active_.pending = false;
  active_.openStep = false;
  phase_ = Phase::Finishing;
}

void LuaRunner::BeginList() {
  ListRequest &list = *active_.request.list;
  if (list.ref)
    list.spec.description = [this](int index) { return Describe(index); };
  listError_.clear();
  ListMenu::Get().Open(active_.script, std::move(list.spec));
  active_.listState = ListMenu::State::Open;
}

bool LuaRunner::TickList() {
  active_.listState = ListMenu::Get().Update();
  if (listError_.empty())
    return true;
  const std::string error = std::move(listError_);
  listError_.clear();
  Fail(error);
  return false;
}

void LuaRunner::EndList() {
  ListMenu::Get().Close();
  active_.request.list.reset();
  active_.listState = ListMenu::State::Idle;
  listError_.clear();
}

std::string LuaRunner::Describe(int index) {
  const ListRequest *list = active_.request.list.get();
  if (!list || !list->mod || !list->ref)
    return {};
  std::string text;
  std::string error;
  if (!list->mod->CallDescription(list->ref, index + 1, text, error)) {
    if (listError_.empty())
      listError_ = "list description for item " + std::to_string(index + 1) +
                   ": " + error;
    return {};
  }
  return text;
}

void LuaRunner::OnScriptGone(const Script &script) {
  if (script.UID() && phase_ != Phase::Idle &&
      active_.script.UID() == script.UID())
    Reset();
}

} // namespace bd::engine
