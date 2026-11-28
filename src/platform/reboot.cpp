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

WarmReboot &WarmReboot::Get() {
  static WarmReboot instance;
  return instance;
}

void WarmReboot::SetProfile(std::string name) { profile_ = std::move(name); }

const std::string &WarmReboot::Profile() const { return profile_; }

void WarmReboot::Request() const {
  if (auto saved = bd::SaveConfig(REX_PATHS().config_file.Get()); !saved)
    REXBD_WARN("config save failed: {}", saved.error().message);
  rex::app::RequestRestart(Args());
}

std::vector<std::string> WarmReboot::Args() const {
  return {"--bd.profile", profile_};
}

} // namespace bd::platform
