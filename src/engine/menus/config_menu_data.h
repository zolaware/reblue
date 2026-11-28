/**
 * @file    engine/menus/config_menu_data.h
 * @brief   Config menu data layer - VFS, install, mod/DLC queries.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include "engine/menus/config_menu.h"
#include "vfs/vfs.h"

#include <cstddef>
#include <string>
#include <vector>

namespace bd::engine {

class ConfigLayout;

std::string ConfigLayoutPath();
void SaveAndReload();
void FlipMod(int index);
void ReorderMod(int a, int b);
bool InstallMod();
bool InstallDLC();
bool RemoveMod(int index);
bool DeleteDLC(int index);

void ToggleDLC(int index);
bool IsDLCEnabled(int index);

// True once DLC has been installed or deleted this session. Latched until the
// next process launch (DLC mounts at boot, so applying it needs a restart).
bool DlcChanged();

void RefreshLanguages();
size_t LanguageCount();
std::string LanguageCode(int index);
std::string LanguageName(int index);
std::string LanguageKinds(int index);
std::string LanguageSize(int index);
bool LanguageRemovable(int index);

ConfigLayout &GetLayout();

} // namespace bd::engine
