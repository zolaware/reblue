/**
 * @file    core/frame_meter.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "core/cvar_table.h"
#include "core/frame_meter.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <mutex>

namespace bd {

namespace {

constexpr u64 kWindowNs = 500'000'000ull;
constexpr u64 kWorstNs = 1'000'000'000ull;

u64 NowNs() {
  return static_cast<u64>(
      std::chrono::duration_cast<std::chrono::nanoseconds>(
          std::chrono::steady_clock::now().time_since_epoch())
          .count());
}

thread_local u64 t_renderStartNs = 0;

f64 PerCount(std::atomic<u64> &ns, std::atomic<u32> &count, bool &has) {
  const u32 n = count.exchange(0, std::memory_order_relaxed);
  const u64 total = ns.exchange(0, std::memory_order_relaxed);
  has = n != 0;
  return n ? static_cast<f64>(total) * 1e-6 / static_cast<f64>(n) : 0.0;
}

} // namespace

FrameMeter &FrameMeter::Get() {
  static FrameMeter instance;
  return instance;
}

void FrameMeter::ResetAccumulators() {
  tickStartNs_.store(0, std::memory_order_relaxed);
  tickNs_.store(0, std::memory_order_relaxed);
  tickCount_.store(0, std::memory_order_relaxed);
  renderNs_.store(0, std::memory_order_relaxed);
  renderCount_.store(0, std::memory_order_relaxed);
  gpuNs_.store(0, std::memory_order_relaxed);
  gpuCount_.store(0, std::memory_order_relaxed);
  windowFrames_ = 0;
  ringHead_ = ringCount_ = 0;
  historyHead_ = historyCount_ = 0;
}

bool FrameMeter::On() const { return bd::cvars::Get().perf_overlay.Get(); }

void FrameMeter::TickBegin() {
  if (!On())
    return;
  tickStartNs_.store(NowNs(), std::memory_order_relaxed);
}

void FrameMeter::TickEnd() {
  const u64 start = tickStartNs_.exchange(0, std::memory_order_relaxed);
  if (!start)
    return;
  tickNs_.fetch_add(NowNs() - start, std::memory_order_relaxed);
  tickCount_.fetch_add(1, std::memory_order_relaxed);
}

void FrameMeter::RenderBegin() { t_renderStartNs = On() ? NowNs() : 0; }

void FrameMeter::RenderEnd() {
  if (!t_renderStartNs)
    return;
  renderNs_.fetch_add(NowNs() - t_renderStartNs, std::memory_order_relaxed);
  renderCount_.fetch_add(1, std::memory_order_relaxed);
  t_renderStartNs = 0;
}

void FrameMeter::GPUTime(f64 ms) {
  gpuNs_.fetch_add(static_cast<u64>(ms * 1e6), std::memory_order_relaxed);
  gpuCount_.fetch_add(1, std::memory_order_relaxed);
}

void FrameMeter::GPUUnavailable() {
  gpuUnavailable_.store(true, std::memory_order_relaxed);
}

void FrameMeter::Present() {
  if (!On()) {
    wasOn_ = false;
    return;
  }
  const u64 now = NowNs();
  if (!wasOn_) {
    ResetAccumulators();
    lastNs_ = windowStartNs_ = now;
    wasOn_ = true;
    std::lock_guard<std::mutex> lock(snapshotMutex_);
    snapshot_ = Sample{};
    snapshotValid_ = false;
    return;
  }

  const f32 dtMs = static_cast<f32>(static_cast<f64>(now - lastNs_) * 1e-6);
  lastNs_ = now;
  ring_[ringHead_] = dtMs;
  ringHead_ = (ringHead_ + 1) % kFrameMeterGraphPoints;
  ringCount_ = std::min(ringCount_ + 1, kFrameMeterGraphPoints);
  history_[historyHead_] = {now, dtMs};
  historyHead_ = (historyHead_ + 1) % kHistory;
  historyCount_ = std::min(historyCount_ + 1, kHistory);
  ++windowFrames_;

  f32 worst = 0.0f;
  for (u32 i = 0; i < historyCount_; ++i) {
    const HistoryEntry &s = history_[i];
    if (now - s.ns <= kWorstNs)
      worst = std::max(worst, s.ms);
  }

  std::lock_guard<std::mutex> lock(snapshotMutex_);
  Sample &snap = snapshot_;
  snap.worstMs = worst;
  snap.graphCount = ringCount_;
  constexpr u32 kN = kFrameMeterGraphPoints;
  const u32 first = (ringHead_ + kN - ringCount_) % kN;
  for (u32 i = 0; i < ringCount_; ++i)
    snap.graph[i] = ring_[(first + i) % kN];

  if (now - windowStartNs_ < kWindowNs)
    return;
  const f64 seconds = static_cast<f64>(now - windowStartNs_) * 1e-9;
  snap.fps = static_cast<f64>(windowFrames_) / seconds;
  snap.frameMs = seconds * 1000.0 / static_cast<f64>(windowFrames_);
  windowStartNs_ = now;
  windowFrames_ = 0;

  bool hasMain = false, hasRender = false, hasGpu = false;
  snap.mainMs = PerCount(tickNs_, tickCount_, hasMain);
  snap.renderMs = PerCount(renderNs_, renderCount_, hasRender);
  snap.gpuMs = PerCount(gpuNs_, gpuCount_, hasGpu);
  snap.gpuAvailable = !gpuUnavailable_.load(std::memory_order_relaxed);
  hasGpu = hasGpu && snap.gpuAvailable;

  snap.bound = FrameBound::None;
  f64 top = 0.0;
  if (hasMain && snap.mainMs > top) {
    top = snap.mainMs;
    snap.bound = FrameBound::CPUMain;
  }
  if (hasRender && snap.renderMs > top) {
    top = snap.renderMs;
    snap.bound = FrameBound::CPURender;
  }
  if (hasGpu && snap.gpuMs > top)
    snap.bound = FrameBound::GPU;
  snapshotValid_ = true;
}

std::optional<FrameMeter::Sample> FrameMeter::Read() const {
  std::lock_guard<std::mutex> lock(snapshotMutex_);
  if (!snapshotValid_)
    return std::nullopt;
  return snapshot_;
}

const char *ToString(FrameBound bound) {
  switch (bound) {
  case FrameBound::CPUMain:
    return "CPU main";
  case FrameBound::CPURender:
    return "CPU render";
  case FrameBound::GPU:
    return "GPU";
  default:
    return "none";
  }
}

} // namespace bd
