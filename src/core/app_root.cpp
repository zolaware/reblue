/**
 * @file    core/app_root.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "core/cvar_table.h"
#include "core/app_root.h"

#include <rex/platform/file.h>
#include <rex/platform/process.h>

#include "core/settings.h"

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
  const auto &override_path = bd::cvars::Get().cache_path.Get();
  return override_path.empty() ? root / "cache"
                               : std::filesystem::path(override_path);
}

std::filesystem::path ProfileRootFor(const std::filesystem::path &root,
                                     std::string_view profile) {
  return root / "profiles" / rex::platform::SanitizeFolderName(profile);
}

std::filesystem::path AppRootFolder() {
  if (!g_app_root_override.empty())
    return g_app_root_override;
  if (rex::platform::IsPackagedApp()) {
    if (auto config = rex::platform::GetUserConfigFolder("reblue");
        !config.empty())
      return config;
  }
  return rex::platform::GetExecutableFolder();
}

} // namespace bd
