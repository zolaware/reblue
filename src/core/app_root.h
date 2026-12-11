/**
 * @file    core/app_root.h
 * @brief   Anchor directory for the app data the host keeps (cache, logs,
 *          legacy config).
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <filesystem>
#include <string_view>

namespace bd {

// The app.root setting, or the root SetAppRoot gave.
std::filesystem::path AppRootFolder();

// Overrides the above for the rest of the session once the installer picks an
// install root, since app.root is frozen by then.
void SetAppRoot(const std::filesystem::path &root);

// The cache directory for an install rooted at 'root'. A value the user gave
// app.cache_root wins, so it is the same answer the game reaches at boot.
std::filesystem::path CacheRootFor(const std::filesystem::path &root);

inline constexpr const char *kConfigFileName = "reblue.toml";

// <root>/profiles/<profile>, the profile name passed through
// SanitizeFolderName the way the boot resolves it.
std::filesystem::path ProfileRootFor(const std::filesystem::path &root,
                                     std::string_view profile);

// XDG_CONFIG_HOME or ~/.config with reblue's folder appended. Empty when
// neither is set, and on Windows, which anchors this data in HKCU.
std::filesystem::path UserConfigFolder();

} // namespace bd
