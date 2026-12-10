/**
 * @file    engine/gimmicks.cpp
 * @brief   The rows come from the stage the engine has loaded, the live state
 *          from the field's script variable block.
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "engine/gimmicks.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <format>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <rex/ppc/hook.h>

#include "core/logging.h"
#include "core/memory_helpers.h"
#include "engine/events.h"
#include "engine/game.h"
#include "engine/scene_file.h"
#include "engine/script.h"
#include "engine/script_man_task.h"
#include "engine/script_vars.h"
#include "engine/state_layout.h"
#include "vfs/vfs.h"

// Both take the gimmick instance, three floats and a part index, where an
// index below zero means every part.
REX_IMPORT(__imp__Gimmick__SetPosition, GmkSetPosition,
           void(u32, f64, f64, f64, u32));
REX_IMPORT(__imp__Gimmick__SetRotation, GmkSetRotation,
           void(u32, f64, f64, f64, u32));
// Slot 10 of the shared base, taking the visible word and a part index.
REX_IMPORT(__imp__Gimmick__SetVisibility, GmkSetVisibility,
           void(u32, u32, u32));

REX_IMPORT(__imp__bdScriptEvaluateConditions, ScriptEvaluateConditions,
           u32(u32, u32));

namespace bd::engine {

namespace {

// A search point with this flag carries none, and respawns every map load.
constexpr u32 kNoFlag = 0xFFFF;

constexpr u32 kFlagDumpThreshold = 8;

constexpr u32 kMaxSceneEntries = 8192;
constexpr u32 kMaxEntryBlocks = 512;
constexpr u32 kMaxSearchPoints = 1024;
constexpr u32 kMaxFlagListCount = 4096;

constexpr u32 kChestTypeDataSmall = 0x10001;
constexpr u32 kChestTypeDataLarge = 0xC0001;

constexpr u32 kGiveItemAdd = 1;
constexpr u32 kGiveModeParam = 1;
constexpr u32 kGiveFlagsParam = 3;
constexpr u32 kGiveItemFromVar = 1u << 1;
constexpr u32 kGiveAmountAdd = 0x10000;
constexpr u32 kAmountModeMask = 0xFFFF;
constexpr u32 kAmountModeAdd = 0;

constexpr u32 kSetVariableParamCount = 4;
constexpr u32 kSetVariableAssign = 0;
constexpr u32 kSetVariableLiteral = 0;

constexpr u32 kOpensAtMin = 1;
constexpr u32 kOpensAtMax = 255;

constexpr u32 kAreaDivisor = 100;
constexpr u32 kSceneAreaModulus = 10000;
constexpr u32 kIndoorAreaScale = 10000;

constexpr size_t kItemSetParams = 2;
constexpr u32 kItemSetGold = 1000;
constexpr u32 kItemSetMedals = 2000;

constexpr size_t kSearchNameColumn = 1;
constexpr size_t kSearchFlagColumn = 11;
constexpr size_t kSearchTypeColumn = 12;
constexpr size_t kSearchItemColumn = 13;
constexpr size_t kSearchDeleteColumn = 20;
constexpr std::string_view kSearchDeleteMark = "#";
constexpr std::array<std::string_view, kSearchKindCount> kSearchTypeNames{
    "NONE", "MESS", "ITEM", "GOLD", "HEAL", "DAMG",
    "STAT", "MEDL", "LOCK", "KUSA", "PARA"};

struct FlagList_t {
  /* 0x00 */ be_u32 count;
  /* 0x04 */ be_u32 ids;
  /* 0x08 */ be_u32 colors;
};
static_assert(offsetof(FlagList_t, count) == 0x00);
static_assert(offsetof(FlagList_t, ids) == 0x04);
static_assert(offsetof(FlagList_t, colors) == 0x08);

struct FlagEntry {
  u32 flag = 0;
  u32 color = 0;
};

struct PointRow {
  u32 flag = kNoFlag;
  GimmickKind kind = GimmickKind::Nothing;
  u32 opensAt = 0;
  Vec3 pos{};
  std::optional<u32> item;
};

struct ChestRow {
  u32 entryId = 0;
  u32 flag = 0;
  u32 opensAt = kOpensAtMin;
  Vec3 pos{};
  std::optional<u32> item;
};

struct BarrierRow {
  u32 flag = 0;
  BarrierColor color = BarrierColor::Blue;
  Vec3 pos{};
};

struct EntryFacts {
  u32 id = 0;
  Vec3 pos{};
  SceneEntryType type = SceneEntryType::Spawn;
  bool anyGive = false;
  bool hasLiveGive = false;
  GimmickKind firstLiveGive = GimmickKind::Nothing;
  std::optional<GimmickKind> firstAdd;
  std::optional<u32> firstAddItem;
  std::set<u32> sets;
  std::map<u32, u32> assigned;
  std::map<u32, u32> assignedAfterGive;
  std::set<u32> gates;
  std::set<u32> types;
};

struct GiveTrail {
  bool armed = false;
  std::set<u32> written;
};

std::vector<FlagEntry> ReadFlagList(u32 listAddress, bool withColor) {
  std::vector<FlagEntry> out;
  const auto *list = mem::try_at<const FlagList_t>(listAddress);
  if (!list)
    return out;

  const u32 count = static_cast<u32>(list->count);
  const u32 ids = static_cast<u32>(list->ids);
  const u32 colors = static_cast<u32>(list->colors);
  if (!count || count > kMaxFlagListCount || !ids)
    return out;

  out.reserve(count);
  for (u32 i = 0; i < count; ++i) {
    const u32 offset = i * sizeof(u32);
    const auto *id = mem::try_at<const be_u32>(ids + offset);
    if (!id)
      break;
    FlagEntry entry;
    entry.flag = static_cast<u32>(*id);
    if (withColor && colors)
      entry.color = mem::try_load<u32>(colors + offset);
    out.push_back(entry);
  }
  return out;
}

