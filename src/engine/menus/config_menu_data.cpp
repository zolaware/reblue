/**
 * @file    engine/menus/config_menu_data.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "engine/menus/config_menu_data.h"
#include "core/i18n.h"
#include "core/logging.h"
#include "engine/menus/settings_model.h"
#include "core/zip_unpack.h"
#include "engine/achievements/achievements.h"
#include "engine/menus/achievements_menu.h"
#include "engine/menus/config_layout.h"
#include "engine/sfx.h"
#include "platform/platform.h"
#include "vfs/vfs.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <set>
#include <system_error>

#define MINIZ_HEADER_FILE_ONLY
#include <miniz.h>

#include <rex/types.h>
#include <rex/string/text.h>
#include <rex/module.h>
#include <rex/ui/ui_system.h>

namespace bd::engine {

namespace {

ConfigLayout s_config_layout;
SectionTemplate s_section_tpl;
TableItemTemplate s_table_item_tpl;
AchievementTableTemplate s_achv_table_tpl;
NodataTemplate s_nodata_tpl;
DetailTemplate s_detail_tpl;
DlcDetailTemplate s_dlc_detail_tpl;
SettingItemTemplate s_setting_item_tpl;
KeybindItemTemplate s_keybind_item_tpl;
// The engine caches a loaded file by name until a later sweep, so each open
// publishes the layout under a new one.
u32 s_layout_generation = 0;
bool s_dlc_changed = false;
bool s_mods_changed = false;

vfs::BootLanguages s_boot_languages;
std::vector<std::string> s_language_codes;
std::map<std::string, u64> s_language_bytes;

struct PackRow {
  std::string id;
  i64 version = 0;
  u64 bytes = 0;
};
std::vector<PackRow> s_packs;

u64 DirectoryBytes(const std::filesystem::path &dir) {
  u64 total = 0;
  std::error_code walk_ec;
  for (const auto &entry :
       std::filesystem::recursive_directory_iterator(dir, walk_ec)) {
    std::error_code file_ec;
    if (!entry.is_regular_file(file_ec) || file_ec)
      continue;
    const u64 size = entry.file_size(file_ec);
    if (!file_ec)
      total += size;
  }
  return total;
}

const PackRow *PackAt(int index) {
  return index >= 0 && index < static_cast<int>(s_packs.size())
             ? &s_packs[static_cast<size_t>(index)]
             : nullptr;
}

u64 LanguageBytesOnDisk(const std::filesystem::path &game,
                        const std::string &code) {
  namespace fs = std::filesystem;

  const auto files = vfs::BootLanguages::Files(code);
  u64 total = 0;
  std::error_code ec;
  const u64 packmem = fs::file_size(game / files.pack, ec);
  if (!ec)
    total += packmem;

  for (const fs::path &dir : {files.memory, files.stream})
    total += DirectoryBytes(game / dir);
  return total;
}

constexpr const char *kMenuMount = "ui:config-menu";

std::string LayoutName() {
  return "l_modmgr_" + std::to_string(s_layout_generation) + ".csv";
}

} // namespace

std::string ConfigLayoutPath() {
  return "d2anime\\modmgr\\" + LayoutName();
}

void ConfigMenu::Mount() {
  SettingsModel &model = SettingsModel::Get();
  const bool inGame = surface_ == Surface::InGame;

  // Restart-bound rows stay listed in-game, grayed rather than hidden, so
  // both surfaces show the same pages.
  model.SetRestartDisabled(inGame);
  model.SetSurface(inGame ? RowSurface::InGame : RowSurface::Title);
  s_config_layout.SetSectionCount(inGame ? ConfigLayout::kInGameSectionCount
                                         : ConfigLayout::kSectionCount);
  s_config_layout.SetStandalone(!inGame);

  auto &mods = vfs::VFS::Get().Mods();

  size_t modCount = mods.Count();
  s_config_layout.SetModCount(modCount);
  s_config_layout.SetAchievementCount(Achievements::Get().Reload().size());
  RefreshLanguages();
  s_config_layout.SetLanguageCount(LanguageCount());
  RefreshPacks();
  s_config_layout.SetContentCount(ContentRowCount());
  // SettingsPage 0..kSettingsPageCount-1 are the sidebar pages, in order.
  // Slots, not rows: a page's section titles are drawn as list entries of
  // their own.
  size_t pageSlots[kSettingsPageCount];
  for (int p = 0; p < kSettingsPageCount; ++p)
    pageSlots[p] = model.SlotCount(static_cast<SettingsPage>(p));
  s_config_layout.SetSettingsCounts(pageSlots, BindEntry::Count());

  // Providers run per read, so each CSV reflects the layout state at that
  // moment. Nothing here needs re-registering when the data behind it changes.
  LayoutMount mount("d2anime\\modmgr\\");
  ++s_layout_generation;
  mount.Add(LayoutName().c_str(), &s_config_layout)
      .Add(ConfigLayout::kTableTemplate, &s_table_item_tpl)
      .Add("l_modmgr_detail.csv", &s_detail_tpl)
      .Add("l_modmgr_section.csv", &s_section_tpl)
      .Add("l_modmgr_nodata.csv", &s_nodata_tpl)
      .Add("l_modmgr_dlcdetail.csv", &s_dlc_detail_tpl)
      .Add("l_modmgr_setting.csv", &s_setting_item_tpl)
      .Add("l_modmgr_keybind.csv", &s_keybind_item_tpl)
      .Add(ConfigLayout::kAchvTemplate, &s_achv_table_tpl);
  // The row icons live on the achievement viewer's own mount, which the camp
  // screen would otherwise be the only thing to bring up.
  AchievementsMenu::RegisterVFS();

  mount.Publish(kMenuMount);
  mods.MountPreviews();
}

void ConfigMenu::Unmount() {
  LayoutMount::Remove(kMenuMount);
  vfs::VFS::Get().Mods().UnmountPreviews();
}

void SaveAndReload() {
  auto &mods = vfs::VFS::Get().Mods();
  mods.Flush();
  mods.Reload();
  REXBD_DEBUG("config mod config saved and reloaded");
}

void FlipMod(int index) {
  auto &mods = vfs::VFS::Get().Mods();
  auto i = static_cast<size_t>(index);
  mods.SetEnabled(i, !mods.IsEnabled(i));
  s_mods_changed = true;
  SoundEffect::Play(SoundEffect::kToggle);
}

void ReorderMod(int a, int b) {
  vfs::VFS::Get().Mods().Swap(static_cast<size_t>(a), static_cast<size_t>(b));
  s_mods_changed = true;
}

namespace {

bool InstallModFromFolder(const std::filesystem::path &src,
                          const std::filesystem::path &mods_dir,
                          vfs::ModCatalog &mods) {
  if (!std::filesystem::exists(src / "mod.toml")) {
    REXBD_WARN("config selected folder has no mod.toml: {}", src.string());
    return false;
  }

  auto folder_name = src.filename().string();
  auto dest = mods_dir / folder_name;

  if (std::filesystem::exists(dest)) {
    REXBD_WARN("config mod folder already exists: {}", dest.string());
    return false;
  }

  std::error_code ec;
  std::filesystem::copy(src, dest, std::filesystem::copy_options::recursive,
                        ec);
  if (ec) {
    REXBD_ERROR("config failed to copy mod: {}", ec.message());
    return false;
  }

  REXBD_DEBUG("config installed mod '{}' from {}", folder_name, src.string());

  // Enable in the active profile's loadout (order file), then reload.
  mods.Enable(folder_name);
  return true;
}

bool InstallModFromZip(const std::filesystem::path &zip_path,
                       const std::filesystem::path &mods_dir,
                       vfs::ModCatalog &mods) {
  mz_zip_archive zip{};
  if (!mz_zip_reader_init_file(&zip, zip_path.string().c_str(), 0)) {
    REXBD_ERROR("config failed to open zip: {}", zip_path.string());
    return false;
  }

  int num_files = static_cast<int>(mz_zip_reader_get_num_files(&zip));

  std::string prefix;
  bool found_mod_toml = false;

  if (mz_zip_reader_locate_file(&zip, "mod.toml", nullptr, 0) >= 0) {
    found_mod_toml = true;
  } else {
    // Fall back to a single top-level folder that contains mod.toml.
    std::string single_dir;
    bool multiple_dirs = false;
    for (int i = 0; i < num_files; i++) {
      char fname[512];
      const mz_uint n =
          mz_zip_reader_get_filename(&zip, i, fname, sizeof(fname));
      if (n == 0 || n >= sizeof(fname) || std::memchr(fname, '\0', n - 1)) {
        REXBD_ERROR("config unreadable entry name in zip {}",
                    zip_path.string());
        mz_zip_reader_end(&zip);
        return false;
      }
      std::string name(fname, n - 1);
      auto slash = name.find('/');
      if (slash == std::string::npos)
        slash = name.find('\\');
      if (slash != std::string::npos) {
        std::string dir = name.substr(0, slash);
        if (single_dir.empty())
          single_dir = dir;
        else if (dir != single_dir) {
          multiple_dirs = true;
          break;
        }
      }
    }
    if (!multiple_dirs && !single_dir.empty()) {
      std::string toml_path = single_dir + "/mod.toml";
      if (mz_zip_reader_locate_file(&zip, toml_path.c_str(), nullptr, 0) >= 0) {
        found_mod_toml = true;
        prefix = single_dir + "/";
      }
    }
  }

  if (!found_mod_toml) {
    REXBD_WARN("config zip has no mod.toml: {}", zip_path.string());
    mz_zip_reader_end(&zip);
    return false;
  }

  std::string folder_name;
  if (prefix.empty()) {
    folder_name = zip_path.stem().string();
  } else {
    folder_name = prefix.substr(0, prefix.size() - 1);
  }

  auto dest = mods_dir / folder_name;
  if (std::filesystem::exists(dest)) {
    REXBD_WARN("config mod folder already exists: {}", dest.string());
    mz_zip_reader_end(&zip);
    return false;
  }

  std::filesystem::create_directories(dest);
  bool extract_ok = true;
  for (int i = 0; i < num_files; i++) {
    if (mz_zip_reader_is_file_a_directory(&zip, i))
      continue;

    char fname[512];
    const mz_uint n = mz_zip_reader_get_filename(&zip, i, fname, sizeof(fname));
    if (n == 0 || n >= sizeof(fname) || std::memchr(fname, '\0', n - 1)) {
      REXBD_ERROR("config unreadable entry name in zip {}", zip_path.string());
      extract_ok = false;
      break;
    }
    std::string name(fname, n - 1);

    std::string relative = name;
    if (!prefix.empty() && name.starts_with(prefix))
      relative = name.substr(prefix.size());

    if (IsUnsafeArchivePath(relative)) {
      REXBD_ERROR("config unsafe entry '{}' in zip {}", name,
               zip_path.string());
      extract_ok = false;
      break;
    }

    auto out_path = dest / relative;
    std::filesystem::create_directories(out_path.parent_path());

    if (!mz_zip_reader_extract_to_file(&zip, i, out_path.string().c_str(), 0)) {
      REXBD_ERROR("config failed to extract: {}", name);
      extract_ok = false;
      break;
    }
  }

  mz_zip_reader_end(&zip);

  if (!extract_ok) {
    std::error_code ec;
    std::filesystem::remove_all(dest, ec);
    return false;
  }

  REXBD_DEBUG("config installed mod '{}' from zip {}", folder_name,
           zip_path.string());

  // Enable in the active profile's loadout (order file), then reload.
  mods.Enable(folder_name);
  return true;
}

} // namespace

bool InstallMod() {
  auto selected = REX_INTERFACE(rex::ui::IUISystem)->ShowFileDialog(
      {.title = i18n::Text("installer.dialog.select_mod"),
       .filters = {{i18n::Text("installer.filter.mod"), "zip;toml"}}});
  if (!selected || selected->empty()) {
    REXBD_DEBUG("mod install canceled");
    return false;
  }

  auto &path = selected->front();
  const auto ext = rex::string::utf8_lower_ascii(path.extension().string());

  auto &mods = vfs::VFS::Get().Mods();
  auto mods_dir = vfs::VFS::Get().Paths().Mods();
  std::filesystem::create_directories(mods_dir);

  const bool installed =
      ext == ".zip" ? InstallModFromZip(path, mods_dir, mods)
                    : InstallModFromFolder(path.parent_path(), mods_dir, mods);
  if (installed)
    s_mods_changed = true;
  return installed;
}

bool InstallDLC() {
  auto selected = REX_INTERFACE(rex::ui::IUISystem)->ShowFileDialog(
      {.title = i18n::Text("installer.dialog.select_dlc"),
       .filters = {{i18n::Text("installer.filter.dlc"), "*"}}});
  if (!selected || selected->empty()) {
    REXBD_INFO("dlc install canceled");
    return false;
  }

  if (!vfs::VFS::Get().DLC().Install(selected->front())) {
    REXBD_ERROR("dlc installation failed");
    return false;
  }

  s_dlc_changed = true;
  return true;
}

bool RemoveMod(int index) {
  auto &mods = vfs::VFS::Get().Mods();
  mods.UnmountPreviews();
  const bool ok = mods.Remove(static_cast<size_t>(index));
  if (ok)
    s_mods_changed = true;
  return ok;
}

bool DeleteDLC(int index) {
  bool ok = vfs::VFS::Get().DLC().Remove(static_cast<size_t>(index));
  if (ok)
    s_dlc_changed = true;
  return ok;
}

bool DlcChanged() { return s_dlc_changed; }

bool ModsChanged() { return s_mods_changed; }

void ResetContentChanges() {
  s_dlc_changed = false;
  s_mods_changed = false;
}

void ToggleDLC(int index) {
  auto &dlc = vfs::VFS::Get().DLC();
  if (index < 0 || index >= static_cast<int>(dlc.Count()))
    return;
  if (dlc.SetEnabled(static_cast<size_t>(index),
                     !dlc.IsEnabled(static_cast<size_t>(index)))) {
    s_dlc_changed = true;
    SoundEffect::Play(SoundEffect::kToggle);
  }
}

bool IsDLCEnabled(int index) {
  auto &dlc = vfs::VFS::Get().DLC();
  return index >= 0 && index < static_cast<int>(dlc.Count()) &&
         dlc.IsEnabled(static_cast<size_t>(index));
}

void RefreshLanguages() {
  const auto game = vfs::VFS::Get().Paths().Game();
  s_boot_languages = vfs::BootLanguages::FromFile(game / "bd_boot.ini");
  s_language_codes = s_boot_languages.Text();
  for (const auto &code : s_boot_languages.Voice()) {
    if (std::find(s_language_codes.begin(), s_language_codes.end(), code) ==
        s_language_codes.end())
      s_language_codes.push_back(code);
  }

  s_language_bytes.clear();
}

size_t LanguageCount() { return s_language_codes.size(); }

std::string LanguageCode(int index) {
  if (index < 0 || index >= static_cast<int>(s_language_codes.size()))
    return {};
  return s_language_codes[static_cast<size_t>(index)];
}

std::string LanguageName(int index) {
  if (index < 0 || index >= static_cast<int>(s_language_codes.size()))
    return {};
  return i18n::Text("locale." + s_language_codes[static_cast<size_t>(index)]);
}

bool LanguageHasText(int index) {
  return index >= 0 && index < static_cast<int>(s_language_codes.size()) &&
         s_boot_languages.HasText(s_language_codes[static_cast<size_t>(index)]);
}

bool LanguageHasVoice(int index) {
  return index >= 0 && index < static_cast<int>(s_language_codes.size()) &&
         s_boot_languages.HasVoice(
             s_language_codes[static_cast<size_t>(index)]);
}

std::string LanguageSize(int index) {
  if (index < 0 || index >= static_cast<int>(s_language_codes.size()))
    return {};
  const std::string &code = s_language_codes[static_cast<size_t>(index)];
  auto it = s_language_bytes.find(code);
  if (it == s_language_bytes.end()) {
    const auto game = vfs::VFS::Get().Paths().Game();
    it = s_language_bytes.emplace(code, LanguageBytesOnDisk(game, code)).first;
  }
  return i18n::Bytes(it->second);
}

bool LanguageRemovable(int index) {
  if (index < 0 || index >= static_cast<int>(s_language_codes.size()))
    return false;
  return s_boot_languages.Removable(
      s_language_codes[static_cast<size_t>(index)]);
}

void RefreshPacks() {
  s_packs.clear();
  for (const vfs::ContentPack &pack : vfs::VFS::Get().Content().Packs())
    s_packs.push_back({.id = pack.id,
                       .version = pack.version,
                       .bytes = DirectoryBytes(pack.dir)});
}

size_t PackCount() { return s_packs.size(); }

size_t ContentRowCount() {
  const size_t packs = PackCount();
  return vfs::VFS::Get().DLC().Count() + (packs > 0 ? packs + 1 : 0);
}

int ContentBreakSlot() {
  return PackCount() > 0 ? static_cast<int>(vfs::VFS::Get().DLC().Count())
                         : -1;
}

int ContentSlotDLC(int slot) {
  return slot >= 0 && slot < static_cast<int>(vfs::VFS::Get().DLC().Count())
             ? slot
             : -1;
}

int ContentSlotPack(int slot) {
  const int first = ContentBreakSlot() + 1;
  return first > 0 && slot >= first &&
                 slot < first + static_cast<int>(PackCount())
             ? slot - first
             : -1;
}

std::string PackName(int index) {
  const PackRow *pack = PackAt(index);
  return pack ? pack->id : std::string();
}

std::string PackVersion(int index) {
  const PackRow *pack = PackAt(index);
  return pack ? i18n::Fmt("menu.pack.version", pack->version) : std::string();
}

std::string PackSize(int index) {
  const PackRow *pack = PackAt(index);
  return pack ? i18n::Fmt("menu.pack.on_disk", i18n::Bytes(pack->bytes))
              : std::string();
}

std::string PackVersionNumber(int index) {
  const PackRow *pack = PackAt(index);
  return pack ? std::to_string(pack->version) : std::string();
}

std::string PackBytes(int index) {
  const PackRow *pack = PackAt(index);
  return pack ? i18n::Bytes(pack->bytes) : std::string();
}

bool PackUpdateReady(int index) {
  const PackRow *pack = PackAt(index);
  return pack && bd::platform::ContentSync::Get().IsPending(pack->id);
}

ConfigLayout &GetLayout() { return s_config_layout; }

} // namespace bd::engine
