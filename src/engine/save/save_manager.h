/**
 * @file        engine/save/save_manager.h
 *
 * @brief       Host-backed engine "save:" store replacing the XAM content
 *              manager.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <rex/types.h>
#include <toml++/toml.h>

#include "engine/events.h"

namespace rex::filesystem {
class IFileSystem;
}

namespace bd::engine {

enum class SaveStatus : u8 { kOk, kMissing, kStale };

struct ModSaveSection {
  std::string version;
  std::string saveHash;
  toml::table data;
  toml::array rows;
};

using ModSaveSections = std::map<std::string, ModSaveSection, std::less<>>;

struct SaveFile {
  u32 slot = 0;
  i64 modified = 0;
  std::string modifiedText;
};

struct SaveSession {
  SaveStart start = SaveStart::kNewGame;
  std::string saveHash;
  ModSaveSections sections;
  u32 mapCategory = 0;
  u32 mapCombinedNum = 0;

  const ModSaveSection *Section(std::string_view id) const;
  SaveStatus Status(std::string_view id) const;
};

class SaveStore {
public:
  static SaveStore &Get();

  void Init(rex::filesystem::IFileSystem *fs,
            const std::filesystem::path &root);

  // Unbinds the file system of a title that unloaded, so the next Init mounts
  // save: on the new one.
  void Shutdown();

  void SetCurrent(std::string_view slot);

  bool Create(std::string_view slot);

  bool Exists(std::string_view slot) const;

  // Names of every slot dir that holds a savegame.dat (i.e. a real save). The
  // dir name is the engine XCONTENT szFileName the game created the slot with,
  // so it round-trips straight back into enumeration. Empty if not mounted.
  std::vector<std::string> Slots() const;

  void SetCaptured(std::string_view id, ModSaveSection section);
  void SetCapturedRows(std::string_view id, toml::array rows);
  void SaveModData();
  void LoadModData();
  SaveSession BeginSession();
  const std::optional<SaveFile> &File() const { return file_; }

private:
  SaveStore() = default;
  SaveStore(const SaveStore &) = delete;
  SaveStore &operator=(const SaveStore &) = delete;

  std::filesystem::path SlotDir(std::string_view slot) const;

  rex::filesystem::IFileSystem *fs_ = nullptr;
  std::filesystem::path root_;
  std::string current_;

  ModSaveSections captured_;
  ModSaveSections source_;
  ModSaveSections staged_;
  std::string staged_hash_;
  std::optional<SaveFile> staged_file_;
  std::optional<SaveFile> file_;
};

} // namespace bd::engine