bool IsAmountAdd(const SceneInstruction &ins) {
  return !ins.params.empty() && (static_cast<u32>(ins.params[0]) &
                                 kAmountModeMask) == kAmountModeAdd;
}

std::optional<GimmickKind> AddKind(const SceneInstruction &ins) {
  switch (static_cast<SceneOp>(ins.opcode)) {
  case SceneOp::GiveItem:
    if (ins.params.size() > kGiveModeParam &&
        static_cast<u32>(ins.params[kGiveModeParam]) != 0)
      return GimmickKind::Item;
    return std::nullopt;
  case SceneOp::GiveItemSpecial:
    return GimmickKind::Item;
  case SceneOp::GiveGold:
    return IsAmountAdd(ins) ? std::optional(GimmickKind::Gold) : std::nullopt;
  case SceneOp::GiveMedal:
    return IsAmountAdd(ins) ? std::optional(GimmickKind::Medal)
                            : std::nullopt;
  default:
    return std::nullopt;
  }
}

std::optional<u32> AddedItem(const SceneInstruction &ins) {
  if (ins.params.empty())
    return std::nullopt;
  if (static_cast<SceneOp>(ins.opcode) == SceneOp::GiveItem &&
      (ins.params.size() <= kGiveFlagsParam ||
       (static_cast<u32>(ins.params[kGiveFlagsParam]) & kGiveItemFromVar)))
    return std::nullopt;
  return static_cast<u32>(ins.params[0]);
}

void RecordLiveGive(EntryFacts &facts, GiveTrail &trail, GimmickKind kind) {
  trail.armed = true;
  trail.written.clear();
  if (facts.hasLiveGive)
    return;
  facts.hasLiveGive = true;
  facts.firstLiveGive = kind;
}

void ReadInstruction(EntryFacts &facts, GiveTrail &trail,
                     const SceneInstruction &ins) {
  if (!facts.firstAdd) {
    facts.firstAdd = AddKind(ins);
    if (facts.firstAdd == GimmickKind::Item)
      facts.firstAddItem = AddedItem(ins);
  }
  switch (static_cast<SceneOp>(ins.opcode)) {
  case SceneOp::SetVariable:
  case SceneOp::SetVariableAlt: {
    if (ins.params.size() < kSetVariableParamCount)
      break;
    const u32 dest = static_cast<u32>(ins.params[0]);
    const u32 op = static_cast<u32>(ins.params[1]);
    const u32 source = static_cast<u32>(ins.params[2]);
    const u32 value = static_cast<u32>(ins.params[3]);
    if (dest < kSceneGlobalBase)
      break;
    const u32 global = dest - kSceneGlobalBase;
    facts.sets.insert(global);
    if (op == kSetVariableAssign && source == kSetVariableLiteral) {
      u32 &held = facts.assigned[global];
      held = std::max(held, value);
      if (trail.armed && trail.written.insert(global).second) {
        const auto [it, fresh] =
            facts.assignedAfterGive.try_emplace(global, value);
        if (!fresh)
          it->second = std::min(it->second, value);
      }
    }
    break;
  }
  case SceneOp::GiveItem:
  case SceneOp::GiveItemSpecial:
    facts.anyGive = true;
    if (ins.params.size() >= 2 &&
        static_cast<u32>(ins.params[1]) == kGiveItemAdd)
      RecordLiveGive(facts, trail, GimmickKind::Item);
    break;
  case SceneOp::GiveGold:
    facts.anyGive = true;
    if (!ins.params.empty() &&
        static_cast<u32>(ins.params[0]) == kGiveAmountAdd)
      RecordLiveGive(facts, trail, GimmickKind::Gold);
    break;
  case SceneOp::GiveMedal:
    facts.anyGive = true;
    if (!ins.params.empty() &&
        static_cast<u32>(ins.params[0]) == kGiveAmountAdd)
      RecordLiveGive(facts, trail, GimmickKind::Medal);
    break;
  default:
    break;
  }
}

using InstructionFn = std::function<void(u32 at, const SceneInstruction &ins)>;

void ForEachLiveInstruction(const SceneBlock &block, const InstructionFn &fn) {
  u32 at = block.CodeStart();
  block.ForEachInstruction([&at, &fn](const SceneInstruction &ins) {
    const u32 here = at;
    at += ScriptOpRecord_t::Bytes(ins.params.size());
    fn(here, ins);
  });
}

void ForEachImageInstruction(const SceneImageBlock &block,
                             const InstructionFn &fn) {
  const std::vector<u32> &code = block.bytecode;
  std::vector<be_u32> params;
  for (size_t word = 0; code.size() - word >= kScriptOpHeaderWords;) {
    const u32 size = code[word + kScriptOpSizeWord];
    if (size < sizeof(ScriptOpRecord_t) || size > ScriptOpRecord_t::kMaxBytes ||
        size % sizeof(u32) != 0 || size / sizeof(u32) > code.size() - word)
      return;
    const auto first = code.begin() + static_cast<std::ptrdiff_t>(
                                          word + kScriptOpHeaderWords);
    params.assign(first, code.begin() + static_cast<std::ptrdiff_t>(
                                            word + size / sizeof(u32)));
    fn(static_cast<u32>(word * sizeof(u32)),
       SceneInstruction{code[word], std::span<const be_u32>(params)});
    word += size / sizeof(u32);
  }
}

void ReadGate(EntryFacts &facts, const SceneCondition &cond) {
  if (cond.type == kSceneConditionVariable && cond.operand >= kSceneGlobalBase)
    facts.gates.insert(cond.operand - kSceneGlobalBase);
}

EntryFacts ReadEntry(const SceneEntry &entry) {
  EntryFacts facts;
  facts.id = entry.Id();
  facts.pos = entry.Position();
  facts.type = entry.Type();

  SceneBlock block = entry.FirstBlock();
  for (u32 n = 0; block && n < kMaxEntryBlocks; ++n) {
    facts.types.insert(block.TypeData());
    for (u32 c = 0; c < kSceneConditionCount; ++c)
      ReadGate(facts, block.Condition(c));
    GiveTrail trail;
    block.ForEachInstruction([&facts, &trail](const SceneInstruction &ins) {
      ReadInstruction(facts, trail, ins);
    });
    block = block.Next();
  }
  return facts;
}

