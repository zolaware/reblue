/**
 * @file    engine/gmk/gimmicks.cpp
 * @brief   The rows come from the stage the engine has loaded, the live state
 *          from the field's script variable block.
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "engine/gmk/gimmicks.h"

#include <algorithm>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <rex/ppc/hook.h>

#include "core/logging.h"
#include "engine/events.h"
#include "engine/game/game.h"
#include "engine/gmk/gimmicks_stage.h"
#include "engine/script/scene_file.h"
#include "engine/script/script.h"
#include "engine/script/script_man_task.h"
#include "engine/script/script_vars.h"
#include "engine/script/stage_record.h"
#include "engine/state_layout.h"

REX_IMPORT(__imp__bdScriptEvaluateConditions, ScriptEvaluateConditions,
           u32(u32, u32));

namespace bd::engine {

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

  Stage stage = Stage::From(script, stem);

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
    if (!p.IsTrackable())
      continue;
    if (kind && p.kind != *kind)
      continue;
    ++out.total;
    if (!p.IsCollected(vars))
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
    mk.trackable = p.IsTrackable();
    mk.collected = mk.trackable && p.IsCollected(vars);
    mk.flag = static_cast<u16>(p.flag);
    mk.opensAt = static_cast<u8>(p.opensAt);
    mk.value = mk.trackable ? p.Value(vars) : 0;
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
    placed(GimmickKind::Barrier, b.flag, EntryFacts::kOpensAtMin, b.pos);

  return out;
}

std::optional<ItemLocationKey> Gimmicks::ChestAt(const Script &script,
                                                 u32 entryId) const {
  const Stage *stage = Find(script.Name());
  if (!stage)
    return std::nullopt;
  for (const ChestRow &c : stage->chests)
    if (c.entryId == entryId)
      return c.Location(stage->stem);
  return std::nullopt;
}

std::optional<ItemLocationKey>
Gimmicks::ScriptAddAt(const Script &script, u32 entryId, u32 record) const {
  const std::string stem = script.Name();
  if (stem.empty())
    return std::nullopt;
  SceneEntry entry = script.Scene().FirstEntry();
  for (u32 n = 0; entry && n < Stage::kMaxEntries;
       ++n, entry = entry.Next()) {
    if (entry.Id() != entryId)
      continue;
    for (const EntryAdd &add : EntryAdds::From(entry).adds)
      if (add.at == record)
        return add.Location(stem, entryId);
    return std::nullopt;
  }
  return std::nullopt;
}

std::vector<ItemLocationKey> Gimmicks::Locations(std::string_view stem) const {
  const Stage *stage = Find(stem);
  return stage ? stage->Locations() : std::vector<ItemLocationKey>{};
}

std::optional<std::vector<ItemLocationKey>>
Gimmicks::StockLocations(std::string_view stem) {
  AreaCategory category = AreaCategory::Gr;
  u32 combinedNum = 0;
  if (StageRecord::ParseName(stem, category, combinedNum) != StemResult::Ok)
    return std::nullopt;
  const std::string name =
      StageRecord::Name(static_cast<u32>(category), combinedNum);
  if (const auto it = stock_.find(name); it != stock_.end())
    return it->second;

  const std::vector<FlagEntry> chestList =
      FlagList(addr::kChestFlagList).Entries(false);
  const std::optional<Stage> stage =
      Stage::FromStock(name, category, combinedNum, chestList);
  if (!stage)
    return std::nullopt;
  std::vector<ItemLocationKey> out = stage->Locations();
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

} // namespace bd::engine
