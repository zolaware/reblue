/**
 * @file    engine/menus/update_prompt.h
 * @brief   The update check and its offers, in front of the engine's own
 *          downloadable-content load.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <chrono>
#include <string>

#include <rex/types.h>

#include "engine/d2anime/host_main_task.h"
#include "engine/task.h"

namespace bd::engine {

// Engine thread only: the windows it puts the answers in are engine tasks, and
// the engine polls them for input as it does its own screens.
class UpdatePrompt final : public HostMainTask {
public:
  static UpdatePrompt &Get();

  // Once per title tick. True for as long as the title must wait here.
  bool Hold(const Task &parent);

  // The host's own readout and prompt stand down while this owns the answer.
  // Safe from any thread.
  bool Active() const;

  // After the title unloaded. Releases the windows without killing them.
  void Reset();

private:
  UpdatePrompt();
  ~UpdatePrompt();

  enum class Phase {
    kIdle,
    kLoading, // the CSV that carries the windows' variables
    kChecking,
    kAppOffer,
    kAppWorking,
    kAppFailed,
    kAppStaged,
    kContentOffer,
    kContentWorking,
    kDone,
  };

  Phase Current() const { return static_cast<Phase>(CurrentState()); }

  void Open(const Task &parent);
  void Step() override;
  void Release();
  void EnterOffers();
  void EnterContentOffer();
  void ShowCheckLine();

  std::string appVersion_;
  u64 appBytes_ = 0;
  std::chrono::steady_clock::time_point deadline_{};
};

} // namespace bd::engine