EntryFacts ReadImageEntry(const SceneImageEntry &entry,
                          std::span<const SceneImageBlock> blocks) {
  EntryFacts facts;
  facts.id = entry.id;
  facts.pos = Vec3{entry.x, entry.y, entry.z};
  facts.type = entry.type;

  for (const SceneImageBlock &block : blocks) {
    facts.types.insert(block.typeData);
    for (const SceneCondition &cond : block.conditions)
      ReadGate(facts, cond);
    GiveTrail trail;
    ForEachImageInstruction(
        block, [&facts, &trail](u32, const SceneInstruction &ins) {
          ReadInstruction(facts, trail, ins);
        });
  }
  return facts;
}

u32 OpensAtFor(const EntryFacts &facts, u32 flag) {
  u32 value = 0;
  if (const auto it = facts.assignedAfterGive.find(flag);
      it != facts.assignedAfterGive.end())
    value = it->second;
  else if (const auto held = facts.assigned.find(flag);
           held != facts.assigned.end())
    value = held->second;
  return std::clamp(value, kOpensAtMin, kOpensAtMax);
}

bool IsChestType(const EntryFacts &facts) {
  return facts.types.count(kChestTypeDataSmall) != 0 ||
         facts.types.count(kChestTypeDataLarge) != 0;
}

std::optional<ExitKind> ExitKindOf(const SceneBlock &block) {
  ExitKind kind = ExitKind::WalkIn;
  switch (block.Type()) {
  case SceneBlockType::WalkIn: kind = ExitKind::WalkIn; break;
  case SceneBlockType::Confirm: kind = ExitKind::Confirm; break;
  default: return std::nullopt;
  }
  if (!block.CodeSize())
    return std::nullopt;
  bool changesMap = false;
  block.ForEachInstruction([&changesMap](const SceneInstruction &ins) {
    const auto op = static_cast<SceneOp>(ins.opcode);
    changesMap = changesMap || op == SceneOp::MapChange ||
                 op == SceneOp::DownloadMapChange;
  });
  return changesMap ? std::optional<ExitKind>(kind) : std::nullopt;
}

void CollectExitBlocks(const SceneEntry &entry,
                       std::map<u32, ExitKind> &blocks) {
  SceneBlock block = entry.FirstBlock();
  for (u32 n = 0; block && n < kMaxEntryBlocks; ++n) {
    if (const std::optional<ExitKind> kind = ExitKindOf(block))
      blocks.emplace(block.Address(), *kind);
    block = block.Next();
  }
}

bool PointTrackable(const PointRow &p) {
  return p.opensAt != 0 || p.flag != kNoFlag;
}

bool PointCollected(const ScriptVars &vars, const PointRow &p) {
  if (p.opensAt)
    return vars.Global(p.flag) >= p.opensAt;
  return vars.Flag(p.flag) != 0;
}

u32 PointValue(const ScriptVars &vars, const PointRow &p) {
  return p.opensAt ? vars.Global(p.flag) : vars.Flag(p.flag);
}

bool IsSearchLocation(const PointRow &p) {
  return p.opensAt == 0 && p.flag <= ScriptVars::kFlagMax &&
         (p.kind == GimmickKind::Nothing || p.kind == GimmickKind::Item ||
          p.kind == GimmickKind::Gold || p.kind == GimmickKind::Medal);
}

ItemLocationKey ChestLocation(std::string_view stem, const ChestRow &c) {
  ItemLocationKey out;
  out.key = std::format("{}/chest/{}", stem, c.entryId);
  out.source = ItemSource::kChest;
  out.map = std::string(stem);
  out.entry = c.entryId;
  out.var = c.flag + kSceneGlobalBase;
  out.value = c.opensAt;
  out.item = c.item;
  return out;
}

ItemLocationKey SearchLocation(std::string_view stem, const PointRow &p) {
  ItemLocationKey out;
  out.key = std::format("{}/search/{}", stem, p.flag);
  out.source = ItemSource::kSearchPoint;
  out.map = std::string(stem);
  out.flag = p.flag;
  out.item = p.item;
  out.kind = static_cast<u32>(p.kind);
  return out;
}

struct EntryAdd {
  u32 at = 0;
  u32 n = 0;
  GimmickKind kind = GimmickKind::Item;
  std::optional<u32> item;
  std::optional<u32> var;
  std::optional<u32> value;
};

class AddTrail {
public:
  void StartBlock() { armed_ = false; }

  void Read(u32 at, const SceneInstruction &ins) {
    if (const std::optional<GimmickKind> kind = AddKind(ins)) {
      adds_.push_back({.at = at,
                       .n = static_cast<u32>(adds_.size()) + 1,
                       .kind = *kind,
                       .item = *kind == GimmickKind::Item ? AddedItem(ins)
                                                          : std::nullopt});
      armed_ = true;
      return;
    }
    const SceneOp op = static_cast<SceneOp>(ins.opcode);
    if (!armed_ ||
        (op != SceneOp::SetVariable && op != SceneOp::SetVariableAlt) ||
        ins.params.size() < kSetVariableParamCount)
      return;
    const u32 dest = static_cast<u32>(ins.params[0]);
    if (dest < kSceneGlobalBase ||
        static_cast<u32>(ins.params[1]) != kSetVariableAssign ||
        static_cast<u32>(ins.params[2]) != kSetVariableLiteral)
      return;
    adds_.back().var = dest;
    adds_.back().value = static_cast<u32>(ins.params[3]);
    armed_ = false;
  }

  std::vector<EntryAdd> Adds() { return std::move(adds_); }

private:
  std::vector<EntryAdd> adds_;
  bool armed_ = false;
};

