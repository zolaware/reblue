/**
 * @file    platform/reboot.h
 * @brief   Warm reboot (host process relaunch) for restart-bound settings and
 * DLC changes.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <string>
#include <vector>

namespace bd::platform {

class WarmReboot {
public:
  static WarmReboot &Get();

  void SetProfile(std::string name);
  const std::string &Profile() const;
  std::vector<std::string> Args() const;

  // Saves the config and requests a restart with the active profile. Callable
  // from any thread.
  void Request() const;

private:
  std::string profile_;
};

} // namespace bd::platform
