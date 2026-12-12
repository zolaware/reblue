/**
 * @file    engine/map/compass_task.h
 * @brief   The engine's CompassTask, the field compass drawn over the
 *          minimap.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <rex/types.h>

#include "engine/task.h"

namespace bd::engine {

class CompassTask : public Task {
public:
  CompassTask() = default;
  explicit CompassTask(u32 address) : Task(address) {}

  // The host state of the blink hold, defined in compass_task.cpp.
  struct HostState;

  // Whether CompassTask__Draw skips its blink branch on this frame. A blink
  // that starts on a tick holds through every frame until the next tick.
  static bool HoldBlink(bool blinking);

  // Before the title launches.
  static void AttachTitle();

  // After the title unloaded. Clears the blink hold.
  static void DetachTitle();
};

} // namespace bd::engine
