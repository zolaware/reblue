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

// True once DLC or a mod has been installed, toggled or deleted, or a mod
// moved, since the title launched. Both apply at the next restart.
bool DlcChanged();
bool ModsChanged();
void ResetContentChanges();

void RefreshLanguages();
size_t LanguageCount();
std::string LanguageCode(int index);
std::string LanguageName(int index);
bool LanguageHasText(int index);
bool LanguageHasVoice(int index);
std::string LanguageSize(int index);
bool LanguageRemovable(int index);

// The content catalog's packs, read when the menu mounts.
void RefreshPacks();
size_t PackCount();
std::string PackName(int index);
std::string PackVersion(int index);
std::string PackSize(int index);
// The bare version number and size, for the list's columns.
std::string PackVersionNumber(int index);
std::string PackBytes(int index);
// True when content sync found a newer version of an installed pack.
bool PackUpdateReady(int index);

// The DLC and content pack list holds the DLC rows, then a section title and
// the packs when there are any.
size_t ContentRowCount();
// The section title's slot, or -1 with no packs.
int ContentBreakSlot();
// The DLC or the pack a slot holds, or -1.
int ContentSlotDLC(int slot);
int ContentSlotPack(int slot);

ConfigLayout &GetLayout();

} // namespace bd::engine
