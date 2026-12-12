/**
 * @file    engine/db/effect_table.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 * @license   BSD 3-Clause License
 */
#include "engine/db/game_tables.h"

#include <algorithm>
#include <cstddef>
#include <format>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <rex/ppc/context.h>
#include <rex/ppc/midasm.h>

#include "core/guest_global.h"
#include "core/logging.h"
#include "core/memory_helpers.h"
#include "engine/db/database_file.h"

namespace bd::engine {

namespace {

// The row bdEffectRowLoad reads from an effect file and hands to
// ImpItemSkill__TranslateEffectRow before it copies the row into the pool.
struct EffectFileRow_t {
  /* 0x00 */ be_i32 id;
  /* 0x04 */ be_u32 name;
  /* 0x08 */ be_i32 type;
  /* 0x0C */ be_i32 param;
  /* 0x10 */ be_i32 value;
  /* 0x14 */ be_i32 duration;
  /* 0x18 */ be_i32 rate;
  /* 0x1C */ be_i32 mode;
  /* 0x20 */ be_i32 unk_0x20;
  /* 0x24 */ be_i32 skillCount;
  /* 0x28 */ be_u32 skills;
  /* 0x2C */ be_i32 unk_0x2C;
  /* 0x30 */ be_i32 unk_0x30;
  /* 0x34 */ be_i32 attributes;
  /* 0x38 */ be_i32 unk_0x38[3];
  /* 0x44 */ be_i32 attackKind;
};
static_assert(offsetof(EffectFileRow_t, id) == 0x00);
static_assert(offsetof(EffectFileRow_t, name) == 0x04);
static_assert(offsetof(EffectFileRow_t, type) == 0x08);
static_assert(offsetof(EffectFileRow_t, mode) == 0x1C);
static_assert(offsetof(EffectFileRow_t, skillCount) == 0x24);
static_assert(offsetof(EffectFileRow_t, skills) == 0x28);
static_assert(offsetof(EffectFileRow_t, attributes) == 0x34);
static_assert(offsetof(EffectFileRow_t, attackKind) == 0x44);
REX_STATIC_ASSERT_SIZE(EffectFileRow_t, 0x48);

} // namespace

std::string EffectDefinition::CellsText() const {
  std::string text;
  const u32 first = static_cast<u32>(EffectCell::kType);
  for (u32 i = first; i < kEffectCellCount; ++i) {
    if (i != first)
      text += ',';
    if (i == static_cast<u32>(EffectCell::kSkill) && cells[i] == 0)
      continue;
    text += std::to_string(cells[i]);
  }
  return text;
}

const char *ToString(EffectCell cell) {
  switch (cell) {
  case EffectCell::kType:
    return "type";
  case EffectCell::kParam:
    return "param";
  case EffectCell::kValue:
    return "value";
  case EffectCell::kDuration:
    return "duration";
  case EffectCell::kRate:
    return "rate";
  case EffectCell::kMode:
    return "mode";
  case EffectCell::kSkill:
    return "skill";
  case EffectCell::kAttributes:
    return "attributes";
  case EffectCell::kAttackKind:
    return "attack_kind";
  }
  return "cell";
}

const std::set<u32> &GameTables::ServedEffects() {
  if (servedEffects_.empty())
    for (const std::vector<std::string> &cells :
         DatabaseFile::Base(ServedKey(kEffectTableFile)).RowCells())
      if (const std::optional<u32> id = Number(cells.front()))
        servedEffects_.insert(*id);
  return servedEffects_;
}

const std::set<u32> &GameTables::ServedItemEffects() {
  if (servedItemEffects_.empty())
    for (const std::vector<std::string> &cells :
         DatabaseFile::Base(ServedKey(kItemEffectFile)).RowCells())
      if (const std::optional<u32> id = Number(cells.front()))
        servedItemEffects_.insert(*id);
  return servedItemEffects_;
}

bool GameTables::EffectExists(u32 id) {
  if (ServedEffects().contains(id))
    return true;
  for (const auto &[owner, effects] : addedEffects_)
    for (const AddedEffect &effect : effects)
      if (effect.id == id)
        return true;
  return false;
}

bool GameTables::ItemEffectExists(u32 id) {
  return ServedItemEffects().contains(id);
}

bool GameTables::IsLuaEffect(u32 id) const {
  for (const auto &[owner, effects] : addedEffects_)
    for (const AddedEffect &effect : effects)
      if (effect.id == id)
        return effect.lua;
  return false;
}

std::optional<u32>
GameTables::UnknownEffect(std::span<const u32> effects,
                          std::span<const u32> pendingEffects, bool itemEffects,
                          std::string &cell) {
  for (const u32 effect : effects) {
    if (!EffectExists(effect) &&
        std::find(pendingEffects.begin(), pendingEffects.end(), effect) ==
            pendingEffects.end() &&
        !(itemEffects && ItemEffectExists(effect)))
      return effect;
    if (!cell.empty())
      cell += ':';
    cell += std::to_string(effect);
  }
  return std::nullopt;
}

DefinedEffect GameTables::AddEffect(std::string_view owner,
                                    const EffectDefinition &definition) {
  const DefinedEffect defined = DefineEffect(owner, definition, true);
  if (!defined.refused)
    ++definitions_;
  return defined;
}

std::optional<SkillRefusal>
GameTables::CheckEffect(std::string_view owner,
                        const EffectDefinition &definition) {
  const DefinedEffect defined = DefineEffect(owner, definition, false);
  if (defined.refused)
    return SkillRefusal("id", *defined.refused);
  return std::nullopt;
}

DefinedEffect GameTables::DefineEffect(std::string_view owner,
                                       const EffectDefinition &definition,
                                       bool commit) {
  if (ServedEffects().empty())
    return {0, std::string("the effect table file could not be read")};

  const auto heldBy = [this](u32 id, std::string_view except) {
    for (const auto &[other, effects] : addedEffects_)
      if (other != except)
        for (const AddedEffect &effect : effects)
          if (effect.id == id)
            return std::optional<std::string>(other);
    return std::optional<std::string>();
  };

  if (definition.id && ServedEffects().contains(*definition.id) &&
      ServedItemEffects().contains(*definition.id))
    return {0, std::format("effect {} is a row of both the skill and the item "
                           "effect file",
                           *definition.id)};
  if (definition.id && (ServedEffects().contains(*definition.id) ||
                        ServedItemEffects().contains(*definition.id)))
    return UpdateEffect(owner, definition, commit);

  const std::string body = definition.CellsText();
  std::vector<AddedEffect> &list = addedEffects_[std::string(owner)];
  u32 id = 0;
  if (definition.id) {
    id = *definition.id;
    if (id < kEffectIdFirst || id > kEffectIdMax)
      return {0, std::format("effect id {} is outside {} to {}", id,
                             kEffectIdFirst, kEffectIdMax)};
    if (const std::optional<std::string> other = heldBy(id, owner))
      return {0, std::format("effect id {} is already defined by the mod "
                             "'{}'",
                             id, *other)};
  } else {
    for (const AddedEffect &effect : list)
      if (effect.cells == body)
        return {effect.id, std::nullopt};
    const SessionNumbers &pool = session_[static_cast<size_t>(ModTable::kEffect)];
    const auto unused = [this, &pool](u32 candidate) {
      return !EffectNumberTaken(candidate) && !pool.rows.contains(candidate);
    };
    const u32 start = pool.next >= kEffectIdFirst && pool.next <= kEffectIdMax
                          ? pool.next
                          : kEffectIdFirst;
    id = start;
    while (id <= kEffectIdMax && !unused(id))
      ++id;
    if (id > kEffectIdMax) {
      id = kEffectIdFirst;
      while (id < start && !unused(id))
        ++id;
      if (id >= start)
        return {0, std::string("no effect id is left")};
    }
  }

  if (!commit)
    return {id, std::nullopt};

  const AddedEffect added{id, body, definition.lua};
  const auto existing =
      std::find_if(list.begin(), list.end(),
                   [id](const AddedEffect &effect) { return effect.id == id; });
  if (existing != list.end() && *existing == added)
    return {id, std::nullopt};
  if (existing != list.end())
    *existing = added;
  else
    list.push_back(added);
  MountAdded(owner);

  if (mem::global_load(addr::kEffectPool))
    REXBD_WARN("lua [{}] effect {} was defined after the effect pool was "
               "built, it takes effect at the next load from the title",
               owner, id);
  return {id, std::nullopt};
}

std::vector<std::string> GameTables::StockEffectCells(u32 id) {
  for (const std::string_view file : kEffectFiles)
    if (const std::optional<FoundRow> found =
            DatabaseFile::Base(ServedKey(file)).RowWithId(kEffectIdCell, id))
      return found->cells;
  return {};
}

DefinedEffect
GameTables::UpdateEffect(std::string_view owner,
                         const EffectDefinition &definition, bool commit) {
  const u32 id = *definition.id;
  if (definition.givenCells.empty())
    return {0, std::format("effect {} is a stock row, give the fields to "
                           "change",
                           id)};
  if (!commit)
    return {id, std::nullopt};

  UpdatedEffect updated;
  updated.id = id;
  updated.cells = definition.cells;
  updated.givenCells = definition.givenCells;
  std::sort(updated.givenCells.begin(), updated.givenCells.end());
  updated.givenCells.erase(
      std::unique(updated.givenCells.begin(), updated.givenCells.end()),
      updated.givenCells.end());
  for (const u32 cell : updated.givenCells)
    updated.fields.emplace_back(ToString(static_cast<EffectCell>(cell)));

  if (const UpdatedEffect *stored =
          StoreUpdate(updatedEffects_, owner, std::move(updated)))
    LogUpdate(updatedEffects_, owner, *stored, "effect",
              mem::global_load(addr::kEffectPool) ? "the effect pool" : "");
  return {id, std::nullopt};
}

bool GameTables::EffectNumberTaken(u32 id) {
  if (ServedEffects().contains(id))
    return true;
  for (const auto &[owner, effects] : addedEffects_)
    for (const AddedEffect &effect : effects)
      if (effect.id == id)
        return true;
  return false;
}

std::vector<u32> GameTables::AddedEffectIds() const {
  std::set<u32> ids;
  for (const auto &[owner, effects] : addedEffects_)
    for (const AddedEffect &effect : effects)
      ids.insert(effect.id);
  return {ids.begin(), ids.end()};
}

} // namespace bd::engine

// ImpItemSkill__TranslateEffectRow, with the row at r28, after it stores the
// engine type in the type cell.
REX_MIDASM_HOOK(bdEffectRowTypeHook, (u32 va)) {
  auto *row = bd::mem::try_at<bd::engine::EffectFileRow_t>(va);
  if (!row)
    return;
  const i32 id = row->id;
  if (id <= 0 ||
      !bd::engine::GameTables::Get().IsLuaEffect(static_cast<u32>(id)))
    return;
  row->type = static_cast<i32>(bd::engine::kEffectEngineTypeLua);
}
REX_MIDASM_AT(bdEffectRowTypeHook, 0x821C9020, before, r28);
