/**
 * @file    engine/db/stock_update.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 * @license   BSD 3-Clause License
 */
#include "engine/db/game_tables.h"

#include <algorithm>
#include <cstddef>
#include <format>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <rex/string/text.h>

#include "engine/db/database_file.h"
#include "engine/script/script_man_task.h"
#include "vfs/vfs.h"

namespace bd::engine {

namespace {

constexpr u32 kItemConvCategoryCell = 2;
constexpr std::string_view kSkillWordStem = "skwd_new";

constexpr u32 kWordNameCell = 0;
constexpr u32 kWordDescCell = 3;

constexpr u32 kWordRecordCell = 2;

// The cells joined into a merge row, so an edit another mod made to a cell the
// update leaves alone stays.
std::string ChangedCells(const std::vector<std::string> &stock,
                         std::vector<std::string> cells, char separator = ',') {
  for (size_t i = 0; i < std::min(stock.size(), cells.size()); ++i)
    if (cells[i] == stock[i])
      cells[i] = vfs::RowEdit::kKeptCell;
  return DatabaseFile::Joined(cells, separator);
}

void WordEdits(vfs::DbEdits &edits, std::string_view stem, size_t variant,
               size_t index,
               std::span<const std::pair<u32, std::string>> cells) {
  for (const std::string_view language : kWordLanguages) {
    std::vector<vfs::Key> wordKeys{KeyVariants(
        std::format("database\\{}_{}.u16", stem, language))[variant]};
    if (variant == 0)
      wordKeys.push_back(vfs::Key::FromRelative(
          std::format("script\\message\\{}_{}.u16", stem, language)));
    for (const vfs::Key &wordKey : wordKeys) {
      const DatabaseFile words = DatabaseFile::Base(wordKey);
      if (index >= words.size())
        continue;
      const char separator = words.Separator();
      const std::vector<std::string> stock =
          vfs::TableText::QuotedCells(words[index], separator);
      std::vector<std::string> fields = stock;
      fields.resize(std::max<size_t>(fields.size(), kWordDescCell + 1));
      for (const auto &[cell, text] : cells)
        fields[cell] = DatabaseFile::QuotedCell(text, separator);
      edits[wordKey].push_back({.index = index,
                                .row = ChangedCells(stock, fields, separator),
                                .separator = separator,
                                .merge = true});
    }
  }
}

template <typename Into, typename Value>
void CopyGiven(const std::set<std::string, std::less<>> &given,
               std::string_view field, Into &into, const Value &value) {
  if (given.contains(field))
    into = value;
}

template <typename Update>
std::map<u32, std::vector<const Update *>>
ByRow(const std::map<std::string, std::vector<Update>, std::less<>> &updates) {
  std::map<u32, std::vector<const Update *>> rows;
  for (const auto &[owner, list] : updates)
    for (const Update &update : list)
      rows[update.id].push_back(&update);
  for (auto &[id, list] : rows)
    std::sort(list.begin(), list.end(), [](const Update *a, const Update *b) {
      return a->order < b->order;
    });
  return rows;
}

} // namespace

void GameTables::MountUpdates() {
  vfs::FileSystem &files = vfs::VFS::Get().Files();
  const std::string name(kUpdatePatch);
  vfs::DbEdits edits;

  for (const auto &[rowId, updates] : ByRow(updatedSkills_)) {
    const u32 id = rowId;
    SkillDefinition m;
    std::string effects;
    for (const UpdatedSkill *update : updates) {
      const SkillDefinition &from = update->definition;
      const auto &fields = from.given;
      CopyGiven(fields, "name", m.name, from.name);
      CopyGiven(fields, "description", m.desc, from.desc);
      CopyGiven(fields, "command", m.command, from.command);
      CopyGiven(fields, "subtype", m.subtype, from.subtype);
      CopyGiven(fields, "usable", m.usable, from.usable);
      CopyGiven(fields, "target_side", m.targetSide, from.targetSide);
      CopyGiven(fields, "target_shape", m.targetShape, from.targetShape);
      CopyGiven(fields, "reach", m.reach, from.reach);
      CopyGiven(fields, "flags", m.flags, from.flags);
      CopyGiven(fields, "mp", m.mp, from.mp);
      CopyGiven(fields, "charge_time", m.chargeTime, from.chargeTime);
      CopyGiven(fields, "charge", m.charge, from.charge);
      CopyGiven(fields, "charge_area", m.chargeArea, from.chargeArea);
      CopyGiven(fields, "area_mode", m.areaMode, from.areaMode);
      CopyGiven(fields, "effects", effects, update->effects);
      m.given.insert(from.given.begin(), from.given.end());

      const SkillPresentation &fromPresentation = from.presentation;
      const auto &keys = fromPresentation.given;
      SkillPresentation &into = m.presentation;
      CopyGiven(keys, "script", into.script, fromPresentation.script);
      CopyGiven(keys, "eff_id", into.effId, fromPresentation.effId);
      CopyGiven(keys, "charge_id", into.chargeId, fromPresentation.chargeId);
      CopyGiven(keys, "charge_sub", into.chargeSub, fromPresentation.chargeSub);
      CopyGiven(keys, "reflect_id", into.reflectId, fromPresentation.reflectId);
      CopyGiven(keys, "reflect_sub", into.reflectSub, fromPresentation.reflectSub);
      CopyGiven(keys, "se", into.cues, fromPresentation.cues);
      into.given.insert(keys.begin(), keys.end());
    }
    const auto has = [&m](std::string_view field) {
      return m.given.contains(field);
    };
    const auto given = [&m](std::string_view key) {
      return m.presentation.given.contains(key);
    };
    const SkillPresentation &p = m.presentation;

    const std::vector<vfs::Key> tables = KeyVariants(kSkillTableFile);
    for (size_t variant = 0; variant < tables.size(); ++variant) {
      const vfs::Key &tableKey = tables[variant];
      const DatabaseFile rows = DatabaseFile::Base(tableKey);
      const std::optional<FoundRow> stock =
          rows.RowWithId(Cell(SkillColumn::kId), id);
      if (!stock)
        continue;
      const char separator = rows.Separator();

      std::vector<std::string> cells = stock->cells;
      cells.resize(std::max<size_t>(cells.size(), kSkillColumnCount));
      const auto set = [&cells](SkillColumn column, u32 value) {
        cells[Cell(column)] = std::to_string(value);
      };
      if (has("command"))
        set(SkillColumn::kFileType, m.command);
      if (has("subtype"))
        set(SkillColumn::kSubtype,
            m.subtype +
                SkillSubtypes(Number(cells[Cell(SkillColumn::kFileType)])
                                  .value_or(0))
                    .offset);
      if (has("usable"))
        set(SkillColumn::kUsable, m.usable);
      if (has("reach"))
        set(SkillColumn::kReach, m.reach);
      if (has("target_shape"))
        set(SkillColumn::kTargetShape, m.targetShape);
      if (has("target_side"))
        set(SkillColumn::kTargetSide, m.targetSide);
      if (has("flags"))
        set(SkillColumn::kFlags, m.flags);
      if (has("mp"))
        set(SkillColumn::kMP, m.mp);
      if (has("charge_time"))
        set(SkillColumn::kChargeTime, m.chargeTime);
      if (has("charge"))
        set(SkillColumn::kCharge, m.charge);
      if (has("charge_area"))
        set(SkillColumn::kChargeArea, m.chargeArea);
      if (has("area_mode"))
        set(SkillColumn::kAreaMode, m.areaMode);
      if (has("effects"))
        cells[Cell(SkillColumn::kEffects)] = effects;
      edits[tableKey].push_back(
          {.column = Cell(SkillColumn::kId),
           .match = std::to_string(id),
           .row = ChangedCells(stock->cells, cells, separator),
           .separator = separator,
           .merge = true});

      std::vector<std::pair<u32, std::string>> words;
      if (has("name"))
        words.emplace_back(kWordNameCell, m.name);
      if (has("description"))
        words.emplace_back(kWordDescCell, m.desc);
      if (!words.empty())
        WordEdits(edits, kSkillWordStem, variant, stock->index, words);
    }

    const auto presentationEdit = [&](std::string_view file, auto build) {
      const std::vector<vfs::Key> keys = KeyVariants(file);
      for (size_t i = 0; i < keys.size(); ++i) {
        const DatabaseFile rows = DatabaseFile::Base(keys[i]);
        if (rows.empty())
          continue;
        const std::optional<FoundRow> found =
            rows.RowWithId(kPresentationIdCell, id);
        std::vector<std::string> cells =
            found ? found->cells : std::vector<std::string>{std::to_string(id)};
        build(cells);
        edits[keys[i]].push_back(
            {.column = kPresentationIdCell,
             .match = std::to_string(id),
             .row = found ? ChangedCells(found->cells, cells)
                          : DatabaseFile::Joined(cells),
             .merge = found.has_value()});
      }
    };
    if (given("script"))
      presentationEdit(kSkillMotionFile, [&](std::vector<std::string> &cells) {
        cells.resize(std::max<size_t>(cells.size(), kMotionScriptCell + 1));
        cells[kMotionScriptCell] = p.script;
      });
    if (given("eff_id") || given("charge_id") || given("charge_sub") ||
        given("reflect_id") || given("reflect_sub"))
      presentationEdit(kSkillEffectFile, [&](std::vector<std::string> &cells) {
        if (cells.size() < kPresentationEffectCells) {
          cells.resize(kPresentationEffectCells);
          cells[kEffectsEffCell] = "0";
          cells[kEffectsChargeIdCell] =
              std::to_string(kPresentationChargeDefault);
          cells[kEffectsChargeSubCell] = "a";
          cells[kEffectsReflectIdCell] = "0";
        }
        if (given("eff_id"))
          cells[kEffectsEffCell] = std::to_string(p.effId.value_or(0));
        if (given("charge_id"))
          cells[kEffectsChargeIdCell] = std::to_string(p.chargeId.value_or(0));
        if (given("charge_sub"))
          cells[kEffectsChargeSubCell] = p.chargeSub;
        if (given("reflect_id"))
          cells[kEffectsReflectIdCell] = std::to_string(p.reflectId);
        if (given("reflect_sub"))
          cells[kEffectsReflectSubCell] = p.reflectSub;
      });
    if (given("se"))
      presentationEdit(kSkillSoundFile, [&](std::vector<std::string> &cells) {
        cells.resize(kSoundCueFirstCell + kPresentationCueMax);
        for (u32 i = 0; i < kPresentationCueMax; ++i)
          cells[kSoundCueFirstCell + i] =
              i < p.cues.size() ? p.cues[i] : std::string();
      });
  }

  for (const auto &[rowId, updates] : ByRow(updatedEffects_)) {
    const u32 id = rowId;
    for (const std::string_view file : kEffectFiles)
      for (const vfs::Key &key : KeyVariants(file)) {
        const DatabaseFile rows = DatabaseFile::Base(key);
        const std::optional<FoundRow> stock =
            rows.RowWithId(kEffectIdCell, id);
        if (!stock)
          continue;
        const char separator = rows.Separator();
        std::vector<std::string> cells = stock->cells;
        cells.resize(std::max<size_t>(cells.size(), kEffectCellCount));
        for (const UpdatedEffect *update : updates)
          for (const u32 cell : update->givenCells)
            cells[cell] = cell == static_cast<u32>(EffectCell::kSkill) &&
                                  update->cells[cell] == 0
                              ? std::string()
                              : std::to_string(update->cells[cell]);
        edits[key].push_back(
            {.column = kEffectIdCell,
             .match = std::to_string(id),
             .row = ChangedCells(stock->cells, cells, separator),
             .separator = separator,
             .merge = true});
      }
  }

  for (const auto &[id, updates] : ByRow(updatedItems_)) {
    ItemDefinition m;
    std::string effects;
    for (const UpdatedItem *update : updates) {
      const ItemDefinition &from = update->definition;
      const auto &fields = from.given;
      CopyGiven(fields, "name", m.name, from.name);
      CopyGiven(fields, "record", m.record, from.record);
      CopyGiven(fields, "description", m.desc, from.desc);
      CopyGiven(fields, "usable", m.usable, from.usable);
      CopyGiven(fields, "reach", m.reach, from.reach);
      CopyGiven(fields, "target_shape", m.targetShape, from.targetShape);
      CopyGiven(fields, "target_side", m.targetSide, from.targetSide);
      CopyGiven(fields, "flags", m.flags, from.flags);
      CopyGiven(fields, "price", m.price, from.price);
      CopyGiven(fields, "icon", m.icon, from.icon);
      CopyGiven(fields, "category", m.category, from.category);
      CopyGiven(fields, "effects", effects, update->effects);
      m.given.insert(fields.begin(), fields.end());
    }
    const auto has = [&m](std::string_view field) {
      return m.given.contains(field);
    };
    const size_t index = id - 1;

    const std::vector<vfs::Key> tables = KeyVariants(kItemTableFile);
    for (size_t variant = 0; variant < tables.size(); ++variant) {
      const vfs::Key &tableKey = tables[variant];
      const DatabaseFile rows = DatabaseFile::Base(tableKey);
      if (index >= rows.size())
        continue;
      const char separator = rows.Separator();
      const std::vector<std::string> stock =
          DatabaseFile::Cells(rows[index], separator);
      std::vector<std::string> cells = stock;
      cells.resize(std::max<size_t>(cells.size(), kItemColumnCount));
      const auto set = [&cells](ItemColumn column, u32 value) {
        cells[static_cast<u32>(column)] = std::to_string(value);
      };
      if (has("usable"))
        set(ItemColumn::kUsable, m.usable);
      if (has("reach"))
        set(ItemColumn::kReach, m.reach);
      if (has("target_shape"))
        set(ItemColumn::kTargetShape, m.targetShape);
      if (has("target_side"))
        set(ItemColumn::kTargetSide, m.targetSide);
      if (has("flags"))
        set(ItemColumn::kFlags, m.flags);
      if (has("price"))
        set(ItemColumn::kPrice, m.price);
      if (has("icon"))
        set(ItemColumn::kIcon, m.icon);
      if (has("effects"))
        cells[static_cast<u32>(ItemColumn::kEffects)] = effects;
      edits[tableKey].push_back(
          {.index = index,
           .row = ChangedCells(stock, cells, separator),
           .separator = separator,
           .merge = true});

      std::vector<std::pair<u32, std::string>> words;
      if (has("name"))
        words.emplace_back(kWordNameCell, m.name);
      if (has("record"))
        words.emplace_back(kWordRecordCell, m.record);
      if (has("description"))
        words.emplace_back(kWordDescCell, m.desc);
      if (!words.empty())
        WordEdits(edits, kItemWordStem, variant, index, words);
    }

    if (!has("category"))
      continue;
    const EnumEntry *category = kItemCategorySet.Holding(m.category);
    if (!category)
      continue;
    for (const vfs::Key &key : KeyVariants(kItemConvFile)) {
      const std::optional<FoundRow> entry =
          DatabaseFile::Base(key).RowWithId(kItemConvIdCell, id);
      if (!entry)
        continue;
      std::vector<std::string> cells = entry->cells;
      cells.resize(std::max<size_t>(cells.size(), kItemConvCategoryCell + 1));
      cells[kItemConvCategoryCell] =
          rex::string::utf8_upper_ascii(category->name);
      edits[key].push_back({.column = kItemConvIdCell,
                            .match = std::to_string(id),
                            .row = ChangedCells(entry->cells, cells),
                            .merge = true});
    }
  }

  std::set<std::string> named;
  for (const auto &[id, updates] : ByRow(updatedEnemies_)) {
    const bool boss = id >= kEnemyBossIdBase;
    const u32 number = boss ? id - kEnemyBossIdBase : id;
    EnemyDefinition m;
    for (const UpdatedEnemy *update : updates) {
      const EnemyDefinition &from = update->definition;
      CopyGiven(from.given, "name", m.name, from.name);
      CopyGiven(from.given, "drops", m.drops, from.drops);
      CopyGiven(from.given, "steals", m.steals, from.steals);
      for (const auto &[column, value] : from.cells)
        m.cells[column] = value;
      m.given.insert(from.given.begin(), from.given.end());
    }
    for (const vfs::Key &key :
         KeyVariants(boss ? kEnemyBossFile : kEnemyZakoFile)) {
      const DatabaseFile rows = DatabaseFile::Base(key);
      const std::optional<FoundRow> stock =
          rows.RowWithId(static_cast<u32>(EnemyColumn::kNumber), number);
      if (!stock)
        continue;
      const char separator = rows.Separator();
      std::vector<std::string> cells = stock->cells;
      EnemyCells(cells, m);
      edits[key].push_back(
          {.column = static_cast<u32>(EnemyColumn::kNumber),
           .match = stock->cells[static_cast<u32>(EnemyColumn::kNumber)],
           .row = ChangedCells(stock->cells, cells, separator),
           .separator = separator,
           .merge = true});
    }
    if (m.given.contains("name")) {
      const std::string chrId = boss ? std::format("bs{:02}", number)
                                     : ZakoId(number);
      WriteLiveName(chrId, m.name);
      named.insert(chrId);
    }
  }
  for (auto it = stockNames_.begin(); it != stockNames_.end();) {
    if (named.contains(it->first)) {
      ++it;
      continue;
    }
    WriteLiveName(it->first, std::nullopt);
    it = stockNames_.erase(it);
  }

  if (edits.empty()) {
    files.Remove(name);
    return;
  }
  files.AddPatch(name, vfs::kPriorityMod, {}, std::move(edits));
}

std::vector<u32> GameTables::UpdatedSkillIds() const {
  std::set<u32> ids;
  for (const auto &[owner, skills] : updatedSkills_)
    for (const UpdatedSkill &skill : skills)
      ids.insert(skill.definition.id);
  return {ids.begin(), ids.end()};
}

std::vector<u32> GameTables::UpdatedEffectIds() const {
  std::set<u32> ids;
  for (const auto &[owner, effects] : updatedEffects_)
    for (const UpdatedEffect &effect : effects)
      ids.insert(effect.id);
  return {ids.begin(), ids.end()};
}

std::vector<u32> GameTables::UpdatedItemIds() const {
  std::set<u32> ids;
  for (const auto &[owner, items] : updatedItems_)
    for (const UpdatedItem &item : items)
      ids.insert(item.id);
  return {ids.begin(), ids.end()};
}

} // namespace bd::engine