std::vector<EntryAdd> AddsOf(const SceneEntry &entry) {
  AddTrail trail;
  SceneBlock block = entry.FirstBlock();
  for (u32 b = 0; block && b < kMaxEntryBlocks; ++b, block = block.Next()) {
    trail.StartBlock();
    ForEachLiveInstruction(block,
                           [&trail](u32 at, const SceneInstruction &ins) {
                             trail.Read(at, ins);
                           });
  }
  return trail.Adds();
}

std::vector<EntryAdd> AddsOf(std::span<const SceneImageBlock> blocks) {
  AddTrail trail;
  for (const SceneImageBlock &block : blocks) {
    trail.StartBlock();
    ForEachImageInstruction(block,
                            [&trail](u32 at, const SceneInstruction &ins) {
                              trail.Read(at, ins);
                            });
  }
  return trail.Adds();
}

ItemLocationKey ScriptLocation(std::string_view stem, u32 entryId,
                               const EntryAdd &add) {
  ItemLocationKey out;
  out.key = std::format("{}/entry/{}/{}", stem, entryId, add.n);
  out.source = ItemSource::kScript;
  out.map = std::string(stem);
  out.entry = entryId;
  out.var = add.var;
  out.value = add.value;
  out.item = add.item;
  return out;
}

struct EntryAdds {
  u32 entryId = 0;
  std::vector<EntryAdd> adds;
};

struct Classified {
  std::vector<PointRow> points;
  std::vector<ChestRow> chests;
};

Classified Classify(const std::vector<EntryFacts> &entries,
                    const std::vector<FlagEntry> &chestList) {
  Classified out;
  std::set<u32> chestFlags;
  for (const FlagEntry &e : chestList)
    chestFlags.insert(e.flag);

  for (const EntryFacts &facts : entries) {
    if (facts.type != SceneEntryType::Link || !facts.hasLiveGive ||
        facts.assigned.empty())
      continue;

    u32 flag = facts.assigned.begin()->first;
    for (u32 gate : facts.gates) {
      if (facts.assigned.count(gate)) {
        flag = gate;
        break;
      }
    }
    if (chestFlags.count(flag) || IsChestType(facts)) {
      chestFlags.insert(flag);
      continue;
    }

    PointRow row;
    row.flag = flag;
    row.kind = facts.firstLiveGive;
    row.opensAt = OpensAtFor(facts, flag);
    row.pos = facts.pos;
    out.points.push_back(row);
  }

  for (u32 flag : chestFlags) {
    const EntryFacts *placed = nullptr;
    for (const EntryFacts &facts : entries) {
      if (facts.anyGive && facts.sets.count(flag))
        placed = &facts;
    }
    if (!placed)
      continue;
    ChestRow row;
    row.entryId = placed->id;
    row.flag = flag;
    row.opensAt = OpensAtFor(*placed, flag);
    row.pos = placed->pos;
    if (placed->firstAdd == GimmickKind::Item)
      row.item = placed->firstAddItem;
    out.chests.push_back(row);
  }
  return out;
}

std::vector<ItemLocationKey>
ScriptLocations(std::string_view stem, const std::vector<EntryAdds> &entries,
                const std::vector<ChestRow> &chests) {
  std::vector<ItemLocationKey> out;
  for (const EntryAdds &entry : entries) {
    const bool chest =
        std::any_of(chests.begin(), chests.end(), [&entry](const ChestRow &c) {
          return c.entryId == entry.entryId;
        });
    if (chest)
      continue;
    for (const EntryAdd &add : entry.adds)
      out.push_back(ScriptLocation(stem, entry.entryId, add));
  }
  return out;
}

std::vector<ItemLocationKey>
ListLocations(std::string_view stem, const std::vector<ChestRow> &chests,
              const std::vector<PointRow> &points,
              const std::vector<ItemLocationKey> &scripts) {
  std::vector<ItemLocationKey> out;
  for (const ChestRow &c : chests)
    out.push_back(ChestLocation(stem, c));
  for (const PointRow &p : points)
    if (IsSearchLocation(p))
      out.push_back(SearchLocation(stem, p));
  out.insert(out.end(), scripts.begin(), scripts.end());
  return out;
}

struct ItemSetTable_t {
  /* 0x00 */ be_u32 count;
  /* 0x04 */ be_u32 records;
};
static_assert(offsetof(ItemSetTable_t, count) == 0x00);
static_assert(offsetof(ItemSetTable_t, records) == 0x04);

struct ItemSetRecord_t {
  /* 0x00 */ be_u32 placement;
  /* 0x04 */ be_u32 item;
  /* 0x08 */ be_u32 count;
};
static_assert(offsetof(ItemSetRecord_t, item) == 0x04);
static_assert(offsetof(ItemSetRecord_t, count) == 0x08);
static_assert(sizeof(ItemSetRecord_t) == 0x0C);

struct ItemSet {
  u32 item = 0;
  u32 count = 0;
};

std::optional<ItemSet> FindItemSet(u32 placement) {
  const auto *table = mem::try_at<const ItemSetTable_t>(addr::kItemSetTable);
  if (!table)
    return std::nullopt;
  const i32 count = static_cast<i32>(table->count);
  const u32 records = static_cast<u32>(table->records);
  for (i32 i = 0; i < count && records; ++i) {
    const auto *record = mem::try_at<const ItemSetRecord_t>(
        records + static_cast<u32>(i) * sizeof(ItemSetRecord_t));
    if (!record)
      return std::nullopt;
    if (static_cast<u32>(record->placement) == placement)
      return ItemSet{static_cast<u32>(record->item),
                     static_cast<u32>(record->count)};
  }
  return std::nullopt;
}

