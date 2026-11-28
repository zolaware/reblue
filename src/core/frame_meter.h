/**
 * @file    core/frame_meter.h
 * @brief   Frame time, CPU main, CPU render and GPU time for the perf overlay.
 *          Every entry point is a no-op while the overlay is off.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <atomic>
#include <mutex>
#include <optional>

#include <rex/types.h>

namespace bd {

inline constexpr u32 kFrameMeterGraphPoints = 120;

enum class FrameBound : u8 { None, CPUMain, CPURender, GPU };

class FrameMeter {
public:
  struct Sample {
    f64 fps = 0.0;
    f64 frameMs = 0.0;
    f64 worstMs = 0.0;
    f64 mainMs = 0.0;
    f64 renderMs = 0.0;
    f64 gpuMs = 0.0;
    bool gpuAvailable = true;
    FrameBound bound = FrameBound::None;
    f32 graph[kFrameMeterGraphPoints] = {};
    u32 graphCount = 0;
  };

  static FrameMeter &Get();

  bool On() const;

  void TickBegin();
  void TickEnd();

  void RenderBegin();
  void RenderEnd();

  void GPUTime(f64 ms);
  void GPUUnavailable();

  void Present();

  std::optional<Sample> Read() const;

private:
  static constexpr u32 kHistory = 1024;

  struct HistoryEntry {
    u64 ns;
    f32 ms;
  };

  FrameMeter() = default;
  FrameMeter(const FrameMeter &) = delete;
  FrameMeter &operator=(const FrameMeter &) = delete;

  void ResetAccumulators();

  std::atomic<u64> tickStartNs_{0};
  std::atomic<u64> tickNs_{0};
  std::atomic<u32> tickCount_{0};
  std::atomic<u64> renderNs_{0};
  std::atomic<u32> renderCount_{0};
  std::atomic<u64> gpuNs_{0};
  std::atomic<u32> gpuCount_{0};
  std::atomic<bool> gpuUnavailable_{false};

  // The present thread owns everything up to the snapshot, so only the snapshot
  // needs the lock.
  bool wasOn_ = false;
  u64 lastNs_ = 0;
  u64 windowStartNs_ = 0;
  u32 windowFrames_ = 0;
  f32 ring_[kFrameMeterGraphPoints] = {};
  u32 ringHead_ = 0;
  u32 ringCount_ = 0;
  HistoryEntry history_[kHistory] = {};
  u32 historyHead_ = 0;
  u32 historyCount_ = 0;

  mutable std::mutex snapshotMutex_;
  Sample snapshot_;
  bool snapshotValid_ = false;
};

const char *ToString(FrameBound bound);

} // namespace bd
