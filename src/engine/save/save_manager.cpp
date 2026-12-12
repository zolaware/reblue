/**
 * @file        engine/save/save_manager.cpp
 * @brief   Backed by an SDK host directory mount. The XContentCreate hook
 *          re-points save: per slot.
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "engine/save/save_manager.h"

#include "core/guest_global.h"
#include "core/logging.h"
#include "core/memory_helpers.h"
#include "core/toml_file.h"
#include "engine/game.h"
#include "engine/game_task.h"
#include "engine/save/save_types.h"
#include "engine/script/script.h"
#include "engine/script/stage_record.h"

#include <rex/filesystem/file_system.h>
#include <rex/hash.h>
#include <rex/logging/log_category.h>
#include <rex/platform/file.h>
#include <rex/string/text.h>

#include <cstdint>
#include <ctime>
#include <format>
#include <sstream>
#include <system_error>
#include <utility>

namespace bd::engine {

namespace {

// Private internal mount. "save:" is a symlink onto "\Saves\<slot>".
constexpr std::string_view kSaveMountPath = "\\Saves";
constexpr std::string_view kSaveSymlink = "save:";
constexpr std::string_view kSaveFileName = "savegame.dat";
constexpr std::string_view kModsFileName = "mods_savegame.dat";
constexpr i64 kModsFormat = 3;
constexpr i64 kModsFormatBefore = 2;
constexpr std::string_view kLegacyModsFileName = "mods.toml";
constexpr i64 kLegacyModsFormat = 1;
constexpr AreaCategory kNewGameMapCategory = AreaCategory::Wd;
constexpr u32 kNewGameMapCombinedNum = 208;

i64 Modified(const SaveTime_t &t) {
  std::tm local{};
  local.tm_year = static_cast<int>(static_cast<u16>(t.year)) - 1900;
  local.tm_mon = static_cast<int>(static_cast<u16>(t.month)) - 1;
  local.tm_mday = static_cast<int>(static_cast<u16>(t.day));
  local.tm_hour = static_cast<int>(static_cast<u16>(t.hour));
  local.tm_min = static_cast<int>(static_cast<u16>(t.minute));
  local.tm_sec = static_cast<int>(static_cast<u16>(t.second));
  local.tm_isdst = -1;
  return static_cast<i64>(std::mktime(&local));
}

SaveFile FileOf(u32 slot, const SaveTime_t &t) {
  return {slot, Modified(t),
          std::format("{:04}-{:02}-{:02} {:02}:{:02}",
                      static_cast<u16>(t.year), static_cast<u16>(t.month),
                      static_cast<u16>(t.day), static_cast<u16>(t.hour),
                      static_cast<u16>(t.minute))};
}

const ContentTask *Content() {
  const u32 task = mem::global_load(addr::kContentTask);
  return task ? mem::try_at<const ContentTask>(task) : nullptr;
}

std::optional<std::string> SaveHash(const std::filesystem::path &file) {
  const auto bytes = rex::platform::ReadHostFile(file);
  if (!bytes)
    return std::nullopt;
  return std::format("{:016x}", rex::HashXXH3(*bytes));
}

const toml::table *ModsOf(const toml::table &file) {
  const i64 format = file["format"].value_or(i64{0});
  if (format != kModsFormat && format != kModsFormatBefore)
    return nullptr;
  return file["mods"].as_table();
}

ModSaveSections Sections(const toml::table &mods) {
  ModSaveSections sections;
  for (auto &&[key, node] : mods) {
    const toml::table *entry = node.as_table();
    if (!entry)
      continue;
    ModSaveSection section;
    section.version = (*entry)["version"].value_or(std::string{});
    section.saveHash = (*entry)["save_hash"].value_or(std::string{});
    if (const toml::table *data = (*entry)["data"].as_table())
      section.data = *data;
    if (const toml::array *rows = (*entry)["rows"].as_array())
      section.rows = *rows;
    sections.emplace(std::string(key.str()), std::move(section));
  }
  return sections;
}

bool WriteMods(const std::filesystem::path &path,
               const ModSaveSections &sections) {
  toml::table mods;
  for (const auto &[id, section] : sections) {
    toml::table entry;
    entry.insert("version", section.version);
    entry.insert("save_hash", section.saveHash);
    entry.insert("data", section.data);
    if (!section.rows.empty())
      entry.insert("rows", section.rows);
    mods.insert_or_assign(id, std::move(entry));
  }

  toml::table file;
  file.insert("format", kModsFormat);
  file.insert("mods", std::move(mods));
  std::ostringstream text;
  text << file << '\n';
  if (auto written = rex::platform::WriteHostFile(path, text.str()); !written) {
    REXBD_ERROR("savestore cannot write {}: {}", rex::string::PathToUTF8(path),
                written.error().message);
    return false;
  }
  return true;
}

bool MoveLegacyMods(const std::filesystem::path &dir) {
  const std::filesystem::path legacy = dir / kLegacyModsFileName;
  std::error_code ec;
  if (!std::filesystem::exists(legacy, ec))
    return false;
  const std::optional<toml::table> file = LoadTOML(legacy);
  if (!file)
    return false;
  if ((*file)["format"].value_or(i64{0}) != kLegacyModsFormat) {
    REXBD_WARN("savestore {} in '{}' is not format {}, left in place",
               kLegacyModsFileName, rex::string::PathToUTF8(dir.filename()),
               kLegacyModsFormat);
    return false;
  }
  const toml::table *mods = (*file)["mods"].as_table();
  if (!mods)
    return false;

  ModSaveSections sections = Sections(*mods);
  const std::string hash = (*file)["save_hash"].value_or(std::string{});
  for (auto &[id, section] : sections)
    section.saveHash = hash;
  if (!WriteMods(dir / kModsFileName, sections))
    return false;
  std::filesystem::remove(legacy, ec);
  REXBD_INFO("savestore moved {} into {} in '{}'", kLegacyModsFileName,
             kModsFileName, rex::string::PathToUTF8(dir.filename()));
  return true;
}

} // namespace

const ModSaveSection *SaveSession::Section(std::string_view id) const {
  const auto it = sections.find(id);
  return it != sections.end() ? &it->second : nullptr;
}

SaveStatus SaveSession::Status(std::string_view id) const {
  if (start == SaveStart::kNewGame)
    return SaveStatus::kOk;
  const ModSaveSection *section = Section(id);
  if (!section)
    return SaveStatus::kMissing;
  if (start == SaveStart::kRetry)
    return SaveStatus::kOk;
  return section->saveHash == saveHash ? SaveStatus::kOk : SaveStatus::kStale;
}

SaveStore &SaveStore::Get() {
  static SaveStore instance;
  return instance;
}

std::filesystem::path SaveStore::SlotDir(std::string_view slot) const {
  return root_ / std::filesystem::path(std::string(slot));
}

void SaveStore::Init(rex::filesystem::IFileSystem *fs,
                     const std::filesystem::path &root) {
  if (fs_)
    return;
  if (!fs) {
    REXBD_ERROR("savestore no file system to mount on");
    return;
  }

  root_ = root;
  std::error_code ec;
  std::filesystem::create_directories(root_, ec);
  if (ec) {
    REXBD_ERROR("savestore cannot create saves root '{}': {}",
                rex::string::PathToUTF8(root_), ec.message());
    return;
  }

  using rex::filesystem::MountFlags;
  auto mounted = fs->Mount({std::string(kSaveMountPath),
                            rex::filesystem::ProviderType::kHostDirectory,
                            root_,
                            MountFlags::kWritable});
  if (!mounted) {
    REXBD_ERROR("savestore mount failed: {}", mounted.error().message);
    return;
  }
  fs_ = fs;
  REXBD_INFO("savestore mounted save: -> {}", rex::string::PathToUTF8(root_));
}

void SaveStore::Shutdown() {
  fs_ = nullptr;
  current_.clear();
  captured_.clear();
  source_.clear();
  staged_.clear();
  staged_hash_.clear();
  staged_file_.reset();
  file_.reset();
}

void SaveStore::SetCurrent(std::string_view slot) {
  current_ = slot;
  if (!fs_)
    return;
  std::string target = std::string(kSaveMountPath) + "\\" + std::string(slot);
  // Link keeps the first link with a name, so drop the old one first.
  (void)fs_->Unlink(kSaveSymlink);
  if (auto linked = fs_->Link(kSaveSymlink, target); !linked)
    REXBD_ERROR("savestore link failed: {}", linked.error().message);
}

bool SaveStore::Create(std::string_view slot) {
  std::error_code ec;
  std::filesystem::create_directories(SlotDir(slot), ec);
  if (ec) {
    REXBD_ERROR("savestore failed to create slot dir '{}': {}", slot,
             ec.message());
    return false;
  }
  return true;
}

bool SaveStore::Exists(std::string_view slot) const {
  std::error_code ec;
  return std::filesystem::exists(SlotDir(slot) / kSaveFileName, ec);
}

std::vector<std::string> SaveStore::Slots() const {
  std::vector<std::string> slots;
  if (root_.empty())
    return slots;
  std::error_code ec;
  for (const auto &entry : std::filesystem::directory_iterator(root_, ec)) {
    if (!entry.is_directory(ec))
      continue;
    if (!std::filesystem::exists(entry.path() / kSaveFileName, ec))
      continue;
    slots.push_back(rex::string::PathToUTF8(entry.path().filename()));
  }
  return slots;
}

void SaveStore::SetCaptured(std::string_view id, ModSaveSection section) {
  captured_.insert_or_assign(std::string(id), std::move(section));
}

void SaveStore::SetCapturedRows(std::string_view id, toml::array rows) {
  auto found = captured_.find(id);
  if (found == captured_.end()) {
    ModSaveSection section;
    if (const auto from = source_.find(id); from != source_.end())
      section = from->second;
    found = captured_.emplace(std::string(id), std::move(section)).first;
  }
  found->second.rows = std::move(rows);
}

void SaveStore::SaveModData() {
  if (current_.empty() || root_.empty())
    return;
  const std::filesystem::path dir = SlotDir(current_);
  const std::filesystem::path path = dir / kModsFileName;
  if (const ContentTask *content = Content())
    file_ = FileOf(static_cast<u32>(i32(content->slot)) + 1,
                   content->writeBlock.time);

  std::error_code ec;
  if (source_.empty() && captured_.empty() &&
      !std::filesystem::exists(path, ec) &&
      !std::filesystem::exists(dir / kLegacyModsFileName, ec))
    return;

  const std::optional<std::string> hash = SaveHash(dir / kSaveFileName);
  if (!hash) {
    REXBD_ERROR("savestore cannot read the save in '{}', mod data not saved",
                current_);
    return;
  }

  ModSaveSections sections;
  for (const auto &[id, section] : source_)
    if (!captured_.contains(id))
      sections.emplace(id, section);
  for (const auto &[id, section] : captured_) {
    ModSaveSection written = section;
    written.saveHash = *hash;
    sections.insert_or_assign(id, std::move(written));
  }

  if (sections.empty()) {
    if (std::filesystem::exists(path, ec))
      std::filesystem::remove(path, ec);
    source_.clear();
  } else if (WriteMods(path, sections)) {
    source_ = std::move(sections);
  } else {
    return;
  }
  std::filesystem::remove(dir / kLegacyModsFileName, ec);
}

void SaveStore::LoadModData() {
  staged_.clear();
  staged_hash_.clear();
  staged_file_.reset();
  if (current_.empty() || root_.empty())
    return;
  const std::filesystem::path dir = SlotDir(current_);
  if (const ContentTask *content = Content()) {
    const SaveBlock_t &block =
        i32(content->blockSelector) != 0 ? content->writeBlock
                                         : content->readBlock;
    staged_file_ =
        FileOf(static_cast<u32>(i32(content->slot)) + 1, block.time);
  }
  std::error_code ec;
  if (!std::filesystem::exists(dir / kModsFileName, ec))
    MoveLegacyMods(dir);
  const std::optional<toml::table> file = LoadTOML(dir / kModsFileName);
  if (!file)
    return;
  const toml::table *mods = ModsOf(*file);
  if (!mods) {
    REXBD_WARN("savestore {} in '{}' has no format {} mods table",
               kModsFileName, current_, kModsFormat);
    return;
  }
  if (const std::optional<std::string> hash = SaveHash(dir / kSaveFileName))
    staged_hash_ = *hash;
  staged_ = Sections(*mods);
}

SaveSession SaveStore::BeginSession() {
  SaveSession session;
  const ContentTask *content = Content();
  const bool restore = content && i32(content->restoreFromBlock) != 0;
  const bool plus = content && i32(content->gameNew2) != 0;
  const bool retry = content && i32(content->blockSelector) != 0;
  if (!restore)
    session.start = SaveStart::kNewGame;
  else if (plus)
    session.start = SaveStart::kNewGamePlus;
  else if (retry)
    session.start = SaveStart::kRetry;
  else
    session.start = SaveStart::kLoadGame;

  switch (session.start) {
  case SaveStart::kNewGame:
    captured_.clear();
    source_.clear();
    file_.reset();
    break;
  case SaveStart::kLoadGame:
  case SaveStart::kNewGamePlus:
    captured_.clear();
    source_ = staged_;
    file_ = staged_file_;
    session.saveHash = staged_hash_;
    session.sections = source_;
    if (session.start == SaveStart::kNewGamePlus)
      file_.reset();
    break;
  case SaveStart::kRetry:
    session.sections = captured_;
    break;
  }

  if (restore && !plus) {
    const SaveBlock_t &block = retry ? content->writeBlock : content->readBlock;
    session.mapCategory = block.mapCategory;
    session.mapCombinedNum = block.mapCombinedNum;
  } else {
    const GameTask task = Game::Get().GameTask();
    session.mapCategory = task.MapCategory();
    session.mapCombinedNum = task.MapCombinedNum();
    if (session.mapCategory == 0 && session.mapCombinedNum == 0) {
      session.mapCategory = static_cast<u32>(kNewGameMapCategory);
      session.mapCombinedNum = kNewGameMapCombinedNum;
    }
  }
  return session;
}

} // namespace bd::engine
