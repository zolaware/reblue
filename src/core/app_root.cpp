/**
 * @file    core/app_root.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "core/cvar_table.h"
#include "core/app_root.h"

#include <rex/path_settings.h>
#include <rex/platform/file.h>
#include <rex/platform/process.h>
#include <rex/string/text.h>

#include <rex/platform.h>

namespace bd {

namespace {

std::filesystem::path g_app_root_override;

} // namespace

std::filesystem::path UserConfigFolder() {
#if !REX_PLATFORM_WIN32
  if (auto xdg = rex::platform::GetEnvironmentValue("XDG_CONFIG_HOME");
      xdg && !xdg->empty())
    return std::filesystem::path(*xdg) / "reblue";
  if (auto home = rex::platform::GetEnvironmentValue("HOME"); home && !home->empty())
    return std::filesystem::path(*home) / ".config" / "reblue";
#endif
  return {};
}

void SetAppRoot(const std::filesystem::path &root) {
  if (!root.empty())
    g_app_root_override = root;
}

std::filesystem::path CacheRootFor(const std::filesystem::path &root) {
  const auto &cache_root = REX_PATHS().cache_root;
  if (cache_root.GetLayer() > rex::SettingLayer::kTitle) {
    if (std::filesystem::path chosen = cache_root.Get(); !chosen.empty())
      return chosen;
  }
  return root / "cache";
}

std::filesystem::path ProfileRootFor(const std::filesystem::path &root,
                                     std::string_view profile) {
  return root / "profiles" / rex::platform::SanitizeFolderName(profile);
}

std::filesystem::path AppRootFolder() {
  if (!g_app_root_override.empty())
    return g_app_root_override;
  return rex::string::to_path(CvarGet("app.root"));
}

} // namespace bd
