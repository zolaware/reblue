/**
 * @file    gpu/pipeline/pso_precache.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "gpu/pipeline/pso_precache.h"

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <exception>
#include <mutex>
#include <optional>
#include <thread>
#include <unordered_set>
#include <vector>

#include <rex/platform/thread.h>

#include "core/logging.h"
#include "gpu/device.h"
#include "gpu/format.h"
#include "gpu/pipeline/pipeline_cache.h"

namespace bd::gpu {

namespace {

std::mutex g_queueMutex;
std::condition_variable_any g_queueCv;
std::condition_variable g_idleCv;
// Both guarded by g_queueMutex. A worker counts its item in the section that
// pops it. An empty queue with a zero count then means no work is left.
u32 g_inFlight = 0;
bool g_suspended = false;
// Two lanes share one mutex/cv. Priority holds a load's own predicted PSOs so
// they compile ahead of the background backlog (boot replay residual + global
// coverage), the set a draw in the first frames after a load needs warm.
std::deque<PipelineState> g_priorityQueue;
std::deque<PipelineState> g_queue;

std::mutex g_dedupMutex;
std::unordered_set<u64> g_queuedOrDone;

std::atomic<size_t> g_buildFailures{0};

std::once_flag g_startOnce;

void ProcessItem(const PipelineState &state) {
  try {
    if (!GetOrCreatePipeline(state)) {
      const size_t n =
          g_buildFailures.fetch_add(1, std::memory_order_relaxed) + 1;
      if (n == 1 || (n & 0x3FF) == 0)
        REXBD_WARN("pso_precache: GetOrCreatePipeline returned null ({} total, "
                "possible device-loss/transient-alloc failure)",
                n);
    }
  } catch (const std::exception &e) {
    REXBD_ERROR("pso_precache GetOrCreatePipeline exception: {}", e.what());
  } catch (...) {
    REXBD_ERROR("pso_precache GetOrCreatePipeline unknown exception");
  }
}

std::vector<std::jthread> g_workers;

void WorkerLoop(const std::stop_token &stop) {
  // A load hands every worker an 8ms link at once, and at normal priority that
  // convoy preempts the render thread and the frame stretches to 300ms.
  rex::platform::SetCurrentThreadPriority(
      rex::platform::ThreadPriority::kLowest);
  while (!stop.stop_requested()) {
    PipelineState item;
    {
      std::unique_lock<std::mutex> lock(g_queueMutex);
      if (!g_queueCv.wait(lock, stop, [] {
            return !g_priorityQueue.empty() || !g_queue.empty();
          }))
        return;
      if (!g_priorityQueue.empty()) {
        item = g_priorityQueue.front();
        g_priorityQueue.pop_front();
      } else if (!g_queue.empty()) {
        item = g_queue.front();
        g_queue.pop_front();
      } else {
        continue;
      }
      ++g_inFlight;
    }
    ProcessItem(item);
    std::lock_guard<std::mutex> lock(g_queueMutex);
    if (--g_inFlight == 0)
      g_idleCv.notify_all();
  }
}

void StartWorkerPool() {
  std::call_once(g_startOnce, [] {
    const unsigned hw = rex::platform::GetLogicalProcessorCount();
    unsigned count = hw > 3 ? (hw * 2u) / 3u : 2u;
    if (hw > 5u && count > hw - 3u)
      count = hw - 3u; // leave 3 for the game
    if (count < 2u)
      count = 2u;
    std::lock_guard<std::mutex> lock(g_queueMutex);
    for (unsigned i = 0; i < count; ++i)
      g_workers.push_back(rex::platform::Spawn("pso precache", WorkerLoop));
    REXBD_DEBUG("pso_precache: started {} compiler thread(s)", count);
  });
}

// Templates and captures carry a sampleCount of 1 so they stay
// config-independent, but under bd.msaa the scene pass draws at the setting's
// count and its PSO key includes sampleCount. The scene signature, the only
// surface pair BD multisamples, needs this twin or every scene PSO compiles on
// the render thread at first draw.
std::optional<PipelineState> SceneMSAATwin(const PipelineState &state,
                                           nri::Sample_t msaa) {
  if (msaa == 1 || state.renderTargetFormat != kSceneColorFormat ||
      !HasStencil(state.depthStencilFormat))
    return std::nullopt;
  PipelineState twin = state;
  twin.sampleCount = msaa;
  return twin;
}

void EnqueuePipeline(const PipelineState &state, bool priority) {
  if (!Video::HostDevice())
    return;
  const u64 key = HashPipelineState(state);
  {
    std::lock_guard<std::mutex> lock(g_dedupMutex);
    if (!g_queuedOrDone.insert(key).second)
      return;
  }

  StartWorkerPool();

  {
    std::lock_guard<std::mutex> lock(g_queueMutex);
    if (g_suspended)
      return;
    (priority ? g_priorityQueue : g_queue).push_back(state);
  }
  g_queueCv.notify_one();
}

} // namespace

void StopPSOPrecache() {
  std::vector<std::jthread> workers;
  {
    std::lock_guard<std::mutex> lock(g_queueMutex);
    workers.swap(g_workers);
  }
  for (auto &worker : workers)
    worker.request_stop();
  g_queueCv.notify_all();
}

void SuspendPSOPrecache() {
  std::unique_lock<std::mutex> lock(g_queueMutex);
  g_suspended = true;
  g_priorityQueue.clear();
  g_queue.clear();
  g_idleCv.wait(lock, [] { return g_inFlight == 0; });
}

void ResetPSOPrecache() {
  {
    std::lock_guard<std::mutex> lock(g_dedupMutex);
    g_queuedOrDone.clear();
  }
  std::lock_guard<std::mutex> lock(g_queueMutex);
  g_suspended = false;
}

void Video::PrecachePipeline(const PipelineState &state, bool priority) {
  PipelineState sanitized = state;
  SanitizePipelineState(sanitized);
  EnqueuePipeline(sanitized, priority);
  if (const auto twin = SceneMSAATwin(sanitized, CvarMSAASampleCount()))
    EnqueuePipeline(*twin, priority);
}

} // namespace bd::gpu
