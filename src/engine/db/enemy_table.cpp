/**
 * @file    engine/db/enemy_table.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 * @license   BSD 3-Clause License
 */
#include "engine/db/game_tables.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <rex/ppc/context.h>
#include <rex/ppc/midasm.h>
#include <rex/string/text.h>

#include "core/logging.h"
#include "engine/db/database_file.h"
#include "engine/script/script_man_task.h"
#include "vfs/vfs.h"

namespace bd::engine {

namespace {

constexpr std::string_view kWordBreakers = ",\t\"\r\n";

constexpr std::array<std::string_view, 2> kPreEnemyFiles{
    "database\\pre_enemy_zako.u16", "database\\pre_enemy_zako_act.u16"};
constexpr std::string_view kBattleModelFile =
    "database\\battle\\btl_model_info.csv";
constexpr u32 kBattleModelIdCell = 1;
constexpr std::string_view kEnemyDicFile = "database\\camp\\ene_dic_{}.u16";
constexpr std::string_view kEnemyDicMessageFile =
    "script\\message\\ene_dic_{}.u16";
constexpr std::string_view kEnemyDicModelFile =
    "database\\camp\\ene_dic_mdl.csv";
constexpr u32 kEnemyDicIdCell = 0;
constexpr u32 kEnemyDicNumberCell = 1;
constexpr u32 kEnemyDicTextCell = 10;

// A file the engine reads per enemy by its number. script marks the motion
// script, whose sections are named by the number. download marks a file read
// through bdResolveDownloadPath.
struct EnemyFile {
  std::string_view path;
  bool download = false;
  bool script = false;
};

constexpr std::array<EnemyFile, 5> kEnemyFiles{{
    {"database\\model\\chara\\ene\\model_em{:03}.mdl"},
    {"database\\motcmd\\ene\\mtc_em{:03}.csv"},
    {"database\\battle\\motscr\\motscr_em{:03}.csv", false, true},
    {"database\\eneai\\em\\aix_em{:03}.csv", true},
    {"battle\\icon_enemy\\ic_em{:03}.dds"},
}};

std::string EnemyFilePath(std::string_view path, u32 id) {
  return std::vformat(path, std::make_format_args(id));
}

// The motion script sections are named <emNNN_name.csv> at line starts.
std::vector<u8> RenamedScript(const std::vector<u8> &bytes, u32 base,
                              u32 id) {
  const std::string from = "<" + ZakoId(base) + "_";
  const std::string to = "<" + ZakoId(id) + "_";
  std::string text(bytes.begin(), bytes.end());
  for (size_t at = text.find(from); at != std::string::npos;
       at = text.find(from, at + to.size())) {
    if (at == 0 || text[at - 1] == '\n')
      text.replace(at, from.size(), to);
  }
  return std::vector<u8>(text.begin(), text.end());
}

} // namespace

bool GameTables::EnemyIsStock(u32 id, bool boss) {
  if (!boss && id >= kEnemyAddedFirst && id <= kEnemyAddedLast)
    return false;
  return DatabaseFile::Base(ServedKey(boss ? kEnemyBossFile : kEnemyZakoFile))
      .RowWithId(static_cast<u32>(EnemyColumn::kNumber), id)
      .has_value();
}

std::optional<std::string>
GameTables::AddEnemy(std::string_view owner,
                     const EnemyDefinition &definition) {
  std::optional<std::string> refused = DefineEnemy(owner, definition, true);
  if (!refused)
    ++definitions_;
  return refused;
}

std::optional<std::string>
GameTables::CheckEnemy(const EnemyDefinition &definition) {
  return DefineEnemy({}, definition, false);
}

std::optional<std::string>
GameTables::EnemyFieldsRefused(const EnemyDefinition &d,
                               const std::string &enemy) const {
  if (d.given.contains("name")) {
    if (d.name.empty())
      return std::format("cannot give enemy {} an empty name", enemy);
    if (d.name.find_first_of(kWordBreakers) != std::string::npos)
      return std::string("cannot write a comma, a tab, a double quote or a "
                         "line break in name");
    const size_t units = rex::string::ToUTF16(d.name).size();
    if (units > kEnemyNameUnits)
      return std::format("gives enemy {} a name of {} UTF-16 units, and a "
                         "name holds at most {}",
                         enemy, units, kEnemyNameUnits);
  }
  if (d.bestiary.find_first_of(kTextBreakers) != std::string::npos)
    return std::string("cannot write a tab, a double quote or a line break "
                       "in bestiary");
  const std::array<std::pair<std::string_view, const std::vector<EnemyReward> *>,
                   2>
      lists{{{"drops", &d.drops}, {"steals", &d.steals}}};
  for (const auto &[list, rewards] : lists) {
    if (rewards->size() > kEnemyRewardSlots)
      return std::format("gives enemy {} {} {}, and an enemy holds at most {}",
                         enemy, rewards->size(), list, kEnemyRewardSlots);
    for (const EnemyReward &reward : *rewards)
      if (reward.added && !FindItemId(*reward.added))
        return std::format("names item '{}' in {}, which no mod added",
                           reward.added->Text(), list);
  }
  return std::nullopt;
}

std::optional<std::string>
GameTables::DefineEnemy(std::string_view owner,
                        const EnemyDefinition &definition, bool commit) {
  if (!definition.row.key.empty())
    return DefineNewEnemy(owner, definition, commit);
  const EnemyDefinition &d = definition;
  const u32 number = d.boss ? d.id - kEnemyBossIdBase : d.id;
  if ((d.boss && d.id < kEnemyBossIdBase) || !EnemyIsStock(number, d.boss))
    return std::format("has no stock {} {}", d.boss ? "boss" : "zako", d.id);
  if (d.given.empty())
    return std::string("needs a field to change beside id");
  if (std::optional<std::string> refused =
          EnemyFieldsRefused(d, std::to_string(d.id)))
    return refused;
  if (!commit)
    return std::nullopt;

  UpdatedEnemy updated;
  updated.id = d.id;
  updated.fields.assign(d.given.begin(), d.given.end());
  updated.definition = d;
  if (const UpdatedEnemy *stored =
          StoreUpdate(updatedEnemies_, owner, std::move(updated)))
    LogUpdate(updatedEnemies_, owner, *stored, d.boss ? "boss" : "zako",
              ScriptManTask::EnemyZako().Size() ? "the enemy table" : "");
  return std::nullopt;
}

std::optional<std::string>
GameTables::DefineNewEnemy(std::string_view owner,
                           const EnemyDefinition &definition, bool commit) {
  const EnemyDefinition &d = definition;
  const std::string key = d.row.Text();
  if (DatabaseFile::Base(ServedKey(kEnemyZakoFile)).empty())
    return std::string("cannot read the zako table file");
  if (!EnemyIsStock(d.base, false))
    return std::format("takes a stock zako as base, and {} is not one",
                       d.base);
  if (std::optional<std::string> refused =
          EnemyFieldsRefused(d, "'" + key + "'"))
    return refused;
  const auto existing = std::find_if(
      addedEnemies_.begin(), addedEnemies_.end(),
      [&d](const AddedEnemy &enemy) { return enemy.definition.row == d.row; });
  constexpr size_t kVariantMax = kEnemyAddedLast - kEnemyAddedFirst + 1;
  if (existing == addedEnemies_.end() && addedEnemies_.size() >= kVariantMax)
    return std::format("cannot add enemy '{}', the zako ids {} to {} are all "
                       "taken",
                       key, kEnemyAddedFirst, kEnemyAddedLast);
  if (!commit)
    return std::nullopt;

  AddedEnemy added{std::string(owner), true, d};
  const bool isNew = existing == addedEnemies_.end();
  if (!isNew && *existing == added)
    return std::nullopt;
  if (!isNew) {
    *existing = std::move(added);
  } else {
    addedEnemies_.push_back(std::move(added));
    if (!enemyIdsFixed_)
      std::sort(addedEnemies_.begin(), addedEnemies_.end(),
                [](const AddedEnemy &a, const AddedEnemy &b) {
                  return a.definition.row < b.definition.row;
                });
  }
  MountEnemies();
  WriteEnemyRows(false);
  if (enemyIdsFixed_ && isNew)
    REXBD_WARN("lua [{}] enemy '{}' was defined after the enemy tables were "
               "built, it takes effect at the next load from the title",
               owner, key);
  return std::nullopt;
}

void GameTables::EnemyCells(std::vector<std::string> &cells,
                            const EnemyDefinition &d) const {
  const auto itemId = [this](const EnemyReward &reward) -> std::string {
    const std::optional<u32> id =
        reward.added ? FindItemId(*reward.added) : std::optional(reward.item);
    return id && *id ? std::to_string(*id) : std::string();
  };
  const auto rewards = [&](EnemyColumn first,
                           const std::vector<EnemyReward> &list) {
    for (u32 slot = 0; slot < kEnemyRewardSlots; ++slot) {
      const u32 at = static_cast<u32>(first) + slot * 2;
      cells[at] = slot < list.size() ? itemId(list[slot]) : std::string();
      cells[at + 1] =
          slot < list.size() ? std::to_string(list[slot].rate) : std::string();
    }
  };
  cells.resize(std::max<size_t>(cells.size(), kEnemyColumnCount));
  if (d.given.contains("name"))
    cells[static_cast<u32>(EnemyColumn::kName)] = d.name;
  for (const auto &[column, value] : d.cells)
    cells[column] = std::to_string(value);
  if (d.given.contains("drops"))
    rewards(EnemyColumn::kDropFirst, d.drops);
  if (d.given.contains("steals"))
    rewards(EnemyColumn::kStealFirst, d.steals);
}

void GameTables::MountEnemies() {
  vfs::FileSystem &files = vfs::VFS::Get().Files();
  if (addedEnemies_.empty()) {
    files.Remove(kEnemyPatch);
    files.Remove(kEnemyFilesMount);
    return;
  }

  vfs::DbInserts inserts;
  vfs::DbBlocks blocks;
  for (const vfs::Key &key : KeyVariants(kEnemyZakoFile)) {
    const DatabaseFile rows = DatabaseFile::Base(key);
    const char separator = rows.Separator();
    std::string text;
    for (size_t i = 0; i < addedEnemies_.size(); ++i) {
      const EnemyDefinition &d = addedEnemies_[i].definition;
      std::optional<FoundRow> base =
          rows.RowWithId(static_cast<u32>(EnemyColumn::kNumber), d.base);
      if (!base)
        continue;
      std::vector<std::string> &cells = base->cells;
      EnemyCells(cells, d);
      cells[static_cast<u32>(EnemyColumn::kNumber)] =
          std::format("{:03}", kEnemyAddedFirst + i);
      text += DatabaseFile::Joined(cells, separator) + std::string(kLineBreak);
    }
    if (!text.empty())
      inserts[key].push_back(std::move(text));
  }
  for (const std::string_view file : kPreEnemyFiles)
    for (const vfs::Key &key : KeyVariants(file)) {
      const DatabaseFile rows = DatabaseFile::Base(key);
      const char separator = rows.Separator();
      std::string text;
      for (size_t i = 0; i < addedEnemies_.size(); ++i) {
        std::optional<FoundRow> base =
            rows.RowWithId(0, addedEnemies_[i].definition.base);
        if (!base)
          continue;
        base->cells[0] = std::format("{:03}", kEnemyAddedFirst + i);
        text += DatabaseFile::Joined(base->cells, separator) +
                std::string(kLineBreak);
      }
      if (!text.empty())
        inserts[key].push_back(std::move(text));
    }
  for (const vfs::Key &key : KeyVariants(kBattleModelFile)) {
    const DatabaseFile rows = DatabaseFile::Base(key);
    const char separator = rows.Separator();
    std::string text;
    for (size_t i = 0; i < addedEnemies_.size(); ++i) {
      const std::string base = ZakoId(addedEnemies_[i].definition.base);
      for (const std::string &row : rows) {
        std::vector<std::string> cells = DatabaseFile::Cells(row, separator);
        if (cells.size() <= kBattleModelIdCell ||
            cells[kBattleModelIdCell] != base)
          continue;
        cells[kBattleModelIdCell] =
            ZakoId(kEnemyAddedFirst + static_cast<u32>(i));
        text +=
            DatabaseFile::Joined(cells, separator) + std::string(kLineBreak);
        break;
      }
    }
    if (!text.empty())
      blocks[key].push_back(std::move(text));
  }

  // The bestiary rows go after the stock rows, numbered past the highest
  // stock number. The parser skips rows that start with '#'.
  const auto dictionary = [this, &blocks](const vfs::Key &key, bool words) {
    const DatabaseFile rows = DatabaseFile::Base(key);
    const char separator = rows.Separator();
    u32 number = 0;
    for (const std::string &row : rows) {
      if (row.starts_with('#'))
        continue;
      const std::vector<std::string> cells =
          vfs::TableText::QuotedCells(row, separator);
      if (cells.size() > kEnemyDicNumberCell)
        number = std::max(number,
                          Number(cells[kEnemyDicNumberCell]).value_or(0));
    }
    std::string text;
    for (size_t i = 0; i < addedEnemies_.size(); ++i) {
      const EnemyDefinition &d = addedEnemies_[i].definition;
      for (const std::string &row : rows) {
        if (row.starts_with('#'))
          continue;
        std::vector<std::string> cells =
            vfs::TableText::QuotedCells(row, separator);
        if (Number(cells[kEnemyDicIdCell]) != d.base)
          continue;
        cells[kEnemyDicIdCell] = std::to_string(kEnemyAddedFirst + i);
        if (words) {
          cells.resize(std::max<size_t>(cells.size(), kEnemyDicTextCell + 1));
          cells[kEnemyDicNumberCell] = std::to_string(number + 1 + i);
          if (d.given.contains("bestiary"))
            cells[kEnemyDicTextCell] =
                d.bestiary.find(separator) != std::string::npos
                    ? "\"" + d.bestiary + "\""
                    : d.bestiary;
        }
        text +=
            DatabaseFile::Joined(cells, separator) + std::string(kLineBreak);
        break;
      }
    }
    if (!text.empty())
      blocks[key].push_back(std::move(text));
  };
  for (const std::string_view language : kWordLanguages) {
    const std::string file =
        std::vformat(kEnemyDicFile, std::make_format_args(language));
    for (const vfs::Key &key : KeyVariants(file))
      dictionary(key, true);
    dictionary(vfs::Key::FromRelative(std::vformat(
                   kEnemyDicMessageFile, std::make_format_args(language))),
               true);
  }
  for (const vfs::Key &key : KeyVariants(kEnemyDicModelFile))
    dictionary(key, false);

  files.AddPatch(std::string(kEnemyPatch), vfs::kPriorityMod, {}, {},
                 std::move(blocks), std::move(inserts));

  auto mount = std::make_shared<vfs::GeneratedMount>();
  for (size_t i = 0; i < addedEnemies_.size(); ++i) {
    const u32 id = kEnemyAddedFirst + static_cast<u32>(i);
    const u32 base = addedEnemies_[i].definition.base;
    for (const EnemyFile &file : kEnemyFiles) {
      const std::string from = EnemyFilePath(file.path, base);
      const std::string to = EnemyFilePath(file.path, id);
      std::vector<vfs::Key> sources{vfs::Key::FromRelative(from)};
      std::vector<vfs::Key> targets{vfs::Key::FromRelative(to)};
      if (file.download) {
        sources = KeyVariants(from);
        targets = KeyVariants(to);
      }
      for (size_t k = 0; k < sources.size(); ++k) {
        std::optional<vfs::ReadResult> read = files.Base(sources[k]);
        if (!read)
          continue;
        std::vector<u8> bytes = file.script
                                    ? RenamedScript(read->bytes, base, id)
                                    : std::move(read->bytes);
        mount->Set(targets[k], [bytes = std::move(bytes)] { return bytes; });
      }
    }
  }
  files.Add(std::string(kEnemyFilesMount), vfs::kPriorityGenerated,
            std::move(mount));
}

void GameTables::BuildEnemies() {
  if (!enemyIdsFixed_ && !addedEnemies_.empty()) {
    enemyIdsFixed_ = true;
    REXBD_DEBUG("game_tables zako variants take ids {} to {} this run",
                kEnemyAddedFirst,
                kEnemyAddedFirst + addedEnemies_.size() - 1);
  }
  WriteEnemyRows(true);
}

const ModRowKey *GameTables::EnemyRow(u32 id) const {
  if (id < kEnemyAddedFirst || id - kEnemyAddedFirst >= addedEnemies_.size())
    return nullptr;
  return &addedEnemies_[id - kEnemyAddedFirst].definition.row;
}

std::optional<u32> GameTables::FindEnemyId(const ModRowKey &row) const {
  for (size_t i = 0; i < addedEnemies_.size(); ++i)
    if (addedEnemies_[i].definition.row == row)
      return kEnemyAddedFirst + static_cast<u32>(i);
  return std::nullopt;
}

std::optional<u32> GameTables::DefinedEnemyId(const ModRowKey &row) const {
  for (size_t i = 0; i < addedEnemies_.size(); ++i)
    if (addedEnemies_[i].defined && addedEnemies_[i].definition.row == row)
      return kEnemyAddedFirst + static_cast<u32>(i);
  return std::nullopt;
}

std::optional<u32> GameTables::EnemyBase(u32 id) const {
  if (id < kEnemyAddedFirst || id - kEnemyAddedFirst >= addedEnemies_.size())
    return std::nullopt;
  return addedEnemies_[id - kEnemyAddedFirst].definition.base;
}

} // namespace bd::engine

// ScriptManTask__Init state 0, ahead of the enemy table loads, with the
// bdGetGlobalConfig result in r3, which the hook leaves alone.
REX_MIDASM_HOOK(bdEnemyTablesLoadHook, ()) {
  bd::engine::GameTables::Get().BuildEnemies();
}
REX_MIDASM_AT(bdEnemyTablesLoadHook, kbdEnemyTablesLoadHook, before);

// bdEnemyResourceInit, with the zako id it prints the sound bank name from.
REX_MIDASM_HOOK(bdEnemySoundBankHook, (PPCRegister &r5)) {
  if (const std::optional<u32> base =
          bd::engine::GameTables::Get().EnemyBase(r5.u32))
    r5.u64 = *base;
}
REX_MIDASM_AT(bdEnemySoundBankHook, kbdEnemySoundBankHook, before, r5);