// bdFieldAreaLoadStep 0x821A9788: a quest_patch rewrites the later adds.
void ApplyItemSets(std::vector<SceneImageBlock> &blocks) {
  for (SceneImageBlock &block : blocks) {
    std::vector<u32> &code = block.bytecode;
    std::optional<ItemSet> set;
    for (size_t word = 0; code.size() - word >= kScriptOpHeaderWords;) {
      const u32 size = code[word + kScriptOpSizeWord];
      if (size < sizeof(ScriptOpRecord_t) || size % sizeof(u32) != 0 ||
          size / sizeof(u32) > code.size() - word)
        break;
      const size_t params = ScriptOpRecord_t::ArgCount(size);
      u32 &opcode = code[word];
      const auto op = static_cast<SceneOp>(opcode);
      if (op == SceneOp::QuestPatch) {
        set = params ? FindItemSet(code[word + kScriptOpHeaderWords])
                     : std::nullopt;
      } else if (set && params >= kItemSetParams &&
                 (op == SceneOp::GiveItem || op == SceneOp::GiveGold ||
                  op == SceneOp::GiveMedal)) {
        u32 *args = &code[word + kScriptOpHeaderWords];
        if (set->item == kItemSetGold || set->item == kItemSetMedals) {
          opcode = static_cast<u32>(set->item == kItemSetGold
                                        ? SceneOp::GiveGold
                                        : SceneOp::GiveMedal);
          args[0] = kGiveAmountAdd;
        } else {
          opcode = static_cast<u32>(SceneOp::GiveItemSpecial);
          args[0] = set->item;
        }
        args[1] = set->count;
      }
      word += size / sizeof(u32);
    }
  }
}

struct StockPaths {
  std::string scene;
  std::string search;
  std::string info;
};

std::optional<StockPaths> PathsOf(AreaCategory category, u32 combinedNum) {
  const u32 area = combinedNum / kAreaDivisor % kSceneAreaModulus;
  const u32 sub = combinedNum % kAreaDivisor;
  const u32 number = static_cast<u32>(category);
  switch (category) {
  case AreaCategory::Bg:
    return StockPaths{
        std::format("script\\town\\sc{:02}_{:04}_{:02}.rpj", number, area, sub),
        std::format("script\\town\\bg{:02}_it{:02}.csv", area, sub),
        std::format("script\\town\\bg{:02}_itinfo.csv", area)};
  case AreaCategory::Dg:
    return StockPaths{
        std::format("script\\dungeon\\sc{:02}_{:04}_{:02}.rpj", number, area,
                    sub),
        std::format("script\\dungeon\\dg{:02}_it{:02}.csv", area, sub),
        std::format("script\\dungeon\\dg{:02}_itinfo.csv", area)};
  case AreaCategory::Bi: {
    const u32 building = combinedNum / kIndoorAreaScale;
    const char room = static_cast<char>('a' + area % kAreaDivisor);
    return StockPaths{
        std::format("script\\indoor\\sc{:02}_{:04}_{:02}.rpj", number, area,
                    sub),
        std::format("script\\indoor\\bi{:02}_it{}{:02}.csv", building, room,
                    sub),
        std::format("script\\indoor\\bi{:02}_itinfo.csv", building)};
  }
  default:
    return std::nullopt;
  }
}

std::optional<std::vector<u8>> ReadStock(const std::string &path) {
  const vfs::Key key = vfs::Key::FromRelative(path);
  vfs::FileSystem &files = vfs::VFS::Get().Files();
  if (std::optional<vfs::ReadResult> hit = files.Read(key))
    return std::move(hit->bytes);
  if (std::optional<vfs::ReadResult> hit = files.ReadShipped(key))
    return std::move(hit->bytes);
  return std::nullopt;
}

i32 CellNumber(const std::vector<std::string> &cells, size_t column) {
  if (column >= cells.size())
    return 0;
  const std::string_view cell = cells[column];
  const size_t first = cell.find_first_not_of(' ');
  if (first == std::string_view::npos)
    return 0;
  i32 value = 0;
  const char *begin = cell.data() + first;
  const char *start = *begin == '+' ? begin + 1 : begin;
  std::from_chars(start, cell.data() + cell.size(), value);
  return value;
}

// bdScriptDataLoad 0x821B3954: a row with '#' in its delete column is dropped.
std::vector<PointRow> ReadSearchTable(std::span<const u8> bytes) {
  std::vector<PointRow> out;
  const vfs::TableText table = vfs::TableText::Decode(bytes);
  const std::vector<std::string_view> rows = table.Rows();
  for (size_t r = 1; r < rows.size() && out.size() < kMaxSearchPoints; ++r) {
    const std::vector<std::string> cells = vfs::TableText::Cells(rows[r]);
    if (cells.size() <= kSearchNameColumn ||
        cells[kSearchNameColumn].empty() ||
        (cells.size() > kSearchDeleteColumn &&
         cells[kSearchDeleteColumn] == kSearchDeleteMark))
      continue;
    u32 kind = 0;
    if (cells.size() > kSearchTypeColumn) {
      const auto it =
          std::find(kSearchTypeNames.begin(), kSearchTypeNames.end(),
                    cells[kSearchTypeColumn]);
      if (it != kSearchTypeNames.end())
        kind = static_cast<u32>(it - kSearchTypeNames.begin());
    }
    const i32 flag = CellNumber(cells, kSearchFlagColumn);
    if (flag > static_cast<i32>(kNoFlag))
      continue;
    PointRow row;
    row.flag = flag < 0 ? kNoFlag : static_cast<u32>(flag);
    row.kind = static_cast<GimmickKind>(kind);
    if (row.kind == GimmickKind::Item)
      row.item = static_cast<u32>(CellNumber(cells, kSearchItemColumn));
    out.push_back(row);
  }
  return out;
}

} // namespace

struct Gimmicks::Stage {
  engine::Script script;
  std::string stem;
  std::vector<PointRow> points;
  std::vector<ChestRow> chests;
  std::vector<BarrierRow> barriers;
  std::vector<ItemLocationKey> scripts;
  // Every block that would make its entry an exit, keyed by address. An entry
  // whose refId names another one runs that entry's blocks. The lookup takes
  // the block bdScriptEvaluateConditions picks, whichever entry holds it.
  std::map<u32, ExitKind> exitBlocks;
  std::vector<SceneEntry> exitEntries;
};

