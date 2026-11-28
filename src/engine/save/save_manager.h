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
#include <string>
#include <string_view>
#include <vector>

namespace rex::filesystem {
class IFileSystem;
}

namespace bd::engine {

class SaveStore {
public:
  static SaveStore &Get();

  void Init(rex::filesystem::IFileSystem *fs,
            const std::filesystem::path &root);

  void SetCurrent(std::string_view slot);

  bool Create(std::string_view slot);

  bool Exists(std::string_view slot) const;

  // Names of every slot dir that holds a savegame.dat (i.e. a real save). The
  // dir name is the engine XCONTENT szFileName the game created the slot with,
  // so it round-trips straight back into enumeration. Empty if not mounted.
  std::vector<std::string> Slots() const;

private:
  SaveStore() = default;
  SaveStore(const SaveStore &) = delete;
  SaveStore &operator=(const SaveStore &) = delete;

  std::filesystem::path SlotDir(std::string_view slot) const;

  rex::filesystem::IFileSystem *fs_ = nullptr;
  std::filesystem::path root_;
};

} // namespace bd::engine
