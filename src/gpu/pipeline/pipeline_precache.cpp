/**
 * @file    gpu/pipeline/pipeline_precache.cpp
 * @brief   Background compiler threads and the compiled-in PSO residual replay.
 *          REBLUE_PSO_CAP builds also capture predictor misses to a
 *          per-session CSV for aggregation by
 *          tools/shader_cache/pso_cache_to_header.py and pso_gen_templates.py.
 *          In the compiled-in residual, shader and decl fields are content
 *          hashes cast to pointers, resolved to live host objects at replay
 *          time.
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "gpu/pipeline/pipeline_precache.h"

#include <cstdint>
#include <exception>
#include <optional>

#ifdef REBLUE_PSO_CAP
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <format>
#include <string>
#include <tuple>
#include <unordered_map>

#include <rex/platform/file.h>
#endif

#include <rex/platform/thread.h>

#include "core/logging.h"
#include "gpu/device.h"
#include "gpu/format.h"
#include "gpu/pipeline/pipeline_cache.h"
#include "gpu/shaders/shader_cache.h"
#include "gpu/vertex_declaration.h"

namespace bd::gpu {

namespace {

// std::vector (not a C array) so an empty include still compiles.
const std::vector<PipelineState> g_pipelineStateCache = {
#include "gpu/pipeline/cache/pipeline_state_cache.h"
};

u64 HashFromPtr(const void *p) {
  return static_cast<u64>(reinterpret_cast<uintptr_t>(p));
}

// Content hash identity of a pipeline, independent of live pointers and the
// MSAA config axis the capture masks. Lets a render thread compile be told
// apart: present in the static residual (its background compile just lost the
// race to this draw) vs a genuine coverage gap.
u64 ResidualKey(PipelineState s, u64 vsHash, u64 psHash, u64 declHash) {
  s.vertexShader = reinterpret_cast<GuestShader *>(vsHash);
  s.pixelShader = reinterpret_cast<GuestShader *>(psHash);
  s.vertexDeclaration = reinterpret_cast<GuestVertexDeclaration *>(declHash);
  s.sampleCount = 1;
  return s.Hash();
}

bool InResidual(u64 residualKey) {
  // Header entries already carry content hash pointers + sanitized POD.
  static const std::unordered_set<u64> keys = [] {
    std::unordered_set<u64> k;
    k.reserve(g_pipelineStateCache.size());
    for (PipelineState e : g_pipelineStateCache) {
      e.sampleCount = 1;
      k.insert(e.Hash());
    }
    return k;
  }();
  return keys.contains(residualKey);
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

#ifdef REBLUE_PSO_CAP

class MissCapture : public rex::NonCopyable {
public:
  struct Entry {
    u64 vsHash = 0;
    u64 psHash = 0; // zero when the draw binds no pixel shader
    u64 declHash = 0;
    u32 renderPassId = 0;
    PipelineState state; // POD fields authoritative, pointers ignored
  };

  static MissCapture &Get() {
    static MissCapture &capture = *new MissCapture();
    return capture;
  }

  void Add(u64 residualKey, Entry entry) {
    // A debug wireframe session would otherwise bake a wireframe twin of every
    // scene PSO into the shipped precache, which no normal run ever binds.
    if (entry.state.fillMode != nri::FillMode::SOLID)
      return;
    // Mask config-dependent fields so captures are user-config-independent.
    entry.state.sampleCount = 1;
    {
      std::lock_guard lock(mutex_);
      if (!entries_.try_emplace(residualKey, entry).second)
        return;
      dirty_ = true;
    }
    std::call_once(writerOnce_, [this] {
      writer_ = rex::platform::Spawn(
          "pso capture",
          [this](const std::stop_token &stop) { WriterLoop(stop); });
      REXBD_DEBUG("pso capture: writing predictor misses to {}",
                  path_.string());
    });
  }

  void Flush() {
    if (writer_.joinable()) {
      writer_.request_stop();
      writer_.join();
    }
    WriteIfDirty();
  }

private:
  MissCapture() = default;

  // Schema shared with the cache header generator: enums as ints, bools 0/1,
  // hashes 16-hex, vertexStrides 16 ints joined by '|'. builtMiss is always 1
  // (only render thread misses are captured), kept for schema compatibility.
  template <typename F> static void Visit(const Entry &e, F &&column) {
    const auto hash = [&](const char *name, u64 value) {
      column(name, std::format("{:016X}", value));
    };
    const auto number = [&](const char *name, auto value) {
      column(name, std::to_string(static_cast<i64>(value)));
    };
    const PipelineState &s = e.state;
    std::string strides;
    for (const u8 stride : s.vertexStrides) {
      if (!strides.empty())
        strides += '|';
      strides += std::to_string(static_cast<u32>(stride));
    }

    hash("vsHash", e.vsHash);
    hash("psHash", e.psHash);
    hash("declHash", e.declHash);
    number("renderPassId", e.renderPassId);
    number("builtMiss", 1);
    number("instancing", s.instancing);
    number("zEnable", s.zEnable);
    number("zWriteEnable", s.zWriteEnable);
    number("stencilEnable", s.stencilEnable);
    number("stencilTwoSided", s.stencilTwoSided);
    number("srcBlend", s.srcBlend);
    number("destBlend", s.destBlend);
    number("cullMode", s.cullMode);
    number("fillMode", s.fillMode);
    number("frontCounterClockwise", s.frontCounterClockwise);
    number("zFunc", s.zFunc);
    number("stencilFunc", s.stencilFunc);
    number("stencilFail", s.stencilFail);
    number("stencilZFail", s.stencilZFail);
    number("stencilPass", s.stencilPass);
    number("stencilFuncCCW", s.stencilFuncCCW);
    number("stencilFailCCW", s.stencilFailCCW);
    number("stencilZFailCCW", s.stencilZFailCCW);
    number("stencilPassCCW", s.stencilPassCCW);
    number("stencilMask", s.stencilMask);
    number("stencilWriteMask", s.stencilWriteMask);
    number("stencilRef", s.stencilRef);
    number("alphaBlendEnable", s.alphaBlendEnable);
    number("blendOp", s.blendOp);
    column("slopeScaledDepthBias",
           std::format("{}", float(s.slopeScaledDepthBias)));
    number("depthBias", s.depthBias);
    number("srcBlendAlpha", s.srcBlendAlpha);
    number("destBlendAlpha", s.destBlendAlpha);
    number("blendOpAlpha", s.blendOpAlpha);
    number("colorWriteEnable", s.colorWriteEnable);
    number("primitiveTopology", s.primitiveTopology);
    column("vertexStrides", strides);
    number("renderTargetFormat", s.renderTargetFormat);
    number("depthStencilFormat", s.depthStencilFormat);
    number("sampleCount", s.sampleCount);
    number("alphaTest", s.alphaTest);
    number("occlusionCounting", s.occlusionCounting);
  }

  void WriteIfDirty() {
    std::vector<Entry> snapshot;
    {
      std::lock_guard lock(mutex_);
      if (!dirty_)
        return;
      snapshot.reserve(entries_.size());
      for (const auto &[key, entry] : entries_)
        snapshot.push_back(entry);
      dirty_ = false;
    }
    std::sort(snapshot.begin(), snapshot.end(),
              [](const Entry &a, const Entry &b) {
                return std::tie(a.vsHash, a.psHash, a.declHash) <
                       std::tie(b.vsHash, b.psHash, b.declHash);
              });

    std::string out;
    const auto append = [&out](const std::string &text) {
      if (!out.empty() && out.back() != '\n')
        out += ',';
      out += text;
    };
    Visit(Entry{},
          [&](const char *name, const std::string &) { append(name); });
    out += '\n';
    for (const Entry &entry : snapshot) {
      Visit(entry,
            [&](const char *, const std::string &value) { append(value); });
      out += '\n';
    }

    if (auto written = rex::platform::WriteHostFile(path_, out); !written) {
      REXBD_WARN("pso capture: csv write failed: {}: {}", path_.string(),
                 written.error().message);
    }
  }

  // Periodic flush. The shutdown sequence writes a final one, so the last 10
  // seconds of a session survive a normal quit too.
  void WriterLoop(const std::stop_token &stop) {
    std::mutex wait;
    std::condition_variable_any wake;
    while (!stop.stop_requested()) {
      std::unique_lock lock(wait);
      wake.wait_for(lock, stop, std::chrono::seconds(10), [] { return false; });
      lock.unlock();
      if (stop.stop_requested())
        break;
      WriteIfDirty();
    }
  }

  // Per-session file: no runtime accumulate/load, so stale rows from older code
  // versions cannot pollute the dump. The aggregation tool accepts multiple
  // CSVs.
  const std::filesystem::path path_ = PipelineCache::FilePath(
      std::format("pso_misses_{:%Y%m%d-%H%M%S}.csv",
                  std::chrono::floor<std::chrono::seconds>(
                      std::chrono::system_clock::now())));
  std::mutex mutex_;
  std::unordered_map<u64, Entry> entries_; // keyed by ResidualKey
  bool dirty_ = false;
  std::once_flag writerOnce_;
  std::jthread writer_;
};

#endif // REBLUE_PSO_CAP

} // namespace

PipelinePrecache &PipelinePrecache::Get() {
  static PipelinePrecache &precache = *new PipelinePrecache();
  return precache;
}

void PipelinePrecache::Compile(const PipelineState &state) {
  try {
    if (!PipelineCache::Get().GetOrCreate(state)) {
      const size_t n =
          buildFailures_.fetch_add(1, std::memory_order_relaxed) + 1;
      if (n == 1 || (n & 0x3FF) == 0)
        REXBD_WARN("pipeline precache: no pipeline was built ({} total, "
                   "possible device-loss/transient-alloc failure)",
                   n);
    }
  } catch (const std::exception &e) {
    REXBD_ERROR("pipeline precache: exception: {}", e.what());
  } catch (...) {
    REXBD_ERROR("pipeline precache: unknown exception");
  }
}

void PipelinePrecache::WorkerLoop(const std::stop_token &stop) {
  // A load hands every worker an 8ms link at once, and at normal priority that
  // convoy preempts the render thread and the frame stretches to 300ms.
  rex::platform::SetCurrentThreadPriority(
      rex::platform::ThreadPriority::kLowest);
  while (!stop.stop_requested()) {
    PipelineState item;
    {
      std::unique_lock lock(queueMutex_);
      if (!queueCV_.wait(lock, stop, [this] {
            return !priorityQueue_.empty() || !queue_.empty();
          }))
        return;
      std::deque<PipelineState> &source =
          priorityQueue_.empty() ? queue_ : priorityQueue_;
      item = source.front();
      source.pop_front();
      ++inFlight_;
    }
    Compile(item);
    std::lock_guard lock(queueMutex_);
    if (--inFlight_ == 0)
      idleCV_.notify_all();
  }
}

void PipelinePrecache::StartWorkers() {
  std::call_once(startOnce_, [this] {
    const unsigned hw = rex::platform::GetLogicalProcessorCount();
    unsigned count = hw > 3 ? (hw * 2u) / 3u : 2u;
    if (hw > 5u && count > hw - 3u)
      count = hw - 3u; // leave 3 for the game
    if (count < 2u)
      count = 2u;
    std::lock_guard lock(queueMutex_);
    for (unsigned i = 0; i < count; ++i)
      workers_.push_back(rex::platform::Spawn(
          "pso precache",
          [this](const std::stop_token &stop) { WorkerLoop(stop); }));
    REXBD_DEBUG("pipeline precache: started {} compiler thread(s)", count);
  });
}

void PipelinePrecache::EnqueueSanitized(const PipelineState &state,
                                        bool priority) {
  if (!Video::HostDevice())
    return;
  const u64 key = state.Hash();
  {
    std::lock_guard lock(dedupMutex_);
    if (!queuedOrDone_.insert(key).second)
      return;
  }

  StartWorkers();

  {
    std::lock_guard lock(queueMutex_);
    if (suspended_)
      return;
    (priority ? priorityQueue_ : queue_).push_back(state);
  }
  queueCV_.notify_one();
}

void PipelinePrecache::Enqueue(const PipelineState &state, bool priority) {
  PipelineState sanitized = state;
  sanitized.Sanitize();
  EnqueueSanitized(sanitized, priority);
  if (const auto twin =
          SceneMSAATwin(sanitized, Video::CvarMSAASampleCount()))
    EnqueueSanitized(*twin, priority);
}

void Video::PrecachePipeline(const PipelineState &state, bool priority) {
  PipelinePrecache::Get().Enqueue(state, priority);
}

// Returns false (leaving the entry for later) if any shader/decl is missing.
bool PipelinePrecache::ResolveAndEnqueue(const PipelineState &entry) {
  GuestShader *vs = FindGuestShaderByHash(HashFromPtr(entry.vertexShader));
  if (!vs)
    return false;
  GuestShader *ps = nullptr;
  if (const u64 psHash = HashFromPtr(entry.pixelShader)) {
    ps = FindGuestShaderByHash(psHash);
    if (!ps)
      return false;
  }
  GuestVertexDeclaration *decl =
      FindVertexDeclarationByHash(HashFromPtr(entry.vertexDeclaration));
  if (!decl)
    return false;

  PipelineState resolved = entry;
  resolved.vertexShader = vs;
  resolved.pixelShader = ps;
  resolved.vertexDeclaration = decl;
  Enqueue(resolved, true);
  return true;
}

void PipelinePrecache::Replay() {
  std::lock_guard lock(replayMutex_);
  if (replayed_)
    return;
  replayed_ = true;
  pending_.clear();
  for (const PipelineState &entry : g_pipelineStateCache) {
    if (!ResolveAndEnqueue(entry))
      pending_.push_back(entry);
  }
}

void PipelinePrecache::Requeue() {
  std::lock_guard lock(replayMutex_);
  if (!replayed_)
    return;
  for (const PipelineState &entry : g_pipelineStateCache)
    ResolveAndEnqueue(entry);
}

void PipelinePrecache::DrainPending() {
  std::lock_guard lock(replayMutex_);
  for (size_t i = 0; i < pending_.size();) {
    if (ResolveAndEnqueue(pending_[i])) {
      pending_[i] = pending_.back();
      pending_.pop_back();
    } else {
      ++i;
    }
  }
}

void PipelinePrecache::RecordMiss(const PipelineState &state,
                                  u32 renderPassId) {
  const u64 vsHash = ShaderHash(state.vertexShader);
  const u64 psHash = ShaderHash(state.pixelShader);
  const u64 declHash =
      state.vertexDeclaration ? state.vertexDeclaration->hash : 0;
  const u64 residualKey = ResidualKey(state, vsHash, psHash, declHash);
  const bool inResidual = vsHash != 0 && InResidual(residualKey);

  // Shipping health metric: every PSO must be residual-compiled or predicted,
  // and a render thread compile is a coverage gap. Once per pipeline.
  if (warned_.insert(state.Hash()).second) {
    // Only a genuine coverage gap warrants WARN. The other two cases are
    // expected and not fixable by capturing/importing:
    //   vsHash==0: a runtime-compiled hcg-HLSL shader (2D/UI/movie blit) with
    //     no content hash, so it can never be in the residual.
    //   inResidual: the pipeline IS in the static residual, and its ungated
    //     background compile just lost the race to this draw (one-time compile,
    //     then cached).
    if (vsHash == 0) {
      REXBD_TRACE("pso: render-thread compile (hcg-HLSL, uncapturable) pass={} "
                  "ps=0x{:016X} decl=0x{:016X}",
                  renderPassId, psHash, declHash);
    } else if (!inResidual) {
      REXBD_WARN("pso: render-thread compile (miss, not in residual) pass={} "
                 "vs=0x{:016X} ps=0x{:016X} decl=0x{:016X}",
                 renderPassId, vsHash, psHash, declHash);
    }
  }

#ifdef REBLUE_PSO_CAP
  // hcg-HLSL VS draws have no content hash and cannot be replayed, and
  // residual-race compiles are already covered by the residual: exclude both
  // so a non-empty CSV means a genuine coverage gap.
  if (vsHash != 0 && !inResidual)
    MissCapture::Get().Add(
        residualKey, {vsHash, psHash, declHash, renderPassId, state});
#endif
}

void PipelinePrecache::Flush() {
#ifdef REBLUE_PSO_CAP
  MissCapture::Get().Flush();
#endif
}

void PipelinePrecache::Stop() {
  std::vector<std::jthread> workers;
  {
    std::lock_guard lock(queueMutex_);
    workers.swap(workers_);
  }
  for (std::jthread &worker : workers)
    worker.request_stop();
  queueCV_.notify_all();
}

void PipelinePrecache::Suspend() {
  std::unique_lock lock(queueMutex_);
  suspended_ = true;
  priorityQueue_.clear();
  queue_.clear();
  idleCV_.wait(lock, [this] { return inFlight_ == 0; });
}

void PipelinePrecache::Reset() {
  {
    std::lock_guard lock(replayMutex_);
    replayed_ = false;
    pending_.clear();
  }
  {
    std::lock_guard lock(dedupMutex_);
    queuedOrDone_.clear();
  }
  std::lock_guard lock(queueMutex_);
  suspended_ = false;
}

} // namespace bd::gpu
