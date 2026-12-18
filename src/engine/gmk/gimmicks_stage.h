/**
 * @file    engine/gmk/gimmicks_stage.h
 * @brief   The rows Gimmicks holds for one stage: search points, chests,
 *          barriers, scripted adds and exits, and the engine flag lists the
 *          chests and barriers are keyed by.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <cstddef>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <rex/types.h>

#include "engine/gmk/entry_facts.h"
#include "engine/gmk/gimmicks.h"
#include "engine/script/scene_file.h"
#include "engine/script/script.h"
#include "engine/script/stage_record.h"

namespace bd::engine {

class ScriptVars;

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

class FlagList {
public:
  explicit FlagList(u32 address) : address_(address) {}

  std::vector<FlagEntry> Entries(bool withColor) const;

private:
  u32 address_ = 0;
};

struct PointRow {
  // A search point with this flag carries none, and respawns every map load.
  static constexpr u32 kNoFlag = 0xFFFF;

  u32 flag = kNoFlag;
  GimmickKind kind = GimmickKind::Nothing;
  u32 opensAt = 0;
  Vec3 pos{};
  std::optional<u32> item;

  // bdScriptDataLoad 0x821B3954: a row with '#' in its delete column is
  // dropped.
  static std::vector<PointRow> FromSearchTable(std::span<const u8> bytes);

  bool IsTrackable() const;
  bool IsCollected(const ScriptVars &vars) const;
  u32 Value(const ScriptVars &vars) const;
  bool IsSearchLocation() const;
  ItemLocationKey Location(std::string_view stem) const;

private:
  static i32 CellNumber(const std::vector<std::string> &cells, size_t column);
};

struct ChestRow {
  u32 entryId = 0;
  u32 flag = 0;
  u32 opensAt = EntryFacts::kOpensAtMin;
  Vec3 pos{};
  std::optional<u32> item;

  ItemLocationKey Location(std::string_view stem) const;
};

struct BarrierRow {
  u32 flag = 0;
  BarrierColor color = BarrierColor::Blue;
  Vec3 pos{};
};

struct Gimmicks::Stage {
  static constexpr u32 kMaxEntries = 8192;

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

  static Stage From(const Script &script, const std::string &stem);

  // The stock scene and search table of a stage, read from the files rather
  // than a loaded stage. Empty when the scene cannot be read.
  static std::optional<Stage>
  FromStock(const std::string &stem, AreaCategory category, u32 combinedNum,
            const std::vector<FlagEntry> &chestList);

  std::vector<ItemLocationKey> Locations() const;

private:
  static std::optional<ExitKind> ExitKindOf(const SceneBlock &block);

  // bdFieldAreaLoadStep 0x821A9788: a quest_patch rewrites the later adds.
  static void ApplyItemSets(std::vector<SceneImageBlock> &blocks);

  void AddExitBlocks(const SceneEntry &entry);
  void Classify(const std::vector<EntryFacts> &entries,
                const std::vector<FlagEntry> &chestList);
  void AddScripts(const std::vector<EntryAdds> &entries);
};

} // namespace bd::engine
