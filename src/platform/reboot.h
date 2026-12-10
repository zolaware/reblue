/**
 * @file    platform/reboot.h
 * @brief   Warm reboot (host process relaunch) for the updater and installer,
 * and the title restart inside the running process.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <functional>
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

// Unloads the title and launches it again in this process. The window, the
// device, audio and input stay up. ReblueApp gives the handler in OnInit.
class TitleRestart {
public:
  static TitleRestart &Get();

  void Init(std::function<void()> handler);

  // Callable from any thread. Returns before the restart runs.
  void Request() const;

private:
  std::function<void()> handler_;
};

} // namespace bd::platform
