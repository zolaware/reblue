/**
 * @file    gpu/pipeline/pipeline_precache.h
 * @brief   Compiles predicted pipelines and the compiled-in pipeline state
 *          cache off the render thread, and reports the draws neither covered.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <mutex>
#include <thread>
#include <unordered_set>
#include <vector>

#include <rex/types.h>
#include <rex/utility.h>

#include "gpu/pipeline/pipeline_state.h"

namespace bd::gpu {

class PipelinePrecache : public rex::NonCopyable {
public:
  static PipelinePrecache &Get();

  void Enqueue(const PipelineState &state, bool priority);

  // Call after the device and the main pipeline layout exist.
  void Replay();

  void Requeue();

  // Call after creating a shader or a vertex declaration.
  void DrainPending();

  // Render thread only. REBLUE_PSO_CAP builds also write the state to
  // <cache>/pso_misses_<session>.csv.
  void RecordMiss(const PipelineState &state, u32 renderPassId);

  void Flush();

  void Stop();

  // Returns once no compile is running. The threads stay up.
  void Suspend();

  void Reset();

private:
  PipelinePrecache() = default;

  bool ResolveAndEnqueue(const PipelineState &entry);
  void EnqueueSanitized(const PipelineState &state, bool priority);
  void StartWorkers();
  void WorkerLoop(const std::stop_token &stop);
  void Compile(const PipelineState &state);

  // Taken before dedupMutex_ and queueMutex_.
  std::mutex replayMutex_;
  std::vector<PipelineState> pending_;
  bool replayed_ = false;

  std::mutex dedupMutex_;
  std::unordered_set<u64> queuedOrDone_;

  std::once_flag startOnce_;
  std::mutex queueMutex_;
  std::condition_variable_any queueCV_;
  std::condition_variable idleCV_;
  // Both guarded by queueMutex_. A worker counts its item in the section that
  // pops it, so an empty queue with a zero count means no work is left.
  u32 inFlight_ = 0;
  bool suspended_ = false;
  std::deque<PipelineState> priorityQueue_;
  std::deque<PipelineState> queue_;
  std::vector<std::jthread> workers_;

  std::atomic<size_t> buildFailures_{0};

  std::unordered_set<u64> warned_;
};

} // namespace bd::gpu
