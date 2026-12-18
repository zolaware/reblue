/**
 * @file    engine/debug/debug_text.h
 * @brief   Replays the engine's debug text of the last logic tick on the
 *          frames between ticks.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <vector>

#include <rex/types.h>

namespace bd::engine {

// bdDebugTextAppend fills a double buffer that bdRenderDebugText draws once
// per frame. The logic block appends only on a tick, so the frames between
// replay what the tick appended. Main thread only.
class DebugText {
public:
  static DebugText &Get() {
    static DebugText text;
    return text;
  }

  // At the start and the end of a tick's logic block.
  void BeginTick();
  void EndTick();

  // On a frame that skips the logic block.
  void ReplayTick();

  // After the title unloaded. Clears the captured text.
  void Reset();

private:
  DebugText() = default;

  bool open_ = false;
  u32 start_ = 0;
  std::vector<u8> bytes_;
};

} // namespace bd::engine
