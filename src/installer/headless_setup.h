/**
 * @file    installer/headless_setup.h
 * @brief   Windowless disc setup for RecompLauncher, which reads progress
 *          lines from stdout and the exit code.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <array>
#include <filesystem>
#include <optional>
#include <vector>

#include <rex/cli.h>
#include <rex/types.h>

#include "installer/install_registry.h"

namespace bd::installer {

enum class SetupExit : i32 { kOk = 0, kFailed = 1, kBadArguments = 2 };

class HeadlessSetup {
public:
  static constexpr std::array<rex::CLIAction, 6> kActions = {
      REX_CLI_TOOL_ACTION(prepare-content,
                          "Set the game up from the discs with no window, for "
                          "RecompLauncher",
                          rex::CLIToolOption::kInstanceLock,
                          rex::CLIToolOption::kLogFile),
      REX_CLI_ACTION(install-dir, "The folder --prepare-content sets up"),
      REX_CLI_ACTION(disc1, "The DVD 1 image for --prepare-content"),
      REX_CLI_ACTION(disc2, "The DVD 2 image for --prepare-content"),
      REX_CLI_ACTION(disc3, "The DVD 3 image for --prepare-content"),
      REX_CLI_ACTION(dlc, "A DLC package for --prepare-content, repeatable")};

  struct Request {
    std::filesystem::path install_dir;
    // A Games on Demand image fills every slot it is passed for.
    std::array<std::filesystem::path, kDiscCount> discs;
    std::vector<std::filesystem::path> dlc;

    static std::optional<Request> FromCommandLine(const rex::CLIActionHit &hit,
                                                  const rex::CLIArgList &args);
  };

  static SetupExit Run(const rex::CLIActionHit &hit,
                       const rex::CLIArgList &args);
  static SetupExit Run(const Request &request);
};

} // namespace bd::installer
