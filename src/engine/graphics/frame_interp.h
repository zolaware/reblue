/**
 * @file    engine/graphics/frame_interp.h
 * @brief   The frame state of the fps unlock's render interpolation: the frame
 *          counter, the cut and steer ticks and the lock over every track.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <atomic>
#include <limits>
#include <mutex>
#include <unordered_map>

#include <rex/types.h>

#include "engine/graphics/frame_clock.h"

namespace bd::engine {

class FrameInterp {
public:
  // Holds the one lock over the view, world, bone, anime clock, tick counter
  // and HUD tables. A method that takes one requires the caller to hold it.
  class Lock {
  public:
    Lock() : guard_(FrameInterp::Get().mutex_) {}
    Lock(const Lock &) = delete;
    Lock &operator=(const Lock &) = delete;

  private:
    std::lock_guard<std::mutex> guard_;
  };

  static FrameInterp &Get() {
    static FrameInterp interp;
    return interp;
  }

  // Once per bdMainGameStep iteration, before the engine's logic block.
  // Advances the tick clock and releases anything the interpolator deferred.
  void OnGameStep();

  // After the title unloaded. Clears the frame state without touching game
  // memory.
  void Reset();

  // A frame that drew under half the nodes of the last tick frame while an
  // event scene is engaged, which the present skips.
  bool SparseFrame();

  void MarkCameraSteered();

  u64 Frame(const Lock &) const { return frame_; }

  bool CutThisTick() const {
    return cutTick_.load(std::memory_order_relaxed) == TickCount();
  }

  bool SteeredThisTick() const {
    const u64 steer = steerTick_.load(std::memory_order_relaxed);
    const u64 tick = TickCount();
    return steer != ~0ull && tick >= steer && tick - steer <= 1;
  }

  void MarkCut() { cutTick_.store(TickCount(), std::memory_order_relaxed); }

  void CountNodeDraw() { nodeDraws_.fetch_add(1, std::memory_order_relaxed); }

  // In bdFrameSubmitAndDebugHUD, before the frame is submitted.
  void OnFrameSubmit() {
    swapTickDue_ = drawTickDue_;
    drawTickDue_ = TickDue();
  }

  // Serves a counter the engine steps once per tick at the frame's alpha. A
  // fall of more than maxDrop in one tick is a restart: the value it fell from
  // is served for that tick, or it would never be reached. Takes the lock.
  void LerpTickCounter(u32 key, f64 &value,
                       f64 maxDrop = std::numeric_limits<f64>::infinity());

private:
  struct TickCounter {
    double prev = 0.0;
    double curr = 0.0;
    u64 tick = 0;
    u64 lastSeen = 0;
    bool restarted = false;
  };

  FrameInterp() = default;

  std::mutex mutex_;
  u64 frame_ = 0;
  std::atomic<u64> cutTick_{~0ull};
  std::atomic<u64> steerTick_{~0ull};
  std::unordered_map<u32, TickCounter> tickCounters_;
  std::atomic<u32> nodeDraws_{0};
  u32 tickNodeDraws_ = 0;
  bool drawTickDue_ = true;
  bool swapTickDue_ = true;
};

} // namespace bd::engine