const char *ToString(GimmickKind kind) {
  switch (kind) {
  case GimmickKind::Nothing: return "nothing";
  case GimmickKind::Message: return "message";
  case GimmickKind::Item: return "item";
  case GimmickKind::Gold: return "gold";
  case GimmickKind::Heal: return "heal";
  case GimmickKind::Damage: return "damage";
  case GimmickKind::Status: return "status";
  case GimmickKind::Medal: return "medal";
  case GimmickKind::Lock: return "lock";
  case GimmickKind::Grass: return "grass";
  case GimmickKind::Param: return "param";
  case GimmickKind::Chest: return "chest";
  case GimmickKind::Barrier: return "barrier";
  }
  return "?";
}

const char *ToString(BarrierColor color) {
  switch (color) {
  case BarrierColor::Blue: return "blue";
  case BarrierColor::Red: return "red";
  case BarrierColor::Green: return "green";
  case BarrierColor::White: return "white";
  case BarrierColor::Black: return "black";
  }
  return "?";
}

Gimmicks::Gimmicks() = default;
Gimmicks::~Gimmicks() = default;

Gimmicks &Gimmicks::Get() {
  static Gimmicks g;
  return g;
}

void Gimmicks::Init() {
  Events::Subscribe<PostMapLoaded>(
      [](const PostMapLoaded &e) { Gimmicks::Get().Build(e.script); });
  Events::Subscribe<PreMapUnloaded>(
      [](const PreMapUnloaded &e) { Gimmicks::Get().Drop(e.script); });
  Events::Subscribe<TablesReloaded>(
      [](const TablesReloaded &) { Gimmicks::Get().stock_.clear(); });
}

void Gimmicks::Reset() {
  stages_.clear();
  stock_.clear();
}

void Gimmicks::Build(const Script &script) {
  std::erase_if(stages_, [](const Stage &held) { return !held.script; });
  if (std::any_of(stages_.begin(), stages_.end(), [&script](const Stage &held) {
        return held.script.Is(script.Address());
      }))
    return;

  const std::string stem = script.Name();
  if (stem.empty())
    return;

  Stage stage;
  stage.script = script;
  stage.stem = stem;

  const u32 pointCount = std::min(script.SearchPointCount(), kMaxSearchPoints);
  for (u32 i = 0; i < pointCount; ++i) {
    const SearchPoint point = script.SearchPointAt(i);
    if (!point)
      break;
    const u32 kind = point.Kind();
    if (kind >= kSearchKindCount)
      continue;
    const i32 flag = point.Flag();
    if (flag > static_cast<i32>(kNoFlag))
      continue;
    PointRow row;
    row.flag = flag < 0 ? kNoFlag : static_cast<u32>(flag);
    row.kind = static_cast<GimmickKind>(kind);
    row.pos = point.Position();
    if (row.kind == GimmickKind::Item)
      row.item = point.Item();
    stage.points.push_back(row);
  }

  std::vector<EntryFacts> entries;
  std::vector<EntryAdds> adds;
  SceneEntry entry = script.Scene().FirstEntry();
  for (u32 n = 0; entry && n < kMaxSceneEntries; ++n) {
    entries.push_back(ReadEntry(entry));
    adds.push_back({entry.Id(), AddsOf(entry)});
    const SceneEntryType type = entry.Type();
    if (type == SceneEntryType::Box || type == SceneEntryType::Zone)
      stage.exitEntries.push_back(entry);
    CollectExitBlocks(entry, stage.exitBlocks);
    entry = entry.Next();
  }
  if (stage.exitBlocks.empty())
    stage.exitEntries.clear();

  const std::vector<FlagEntry> barrierList =
      ReadFlagList(addr::kBarrierFlagList, true);

  Classified classified =
      Classify(entries, ReadFlagList(addr::kChestFlagList, false));
  stage.points.insert(stage.points.end(), classified.points.begin(),
                      classified.points.end());
  stage.chests = std::move(classified.chests);
  stage.scripts = ScriptLocations(stem, adds, stage.chests);

  for (const FlagEntry &barrier : barrierList) {
    const EntryFacts *placed = nullptr;
    bool placedGives = false;
    for (const EntryFacts &facts : entries) {
      if (!facts.sets.count(barrier.flag))
        continue;
      if (!facts.anyGive && facts.sets.size() > kFlagDumpThreshold)
        continue;
      if (placedGives && !facts.anyGive)
        continue;
      placed = &facts;
      placedGives = facts.anyGive;
    }
    if (!placed)
      continue;
    BarrierRow row;
    row.flag = barrier.flag;
    row.color = barrier.color < kBarrierColorCount
                    ? static_cast<BarrierColor>(barrier.color)
                    : BarrierColor::Blue;
    row.pos = placed->pos;
    stage.barriers.push_back(row);
  }

  std::erase_if(stages_,
                [&stem](const Stage &held) { return held.stem == stem; });
  REXBD_DEBUG("gimmicks {}: {} points, {} chests, {} barriers, {} exit blocks",
              stem, stage.points.size(), stage.chests.size(),
              stage.barriers.size(), stage.exitBlocks.size());
  stages_.push_back(std::move(stage));
}

void Gimmicks::Drop(const Script &script) {
  const u32 address = script.Address();
  if (!address)
    return;
  std::erase_if(stages_, [address](const Stage &held) {
    return held.script.Is(address);
  });
}

const Gimmicks::Stage *Gimmicks::Find(std::string_view stem) const {
  for (auto it = stages_.rbegin(); it != stages_.rend(); ++it) {
    if (it->stem == stem)
      return &*it;
  }
  return nullptr;
}

bool Gimmicks::IsReady() const {
  return static_cast<bool>(Game::Get().ScriptManTask().Vars());
}

bool Gimmicks::Has(std::string_view stem) const {
  return Find(stem) != nullptr;
}

