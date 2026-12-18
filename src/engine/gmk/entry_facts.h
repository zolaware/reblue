/**
 * @file    engine/gmk/entry_facts.h
 * @brief   What one scene entry's blocks give and which script variables they
 *          set, read from the live stage or from a stock scene image.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <map>
#include <optional>
#include <set>
#include <span>
#include <string_view>
#include <vector>

#include <rex/types.h>

#include "engine/gmk/gimmicks.h"
#include "engine/script/scene_file.h"

namespace bd::engine {

struct GiveTrail {
  bool armed = false;
  std::set<u32> written;
};

struct EntryFacts {
  static constexpr u32 kMaxBlocks = 512;
  static constexpr u32 kOpensAtMin = 1;
  static constexpr u32 kOpensAtMax = 255;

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

  static EntryFacts From(const SceneEntry &entry);
  static EntryFacts From(const SceneImageEntry &entry,
                         std::span<const SceneImageBlock> blocks);

  u32 OpensAt(u32 flag) const;
  bool IsChest() const;

private:
  void RecordLiveGive(GiveTrail &trail, GimmickKind kind);
  void ReadInstruction(GiveTrail &trail, const SceneInstruction &ins);
  void ReadGate(const SceneCondition &cond);
};

struct EntryAdd {
  static constexpr u32 kGiveAmountAdd = 0x10000;

  u32 at = 0;
  u32 n = 0;
  GimmickKind kind = GimmickKind::Item;
  std::optional<u32> item;
  std::optional<u32> var;
  std::optional<u32> value;

  static std::optional<GimmickKind> AddKind(const SceneInstruction &ins);
  static std::optional<u32> AddedItem(const SceneInstruction &ins);

  ItemLocationKey Location(std::string_view stem, u32 entryId) const;

private:
  static bool IsAmountAdd(const SceneInstruction &ins);
};

struct EntryAdds {
  u32 entryId = 0;
  std::vector<EntryAdd> adds;

  static EntryAdds From(const SceneEntry &entry);
  static EntryAdds From(u32 entryId, std::span<const SceneImageBlock> blocks);
};

} // namespace bd::engine
