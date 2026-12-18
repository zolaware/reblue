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

std::filesystem::path AppRootFolder() {
  if (CvarIsSet("app.root"))
    return rex::string::to_path(CvarGet("app.root"));
  if (!g_app_root_override.empty())
    return g_app_root_override;
  // GetAppRoot creates a file to test the folder, so it runs once.
  static const std::filesystem::path sdk_root = [] {
    std::filesystem::path root = rex::platform::GetAppRoot("reblue");
    return root.empty() ? rex::platform::GetExecutableFolder() : root;
  }();
  return sdk_root;
}

} // namespace bd
