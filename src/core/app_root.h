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

namespace bd {

// The app.root the user set, else the root SetAppRoot gave, else the SDK's
// app root for reblue, else the executable folder.
std::filesystem::path AppRootFolder();

// Replaces the SDK app root for the rest of the session once the install root
// is known.
void SetAppRoot(const std::filesystem::path &root);

inline constexpr const char *kConfigFileName = "reblue.toml";

// XDG_CONFIG_HOME or ~/.config with reblue's folder appended. Empty when
// neither is set, and on Windows, which anchors this data in HKCU.
std::filesystem::path UserConfigFolder();

} // namespace bd