Tally Gimmicks::Points(std::string_view stem,
                       std::optional<GimmickKind> kind) const {
  Tally out;
  const ScriptVars vars = Game::Get().ScriptManTask().Vars();
  const Stage *stage = vars ? Find(stem) : nullptr;
  if (!stage)
    return out;

  for (const PointRow &p : stage->points) {
    if (!PointTrackable(p))
      continue;
    if (kind && p.kind != *kind)
      continue;
    ++out.total;
    if (!PointCollected(vars, p))
      ++out.remaining;
  }
  return out;
}

Tally Gimmicks::Chests(std::string_view stem) const {
  Tally out;
  const ScriptVars vars = Game::Get().ScriptManTask().Vars();
  const Stage *stage = vars ? Find(stem) : nullptr;
  if (!stage)
    return out;

  for (const ChestRow &c : stage->chests) {
    ++out.total;
    if (vars.Global(c.flag) < c.opensAt)
      ++out.remaining;
  }
  return out;
}

Tally Gimmicks::Barriers(std::string_view stem,
                         std::optional<BarrierColor> color) const {
  Tally out;
  const ScriptVars vars = Game::Get().ScriptManTask().Vars();
  const Stage *stage = vars ? Find(stem) : nullptr;
  if (!stage)
    return out;

  for (const BarrierRow &b : stage->barriers) {
    if (color && b.color != *color)
      continue;
    ++out.total;
    if (!vars.Global(b.flag))
      ++out.remaining;
  }
  return out;
}

std::vector<Marker> Gimmicks::Markers(std::string_view stem) const {
  std::vector<Marker> out;
  const Stage *stage = Find(stem);
  if (!stage)
    return out;

  const ScriptVars vars = Game::Get().ScriptManTask().Vars();
  out.reserve(stage->points.size() + stage->chests.size() +
              stage->barriers.size());

  for (const PointRow &p : stage->points) {
    Marker mk;
    mk.kind = p.kind;
    mk.trackable = PointTrackable(p);
    mk.collected = mk.trackable && PointCollected(vars, p);
    mk.flag = static_cast<u16>(p.flag);
    mk.opensAt = static_cast<u8>(p.opensAt);
    mk.value = mk.trackable ? PointValue(vars, p) : 0;
    mk.x = p.pos[0];
    mk.y = p.pos[1];
    mk.z = p.pos[2];
    out.push_back(mk);
  }

  const auto placed = [&](GimmickKind kind, u32 flag, u32 opensAt,
                          const Vec3 &pos) {
    Marker mk;
    mk.kind = kind;
    mk.trackable = true;
    mk.collected = vars.Global(flag) >= opensAt;
    mk.flag = static_cast<u16>(flag);
    mk.opensAt = static_cast<u8>(opensAt);
    mk.value = vars.Global(flag);
    mk.x = pos[0];
    mk.y = pos[1];
    mk.z = pos[2];
    out.push_back(mk);
  };
  for (const ChestRow &c : stage->chests)
    placed(GimmickKind::Chest, c.flag, c.opensAt, c.pos);
  for (const BarrierRow &b : stage->barriers)
    placed(GimmickKind::Barrier, b.flag, kOpensAtMin, b.pos);

  return out;
}

std::optional<ItemLocationKey> Gimmicks::ChestAt(const Script &script,
                                                 u32 entryId) const {
  const Stage *stage = Find(script.Name());
  if (!stage)
    return std::nullopt;
  for (const ChestRow &c : stage->chests)
    if (c.entryId == entryId)
      return ChestLocation(stage->stem, c);
  return std::nullopt;
}

std::optional<ItemLocationKey>
Gimmicks::ScriptAddAt(const Script &script, u32 entryId, u32 record) const {
  const std::string stem = script.Name();
  if (stem.empty())
    return std::nullopt;
  SceneEntry entry = script.Scene().FirstEntry();
  for (u32 n = 0; entry && n < kMaxSceneEntries; ++n, entry = entry.Next()) {
    if (entry.Id() != entryId)
      continue;
    for (const EntryAdd &add : AddsOf(entry))
      if (add.at == record)
        return ScriptLocation(stem, entryId, add);
    return std::nullopt;
  }
  return std::nullopt;
}

std::vector<ItemLocationKey> Gimmicks::Locations(std::string_view stem) const {
  std::vector<ItemLocationKey> out;
  const Stage *stage = Find(stem);
  if (!stage)
    return out;
  return ListLocations(stage->stem, stage->chests, stage->points,
                       stage->scripts);
}

std::optional<std::vector<ItemLocationKey>>
Gimmicks::StockLocations(std::string_view stem) {
  AreaCategory category = AreaCategory::Gr;
  u32 combinedNum = 0;
  if (Script::ParseName(stem, category, combinedNum) != StemResult::Ok)
    return std::nullopt;
  const std::string name =
      Script::Name(static_cast<u32>(category), combinedNum);
  if (const auto it = stock_.find(name); it != stock_.end())
    return it->second;

  const std::optional<StockPaths> paths = PathsOf(category, combinedNum);
  if (!paths)
    return std::nullopt;
  const std::optional<std::vector<u8>> scene = ReadStock(paths->scene);
  const std::optional<SceneImage> image =
      scene ? SceneImage::Parse(*scene) : std::nullopt;
  if (!image)
    return std::nullopt;

  std::vector<PointRow> points;
  if (ReadStock(paths->info))
    if (const std::optional<std::vector<u8>> table = ReadStock(paths->search))
      points = ReadSearchTable(*table);

  std::vector<EntryFacts> entries;
  std::vector<EntryAdds> adds;
  for (const SceneImageEntry &entry : image->Entries()) {
    std::vector<SceneImageBlock> blocks = image->Blocks(entry.id);
    ApplyItemSets(blocks);
    entries.push_back(ReadImageEntry(entry, blocks));
    adds.push_back({entry.id, AddsOf(blocks)});
  }

  const std::vector<FlagEntry> chestList =
      ReadFlagList(addr::kChestFlagList, false);
  Classified classified = Classify(entries, chestList);
  points.insert(points.end(), classified.points.begin(),
                classified.points.end());
  std::vector<ItemLocationKey> out =
      ListLocations(name, classified.chests, points,
                    ScriptLocations(name, adds, classified.chests));
  if (!chestList.empty())
    stock_.emplace(name, out);
  return out;
}

