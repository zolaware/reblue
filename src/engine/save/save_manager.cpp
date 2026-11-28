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

#include "core/logging.h"

#include <rex/filesystem/file_system.h>
#include <rex/logging/log_category.h>

#include <system_error>

namespace bd::engine {

namespace {

// Private internal mount. "save:" is a symlink onto "\Saves\<slot>".
constexpr std::string_view kSaveMountPath = "\\Saves";
constexpr std::string_view kSaveSymlink = "save:";
constexpr std::string_view kSaveFileName = "savegame.dat";

} // namespace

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
    REXBD_ERROR("savestore cannot create saves root '{}': {}", root_.string(),
             ec.message());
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
  REXBD_INFO("savestore mounted save: -> {}", root_.string());
}

void SaveStore::SetCurrent(std::string_view slot) {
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
    slots.push_back(entry.path().filename().string());
  }
  return slots;
}

} // namespace bd::engine
