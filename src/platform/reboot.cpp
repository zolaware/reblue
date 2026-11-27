/**
 * @file    platform/reboot.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "platform/reboot.h"
#include "core/app_root.h"
#include "core/cvar_table.h"
#include "core/logging.h"

#include <filesystem>
#include <string>
#include <vector>

#include <rex/app/app.h>
#include <rex/filesystem/file_system.h>
#include <rex/logging/log_category.h>
#include <rex/path_settings.h>

namespace bd::platform {
namespace {

std::string g_active_profile;

} // namespace

std::filesystem::path ConfigFilePath() {
  return REX_PATHS().config_file.Get();
}

void SetProfileContext(std::string profile_name) {
  g_active_profile = std::move(profile_name);
}

void RequestWarmReboot() {
  if (auto saved = bd::SaveConfig(ConfigFilePath()); !saved)
    REXBD_WARN("config save failed: {}", saved.error().message);
  rex::app::RequestRestart(ProfileArgs());
}

std::vector<std::string> ProfileArgs() {
  return {"--bd.profile", g_active_profile};
}

} // namespace bd::platform
