/**
 * @file    engine/gmk/entry_facts.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "engine/gmk/entry_facts.h"

#include <algorithm>
#include <format>
#include <string>
#include <utility>

namespace bd::engine {

namespace {

constexpr u32 kChestTypeDataSmall = 0x10001;
constexpr u32 kChestTypeDataLarge = 0xC0001;

constexpr u32 kGiveItemAdd = 1;
constexpr u32 kGiveModeParam = 1;
constexpr u32 kGiveFlagsParam = 3;
constexpr u32 kGiveItemFromVar = 1u << 1;
constexpr u32 kAmountModeMask = 0xFFFF;
constexpr u32 kAmountModeAdd = 0;

constexpr u32 kSetVariableParamCount = 4;
constexpr u32 kSetVariableAssign = 0;
constexpr u32 kSetVariableLiteral = 0;

class AddTrail {
public:
  void StartBlock() { armed_ = false; }

  void Read(u32 at, const SceneInstruction &ins) {
    if (const std::optional<GimmickKind> kind = EntryAdd::AddKind(ins)) {
      adds_.push_back({.at = at,
                       .n = static_cast<u32>(adds_.size()) + 1,
                       .kind = *kind,
                       .item = *kind == GimmickKind::Item
                                   ? EntryAdd::AddedItem(ins)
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

} // namespace

bool EntryAdd::IsAmountAdd(const SceneInstruction &ins) {
  return !ins.params.empty() && (static_cast<u32>(ins.params[0]) &
                                 kAmountModeMask) == kAmountModeAdd;
}

std::optional<GimmickKind> EntryAdd::AddKind(const SceneInstruction &ins) {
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

std::optional<u32> EntryAdd::AddedItem(const SceneInstruction &ins) {
  if (ins.params.empty())
    return std::nullopt;
  if (static_cast<SceneOp>(ins.opcode) == SceneOp::GiveItem &&
      (ins.params.size() <= kGiveFlagsParam ||
       (static_cast<u32>(ins.params[kGiveFlagsParam]) & kGiveItemFromVar)))
    return std::nullopt;
  return static_cast<u32>(ins.params[0]);
}

ItemLocationKey EntryAdd::Location(std::string_view stem, u32 entryId) const {
  ItemLocationKey out;
  out.key = std::format("{}/entry/{}/{}", stem, entryId, n);
  out.source = ItemSource::kScript;
  out.map = std::string(stem);
  out.entry = entryId;
  out.var = var;
  out.value = value;
  out.item = item;
  return out;
}

EntryAdds EntryAdds::From(const SceneEntry &entry) {
  AddTrail trail;
  SceneBlock block = entry.FirstBlock();
  for (u32 b = 0; block && b < EntryFacts::kMaxBlocks;
       ++b, block = block.Next()) {
    trail.StartBlock();
    block.ForEachRecord([&trail](u32 at, const SceneInstruction &ins) {
      trail.Read(at, ins);
    });
  }
  return {entry.Id(), trail.Adds()};
}

EntryAdds EntryAdds::From(u32 entryId,
                          std::span<const SceneImageBlock> blocks) {
  AddTrail trail;
  for (const SceneImageBlock &block : blocks) {
    trail.StartBlock();
    block.ForEachRecord([&trail](u32 at, const SceneInstruction &ins) {
      trail.Read(at, ins);
    });
  }
  return {entryId, trail.Adds()};
}

void EntryFacts::RecordLiveGive(GiveTrail &trail, GimmickKind kind) {
  trail.armed = true;
  trail.written.clear();
  if (hasLiveGive)
    return;
  hasLiveGive = true;
  firstLiveGive = kind;
}

void EntryFacts::ReadInstruction(GiveTrail &trail,
                                 const SceneInstruction &ins) {
  if (!firstAdd) {
    firstAdd = EntryAdd::AddKind(ins);
    if (firstAdd == GimmickKind::Item)
      firstAddItem = EntryAdd::AddedItem(ins);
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
    sets.insert(global);
    if (op == kSetVariableAssign && source == kSetVariableLiteral) {
      u32 &held = assigned[global];
      held = std::max(held, value);
      if (trail.armed && trail.written.insert(global).second) {
        const auto [it, fresh] = assignedAfterGive.try_emplace(global, value);
        if (!fresh)
          it->second = std::min(it->second, value);
      }
    }
    break;
  }
  case SceneOp::GiveItem:
  case SceneOp::GiveItemSpecial:
    anyGive = true;
    if (ins.params.size() >= 2 &&
        static_cast<u32>(ins.params[1]) == kGiveItemAdd)
      RecordLiveGive(trail, GimmickKind::Item);
    break;
  case SceneOp::GiveGold:
    anyGive = true;
    if (!ins.params.empty() &&
        static_cast<u32>(ins.params[0]) == EntryAdd::kGiveAmountAdd)
      RecordLiveGive(trail, GimmickKind::Gold);
    break;
  case SceneOp::GiveMedal:
    anyGive = true;
    if (!ins.params.empty() &&
        static_cast<u32>(ins.params[0]) == EntryAdd::kGiveAmountAdd)
      RecordLiveGive(trail, GimmickKind::Medal);
    break;
  default:
    break;
  }
}

void EntryFacts::ReadGate(const SceneCondition &cond) {
  if (cond.type == kSceneConditionVariable && cond.operand >= kSceneGlobalBase)
    gates.insert(cond.operand - kSceneGlobalBase);
}

EntryFacts EntryFacts::From(const SceneEntry &entry) {
  EntryFacts facts;
  facts.id = entry.Id();
  facts.pos = entry.Position();
  facts.type = entry.Type();

  SceneBlock block = entry.FirstBlock();
  for (u32 n = 0; block && n < kMaxBlocks; ++n) {
    facts.types.insert(block.TypeData());
    for (u32 c = 0; c < kSceneConditionCount; ++c)
      facts.ReadGate(block.Condition(c));
    GiveTrail trail;
    block.ForEachInstruction([&facts, &trail](const SceneInstruction &ins) {
      facts.ReadInstruction(trail, ins);
    });
    block = block.Next();
  }
  return facts;
}

EntryFacts EntryFacts::From(const SceneImageEntry &entry,
                            std::span<const SceneImageBlock> blocks) {
  EntryFacts facts;
  facts.id = entry.id;
  facts.pos = Vec3{entry.x, entry.y, entry.z};
  facts.type = entry.type;

  for (const SceneImageBlock &block : blocks) {
    facts.types.insert(block.typeData);
    for (const SceneCondition &cond : block.conditions)
      facts.ReadGate(cond);
    GiveTrail trail;
    block.ForEachRecord([&facts, &trail](u32, const SceneInstruction &ins) {
      facts.ReadInstruction(trail, ins);
    });
  }
  return facts;
}

u32 EntryFacts::OpensAt(u32 flag) const {
  u32 value = 0;
  if (const auto it = assignedAfterGive.find(flag);
      it != assignedAfterGive.end())
    value = it->second;
  else if (const auto held = assigned.find(flag); held != assigned.end())
    value = held->second;
  return std::clamp(value, kOpensAtMin, kOpensAtMax);
}

bool EntryFacts::IsChest() const {
  return types.count(kChestTypeDataSmall) != 0 ||
         types.count(kChestTypeDataLarge) != 0;
}

} // namespace bd::engine
