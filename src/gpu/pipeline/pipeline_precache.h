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

  // Precompile the generated pipeline state cache on the background pool,
  // deferring each entry until its shaders/decl exist. Call once after the host
  // device and main pipeline layout are ready.
  void Replay();

  // Queues the resolvable entries again after an MSAA change. States that were
  // queued before are skipped.
  void Requeue();

  // Called right after creating a guest shader / vertex decl so a deferred
  // replay entry waiting on that content hash can resolve and enqueue.
  void DrainPending();

  // Called for every PSO a draw compiled synchronously: a first-encounter miss
  // neither the compiled-in residual nor the predictor covered. Warns once per
  // pipeline, and REBLUE_PSO_CAP builds also write the state to
  // <cache>/pso_misses_<session>.csv for the cache header generator.
  // Precompiled pipelines are never captured, so the dump is exactly what
  // prediction missed. Render thread only.
  void RecordMiss(const PipelineState &state, u32 renderPassId);

  // Write the pending miss capture now (shutdown). No-op outside
  // REBLUE_PSO_CAP, and when nothing new arrived since the last periodic flush.
  void Flush();

  // Stops the compiler threads and joins them. Queued work is dropped.
  void Stop();

  // Discards queued work, refuses new work and returns once no compile is
  // running. The threads stay up.
  void Suspend();

  // Accepts work again with an empty dedup set, and lets the next Replay run.
  void Reset();

private:
  PipelinePrecache() = default;

  bool ResolveAndEnqueue(const PipelineState &entry);
  void EnqueueSanitized(const PipelineState &state, bool priority);
  void StartWorkers();
  void WorkerLoop(const std::stop_token &stop);
  void Compile(const PipelineState &state);

  // The replay mutex is taken before the other two.
  std::mutex replayMutex_;
  // Entries whose shaders/decl do not exist yet stay here until DrainPending
  // finds them resolvable.
  std::vector<PipelineState> pending_;
  bool replayed_ = false;

  std::mutex dedupMutex_;
  std::unordered_set<u64> queuedOrDone_;

  std::once_flag startOnce_;
  std::mutex queueMutex_;
  std::condition_variable_any queueCV_;
  std::condition_variable idleCV_;
  // Both guarded by queueMutex_. A worker counts its item in the section that
  // pops it. An empty queue with a zero count then means no work is left.
  u32 inFlight_ = 0;
  bool suspended_ = false;
  // Two lanes share one mutex/cv. Priority holds a load's own predicted PSOs so
  // they compile ahead of the background backlog (boot replay residual + global
  // coverage), the set a draw in the first frames after a load needs warm.
  std::deque<PipelineState> priorityQueue_;
  std::deque<PipelineState> queue_;
  std::vector<std::jthread> workers_;

  std::atomic<size_t> buildFailures_{0};

  std::unordered_set<u64> warned_;
};

} // namespace bd::gpu