std::vector<Exit> Gimmicks::Exits(std::string_view stem) const {
  std::vector<Exit> out;
  const Stage *stage = Find(stem);
  if (!stage || stage->exitBlocks.empty())
    return out;
  // bdScriptEvaluateConditions reads the chapter and the variables of the
  // live ScriptManTask. Only the stage it runs qualifies.
  const engine::ScriptManTask root = Game::Get().ScriptManTask();
  const u32 script = stage->script.Address();
  if (!script || !root.Vars() || !root.Script().Is(script))
    return out;

  for (const SceneEntry &entry : stage->exitEntries) {
    const u32 address = entry.Address();
    if (!address)
      continue;
    const auto active =
        stage->exitBlocks.find(ScriptEvaluateConditions(script, address));
    if (active == stage->exitBlocks.end())
      continue;

    Exit row;
    row.kind = active->second;
    const Vec3 pos = entry.Position();
    row.x = pos[0];
    row.z = pos[2];
    if (entry.Type() == SceneEntryType::Zone) {
      row.halfX = row.halfZ = entry.Radius();
    } else {
      const Vec3 extent = entry.Extent();
      row.halfX = extent[0];
      row.halfZ = extent[2];
      row.yaw = entry.Yaw();
    }
    out.push_back(row);
  }
  return out;
}

namespace {

constexpr u32 kAllParts = 0xFFFFFFFF;

constexpr u32 kVisibilitySlot = 10;
constexpr u32 kBaseSetVisibility = 0x823089D0;

struct GimmickTask_t {
  /* 0x00 */ u8 _pad00[0x80];
  /* 0x80 */ be_u32 instance;
};
static_assert(offsetof(GimmickTask_t, instance) == 0x80);

struct GimmickPart_t {
  /* 0x00 */ u8 _pad00[0x08];
  /* 0x08 */ be_f32 position[3];
  /* 0x14 */ be_f32 rotation[3];
  /* 0x20 */ u8 _pad20[0x78 - 0x20];
};
static_assert(sizeof(GimmickPart_t) == 0x78);
static_assert(offsetof(GimmickPart_t, position) == 0x08);
static_assert(offsetof(GimmickPart_t, rotation) == 0x14);

struct GimmickInstance_t {
  /* 0x000 */ be_u32 vtable;
  /* 0x004 */ u8 _pad004[0x0C];
  /* 0x010 */ be_i32 partCount;
  /* 0x014 */ u8 _pad014[0x04];
  /* 0x018 */ be_u32 partsBegin;
  /* 0x01C */ u8 _pad01C[0x784 - 0x01C];
  /* 0x784 */ be_u32 visible;
};
static_assert(offsetof(GimmickInstance_t, partCount) == 0x10);
static_assert(offsetof(GimmickInstance_t, partsBegin) == 0x18);
static_assert(offsetof(GimmickInstance_t, visible) == 0x784);

u32 InstanceOf(const GimmickTask_t *task) {
  return task ? static_cast<u32>(task->instance) : 0;
}

} // namespace

bool GimmickTask::HasInstance() const {
  return InstanceOf(Self<GimmickTask_t>()) != 0;
}

std::optional<Vec3> GimmickTask::Position() const {
  const auto *instance =
      mem::try_at<const GimmickInstance_t>(InstanceOf(Self<GimmickTask_t>()));
  if (!instance || static_cast<i32>(instance->partCount) <= 0)
    return std::nullopt;
  const auto *part =
      mem::try_at<const GimmickPart_t>(static_cast<u32>(instance->partsBegin));
  if (!part)
    return std::nullopt;
  return Vec3{static_cast<f32>(part->position[0]),
               static_cast<f32>(part->position[1]),
               static_cast<f32>(part->position[2])};
}

std::optional<f32> GimmickTask::Yaw() const {
  const auto *instance =
      mem::try_at<const GimmickInstance_t>(InstanceOf(Self<GimmickTask_t>()));
  if (!instance || static_cast<i32>(instance->partCount) <= 0)
    return std::nullopt;
  const auto *part =
      mem::try_at<const GimmickPart_t>(static_cast<u32>(instance->partsBegin));
  if (!part)
    return std::nullopt;
  return static_cast<f32>(part->rotation[1]);
}

bool GimmickTask::SetPosition(const Vec3 &position) {
  const u32 instance = InstanceOf(Self<GimmickTask_t>());
  if (!instance)
    return false;
  GmkSetPosition(instance, position[0], position[1], position[2], kAllParts);
  return true;
}

u32 GimmickTask::Visible() const {
  const auto *instance =
      mem::try_at<const GimmickInstance_t>(InstanceOf(Self<GimmickTask_t>()));
  return instance ? static_cast<u32>(instance->visible) : 0;
}

bool GimmickTask::SetVisible(u32 visible) {
  const u32 address = InstanceOf(Self<GimmickTask_t>());
  const auto *instance = mem::try_at<const GimmickInstance_t>(address);
  if (!instance)
    return false;
  const u32 slot = mem::try_load<u32>(static_cast<u32>(instance->vtable) +
                                      kVisibilitySlot * sizeof(u32));
  if (slot != kBaseSetVisibility)
    return false;
  GmkSetVisibility(address, visible, kAllParts);
  return true;
}

bool GimmickTask::SetYaw(f32 radians) {
  const u32 instance = InstanceOf(Self<GimmickTask_t>());
  if (!instance)
    return false;
  GmkSetRotation(instance, 0.0, radians, 0.0, kAllParts);
  return true;
}

} // namespace bd::engine
