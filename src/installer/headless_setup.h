/**
 * @file    installer/headless_setup.h
 * @brief   Windowless setup, repair and move of an install. RecompLauncher
 *          reads the progress lines from stdout and the exit code.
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
  static constexpr rex::CLIAction kInstallAction = REX_CLI_TOOL_ACTION(
      install,
      "Set the game up from the discs with no window, for RecompLauncher",
      rex::CLIToolOption::kInstanceLock, rex::CLIToolOption::kLogFile);
  static constexpr rex::CLIAction kRepairInstallAction = REX_CLI_TOOL_ACTION(
      repair-install,
      "Check an install against the discs with no window and copy back what "
      "is missing or damaged",
      rex::CLIToolOption::kInstanceLock, rex::CLIToolOption::kLogFile);
  // No log file, to prevent an open file inside the folder being moved.
  static constexpr rex::CLIAction kMoveInstallAction = REX_CLI_TOOL_ACTION(
      move-install,
      "Move the recorded install to the --install-dir folder with no window",
      rex::CLIToolOption::kInstanceLock);

  static constexpr std::array<rex::CLIAction, 8> kActions = {
      kInstallAction,
      kRepairInstallAction,
      kMoveInstallAction,
      REX_CLI_ACTION(install-dir,
                     "The folder --install sets up or "
                     "--repair-install checks, or the new folder for "
                     "--move-install"),
      REX_CLI_ACTION(disc1, "The DVD 1 image for --install and "
                            "--repair-install"),
      REX_CLI_ACTION(disc2, "The DVD 2 image for --install and "
                            "--repair-install"),
      REX_CLI_ACTION(disc3, "The DVD 3 image for --install and "
                            "--repair-install"),
      REX_CLI_ACTION(dlc, "A DLC package for --install and "
                          "--repair-install, repeatable")};

  struct Request {
    std::filesystem::path install_dir;
    // A Games on Demand image fills every slot it is passed for.
    std::array<std::filesystem::path, kDiscCount> discs;
    std::vector<std::filesystem::path> dlc;

    static std::optional<Request> FromCommandLine(const rex::CLIActionHit &hit,
                                                  const rex::CLIArgList &args);
  };

  // Runs whichever of the tool actions the hit names.
  static SetupExit Run(const rex::CLIActionHit &hit,
                       const rex::CLIArgList &args);
  static SetupExit Run(const Request &request);

  // Recopies what is missing, the wrong size or damaged, for the languages
  // and movies the install holds. The install folder defaults to the recorded
  // one.
  static SetupExit Repair(const Request &request);

  // Moves the recorded install to request.install_dir and points the record
  // at it. A failure leaves the source and the record as they were.
  static SetupExit Move(const Request &request);
};

} // namespace bd::installer
