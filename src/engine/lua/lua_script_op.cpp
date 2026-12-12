/**
 * @file    engine/lua/lua_script_op.cpp
 * @brief   The OnPreScriptOpRun payload and the read-back of what a handler
 *          changed.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#include "engine/lua/lua_script_op.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include <sol/sol.hpp>

#include "core/memory_helpers.h"
#include "engine/events.h"
#include "engine/game.h"
#include "engine/gmk/gimmicks.h"
#include "engine/item_save_data.h"
#include "engine/lua/lua_events.h"
#include "engine/lua/lua_mods.h"
#include "engine/lua/lua_runner.h"
#include "engine/script/scene_file.h"
#include "engine/script/script.h"
#include "engine/script/script_man_task.h"
#include "engine/script/script_opcodes.h"

namespace bd::engine {

namespace {

constexpr lua_Integer kArgMin = INT32_MIN;
constexpr lua_Integer kArgMax = UINT32_MAX;

constexpr size_t kMaxArgWords =
    ScriptOpRecord_t::ArgCount(ScriptOpRecord_t::kMaxBytes);
constexpr size_t kGiveItemArg = 0;
constexpr size_t kGiveModeArg = 1;
constexpr size_t kGiveCountArg = 2;
constexpr size_t kGiveFlagsArg = 3;
constexpr size_t kGiveSpecialCountArg = 1;
constexpr u32 kGiveItemFromVar = 1u << 1;
constexpr u32 kGiveCountFromVar = 1u << 2;
constexpr size_t kAmountModeArg = 0;
constexpr size_t kAmountArg = 1;
constexpr u32 kAmountModeMask = 0xFFFF;
constexpr u32 kAmountModeAdd = 0;
constexpr u32 kAmountFromVar = 1u << 17;

struct Restore {
  u32 address = 0;
  u32 word = 0;
};

// Both are engine thread only. running is the instruction a handler has seen,
// kept until the script moves off it, so a later frame of the same instruction
// is not offered again.
struct OpState {
  bool subscribed = false;

  Script script;
  u32 scene = 0;
  u32 record = 0;
  std::array<Restore, kMaxArgWords> restores{};
  size_t restoreCount = 0;

  u32 skipAddress = 0;
  u32 skipOpcode = 0;
  u32 skippedRecord = 0;
};

OpState &State() {
  static OpState state;
  return state;
}

void ForgetRunning(OpState &s) {
  s.script = Script();
  s.scene = 0;
  s.record = 0;
  s.restoreCount = 0;
}

void Track(OpState &s, const Script &owner, u32 record) {
  s.script = owner;
  s.scene = owner.Scene().Address();
  s.record = record;
  s.restoreCount = 0;
}

void ClearSkip(OpState &s) {
  if (!s.skipAddress)
    return;
  mem::try_store<u32>(s.skipAddress, s.skipOpcode);
  s.skipAddress = 0;
}

// Nothing is written unless the script is the same object and still holds the
// same scene, so a map that went away takes its changes with it.
void ReleaseRunning(OpState &s) {
  if (s.record && s.script && s.script.Scene().Address() == s.scene)
    for (size_t i = 0; i < s.restoreCount; ++i)
      mem::try_store<u32>(s.restores[i].address, s.restores[i].word);
  ForgetRunning(s);
}

void Subscribe(OpState &s) {
  s.subscribed = true;
  Events::Subscribe<PreMapUnloaded>([](const PreMapUnloaded &) {
    OpState &state = State();
    ForgetRunning(state);
    state.skipAddress = 0;
  });
}

// Whether the instruction is an item add, or a gold or medal add from a scene
// script, which the item, gold and medal offers cover.
bool OffersAdd(u32 record, SceneOp op) {
  switch (op) {
  case SceneOp::GiveItem:
    return mem::try_load<u32>(record +
                              ScriptOpRecord_t::ArgOffset(kGiveModeArg)) != 0;
  case SceneOp::GiveItemSpecial:
    return true;
  case SceneOp::GiveGold:
  case SceneOp::GiveMedal:
    return (mem::try_load<u32>(record +
                               ScriptOpRecord_t::ArgOffset(kAmountModeArg)) &
            kAmountModeMask) == kAmountModeAdd &&
           !LuaRunner::Get().OwnsRecord(record);
  default:
    return false;
  }
}

// bdScriptOpGiveItem and op 5086.
std::optional<ItemOrigin> MarkItemOrigin(u32 scriptAddress, u32 record) {
  ItemOrigin origin{.source = ItemSource::kMod};
  if (!LuaRunner::Get().OwnsRecord(record)) {
    const Script owner(scriptAddress);
    if (!owner)
      return std::nullopt;
    const u32 entryId = owner.EntryId();
    origin.location = Gimmicks::Get().ChestAt(owner, entryId);
    if (origin.location) {
      origin.source = ItemSource::kChest;
    } else {
      origin.source = ItemSource::kScript;
      origin.location = Gimmicks::Get().ScriptAddAt(owner, entryId, record);
    }
  }
  ItemSaveData::SetOrigin(origin);
  return origin;
}

// bdScriptOpGiveGold and bdScriptOpMedalChange.
std::optional<ItemOrigin> AmountOrigin(u32 scriptAddress, u32 record) {
  const Script owner(scriptAddress);
  if (!owner)
    return std::nullopt;
  const u32 entryId = owner.EntryId();
  ItemOrigin origin{.source = ItemSource::kChest,
                    .location = Gimmicks::Get().ChestAt(owner, entryId)};
  if (!origin.location) {
    origin.source = ItemSource::kScript;
    origin.location = Gimmicks::Get().ScriptAddAt(owner, entryId, record);
  }
  return origin;
}

u32 GiveWord(const Script &owner, u32 word, bool fromVar) {
  if (!fromVar)
    return word;
  if (word < kSceneGlobalBase)
    return owner.LocalVar(word).value_or(0);
  return Game::Get().ScriptManTask().Vars().Global(word - kSceneGlobalBase);
}

// bdScriptOpGiveItem reads the item, mode, count and flags of op
// 5004, and op 5086 runs it on a record of item and count (0x821ADF68).
std::optional<PreItemAdded> GiveOf(const Script &owner,
                                   const ScriptOpCall &call,
                                   const ItemOrigin &origin) {
  u32 item = 0;
  u32 count = 0;
  switch (static_cast<SceneOp>(call.opcode)) {
  case SceneOp::GiveItem: {
    if (call.args.size() <= kGiveFlagsArg || call.args[kGiveModeArg] == 0)
      return std::nullopt;
    const u32 flags = call.args[kGiveFlagsArg];
    item = GiveWord(owner, call.args[kGiveItemArg], flags & kGiveItemFromVar);
    count = GiveWord(owner, call.args[kGiveCountArg], flags & kGiveCountFromVar);
    break;
  }
  case SceneOp::GiveItemSpecial:
    if (call.args.size() <= kGiveSpecialCountArg)
      return std::nullopt;
    item = call.args[kGiveItemArg];
    count = call.args[kGiveSpecialCountArg];
    break;
  default:
    return std::nullopt;
  }
  if (static_cast<i32>(item) <= 0 || static_cast<i32>(count) <= 0)
    return std::nullopt;
  return PreItemAdded{.itemId = item, .count = count, .origin = origin};
}

void SetAddedItem(ScriptOpCall &call, const ItemSaveData::Item &added) {
  call.args[kGiveItemArg] = added.id;
  if (static_cast<SceneOp>(call.opcode) == SceneOp::GiveItemSpecial) {
    call.args[kGiveSpecialCountArg] = added.count;
    return;
  }
  call.args[kGiveCountArg] = added.count;
  call.args[kGiveFlagsArg] &= ~(kGiveItemFromVar | kGiveCountFromVar);
}

bool OfferAmount(const Script &owner, ScriptOpCall &call,
                 const ItemOrigin &origin) {
  if (call.args.size() <= kAmountArg)
    return true;
  const u32 mode = call.args[kAmountModeArg];
  if ((mode & kAmountModeMask) != kAmountModeAdd)
    return true;
  const u32 amount =
      GiveWord(owner, call.args[kAmountArg], mode & kAmountFromVar);
  if (static_cast<i32>(amount) <= 0)
    return true;
  const std::optional<u32> added =
      static_cast<SceneOp>(call.opcode) == SceneOp::GiveGold
          ? RunPreGoldAdded({.amount = amount, .origin = origin})
          : RunPreMedalsAdded({.count = amount, .origin = origin});
  if (!added)
    return false;
  if (*added != amount) {
    call.args[kAmountArg] = *added;
    call.args[kAmountModeArg] = mode & ~kAmountFromVar;
  }
  return true;
}

// Whether a handler can see the origin, the payload or the change an
// instruction gets here.
bool Watched() {
  const LuaMods &mods = LuaMods::Get();
  return mods.HasHandlers(kLuaPreScriptOpRunEvent) ||
         mods.HasHandlers(kLuaPreItemAddedEvent) ||
         mods.HasHandlers(PostItemAdded::kName) ||
         mods.HasHandlers(ItemRemoved::kName) ||
         mods.HasHandlers(kLuaPreGoldAddedEvent) ||
         mods.HasHandlers(kLuaPreMedalsAddedEvent);
}

void Dispatch(u32 scriptAddress, u32 record) {
  OpState &s = State();
  if (!s.subscribed)
    Subscribe(s);

  ClearSkip(s);
  ItemSaveData::ClearOrigin();
  if (s.record == record && s.script.Is(scriptAddress))
    return;
  ReleaseRunning(s);

  const u32 opcodeAt =
      record + static_cast<u32>(offsetof(ScriptOpRecord_t, opcode));
  const u32 opcode = mem::try_load<u32>(opcodeAt);
  const SceneOp op = static_cast<SceneOp>(opcode);
  const bool offered = OffersAdd(record, op);
  if (!offered && !LuaMods::Get().HasHandlers(kLuaPreScriptOpRunEvent))
    return;
  const bool watched = !offered || Watched();
  std::optional<ItemOrigin> origin;
  std::optional<ItemOrigin> amountOrigin;
  if (offered && watched) {
    if (op == SceneOp::GiveGold || op == SceneOp::GiveMedal)
      amountOrigin = AmountOrigin(scriptAddress, record);
    else
      origin = MarkItemOrigin(scriptAddress, record);
    if (!origin && !amountOrigin &&
        !LuaMods::Get().HasHandlers(kLuaPreScriptOpRunEvent))
      return;
  }

  const u32 size = mem::try_load<u32>(
      record + static_cast<u32>(offsetof(ScriptOpRecord_t, size)));
  if (opcode < kScriptOpFirst || opcode >= kScriptOpFirst + kScriptOpCount ||
      size < sizeof(ScriptOpRecord_t) || size > ScriptOpRecord_t::kMaxBytes ||
      size % sizeof(be_u32) != 0 ||
      !mem::try_at<const be_u32>(record + size -
                                 static_cast<u32>(sizeof(be_u32))))
    return;

  const Script owner(scriptAddress);
  if (!owner)
    return;
  // Tracked like an offered add, so a handler added before its next frame
  // does not offer an add that may have run.
  if (!watched) {
    Track(s, owner, record);
    return;
  }

  const size_t argCount = ScriptOpRecord_t::ArgCount(size);
  std::array<u32, kMaxArgWords> original;
  std::array<u32, kMaxArgWords> args;
  for (size_t i = 0; i < argCount; ++i)
    original[i] = args[i] =
        mem::try_load<u32>(record + ScriptOpRecord_t::ArgOffset(i));

  const std::string scene = owner.SceneStem();
  ScriptOpCall call;
  call.opcode = opcode;
  call.scene = scene;
  call.entry = owner.EntryId();
  call.args = std::span<u32>(args.data(), argCount);
  RunScriptOp(call);
  const bool skippedByOp = call.skip;
  if (!call.skip && origin) {
    if (const std::optional<PreItemAdded> add = GiveOf(owner, call, *origin)) {
      const std::optional<ItemSaveData::Item> added = RunPreItemAdded(*add);
      if (!added)
        call.skip = true;
      else if (added->id != add->itemId || added->count != add->count)
        SetAddedItem(call, *added);
    }
  } else if (!call.skip && amountOrigin) {
    call.skip = !OfferAmount(owner, call, *amountOrigin);
  }

  if (call.skip) {
    if (skippedByOp)
      s.skippedRecord = record;
    if (mem::try_store<u32>(opcodeAt, opcode | kScriptOpDisabledBit)) {
      s.skipAddress = opcodeAt;
      s.skipOpcode = opcode;
    }
    return;
  }

  Track(s, owner, record);
  for (size_t i = 0; i < argCount; ++i) {
    if (args[i] == original[i])
      continue;
    const u32 address = record + ScriptOpRecord_t::ArgOffset(i);
    if (mem::try_store<u32>(address, args[i]))
      s.restores[s.restoreCount++] = {address, original[i]};
  }
}

void AfterExecute() {
  OpState &s = State();
  ClearSkip(s);
  ItemSaveData::ClearOrigin();
  if (!s.record)
    return;
  if (!s.script)
    ForgetRunning(s);
  else if (s.script.CurrentOp().Address() != s.record)
    ReleaseRunning(s);
}

void RawField(lua_State *L, int table, const char *key) {
  lua_pushstring(L, key);
  lua_rawget(L, table < 0 ? table - 1 : table);
}

void PushPayload(lua_State *L, const ScriptOpCall &call) {
  sol::state_view lua(L);
  sol::table t = lua.create_table();
  const u32 index = call.opcode - kScriptOpFirst;
  t["name"] = kScriptOpNames[index];
  t["opcode"] = static_cast<lua_Integer>(call.opcode);
  t["scene"] = std::string(call.scene);
  t["entry"] = static_cast<lua_Integer>(call.entry);
  sol::table args = lua.create_table(static_cast<int>(call.args.size()), 0);
  for (size_t i = 0; i < call.args.size(); ++i)
    args[i + 1] = static_cast<lua_Integer>(call.args[i]);
  t["args"] = args;
  t.push(L);
}

// Raw reads only, so a metatable a handler set on the payload cannot raise
// out of here. The payload is on top of the stack and stays there.
void ReadBack(lua_State *L, ScriptOpCall &call) {
  RawField(L, -1, "args");
  if (lua_istable(L, -1)) {
    for (size_t i = 0; i < call.args.size(); ++i) {
      lua_rawgeti(L, -1, static_cast<lua_Integer>(i + 1));
      int isNumber = 0;
      const lua_Integer v =
          lua_type(L, -1) == LUA_TNUMBER ? lua_tointegerx(L, -1, &isNumber) : 0;
      if (isNumber && v >= kArgMin && v <= kArgMax)
        call.args[i] = static_cast<u32>(v);
      lua_pop(L, 1);
    }
  }
  lua_pop(L, 1);
}

constexpr std::array<LuaField, 5> kPayloadFields{{
    {.name = "name",
     .type = FieldType::kText,
     .text = "The name of the opcode."},
    {.name = "opcode",
     .type = FieldType::kNumber,
     .text = "The opcode number."},
    {.name = "scene",
     .type = FieldType::kText,
     .text = "The name of the scene the instruction belongs to."},
    {.name = "entry",
     .type = FieldType::kWhole,
     .low = 0,
     .high = UINT32_MAX,
     .text = "The id of the entry that runs the instruction."},
    {.name = "args",
     .type = FieldType::kList,
     .text = "The argument words of the instruction. Each is -2147483648 to "
             "4294967295. A handler can change them. The instruction runs "
             "with the values the list holds when the handlers return."},
}};

constexpr std::array<LuaStruct, 1> kPayloadStructs{{
    {.name = "ScriptOp",
     .text = "The table OnPreScriptOpRun receives for a scene script "
             "instruction about to run.",
     .fields = kPayloadFields},
}};

} // namespace

std::span<const LuaStruct> ScriptOpStructs() { return kPayloadStructs; }

void RunScriptOp(ScriptOpCall &call) {
  auto &mods = LuaMods::Get();
  if (call.opcode < kScriptOpFirst ||
      call.opcode >= kScriptOpFirst + kScriptOpCount ||
      !mods.HasHandlers(kLuaPreScriptOpRunEvent))
    return;
  mods.Forward(
      kLuaPreScriptOpRunEvent,
      [&call](lua_State *L) {
        PushPayload(L, call);
        return i32{1};
      },
      [&call](lua_State *L) { ReadBack(L, call); },
      [&call](lua_State *L) -> std::optional<std::string> {
        call.skip = lua_isboolean(L, -1) && lua_toboolean(L, -1);
        return std::nullopt;
      });
}

void OnScriptOpDispatch(u32 script, u32 record) { Dispatch(script, record); }

void AfterScriptExecute() { AfterExecute(); }

void ReleaseTrackedScriptOp() {
  OpState &s = State();
  ClearSkip(s);
  ReleaseRunning(s);
  s.skippedRecord = 0;
}

bool TakeSkippedScriptOp(u32 record) {
  OpState &s = State();
  const bool skipped = s.skippedRecord == record;
  s.skippedRecord = 0;
  return skipped;
}

void ResetScriptOp() {
  OpState &s = State();
  const bool subscribed = s.subscribed;
  s = OpState{};
  s.subscribed = subscribed;
}

} // namespace bd::engine
