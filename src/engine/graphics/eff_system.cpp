/**
 * @file    engine/graphics/eff_system.cpp
 * @brief   Particle interpolation between the engine's tick snapshots.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "engine/graphics/eff_system.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <unordered_map>

#include <rex/ppc/context.h>
#include <rex/ppc/hook.h>
#include <rex/ppc/midasm.h>
#include <rex/types.h>

#include "core/mem.h"
#include "engine/graphics/frame_clock.h"
#include "engine/graphics/frame_interp.h"
#include "engine/graphics/interp_track.h"

namespace bd::engine {

namespace {

constexpr u32 kEffEmitterTrail = 0x20000;
constexpr u32 kEffParticleSnapshotted = 0x2;
constexpr int kMaxEffEmitters = 256;
constexpr int kMaxEffParticles = 8192;
constexpr u32 kMaxEffTrailPoints = 256;
constexpr float kEffUVWrap = 0.5f;
constexpr u32 kEffCurvesPerEmitter = 22;
constexpr u32 kEffCurveUV = 10;
constexpr u32 kEffCurveMaskUV = 0x100;
constexpr u32 kMaxEffCurveKeys = 64;
constexpr float kEffAgeStep = 1.0f;

// What a particle pass reads once per emitter.
struct EffEmitterSetup {
  u32 ea = 0;
  u32 flags = 0;
  const EffCurve_t *uvCurves = nullptr;
};

struct EffParticleHistory {
  EffParticlePose prev;
  EffParticlePose curr;
  std::vector<float> prevRing;
  std::vector<float> currRing;
  u64 tick = 0;
  u32 spawned = 0;
  u32 captured = 0;
  bool served = false;

  // The UV at alpha, from the emitter's UV curves when it has them, else
  // lerped unless it wrapped.
  void BlendUV(const EffEmitterSetup &em, float life, float alpha,
               float uv[2]) const {
    if (em.uvCurves && life != 0.0f) {
      const float t =
          (prev.age - kEffAgeStep + (curr.age - prev.age) * alpha) / life;
      for (int i = 0; i < 2; ++i)
        em.uvCurves[i].Eval(t, uv[i]);
      return;
    }
    for (int i = 0; i < 2; ++i)
      if (std::fabs(curr.uv[i] - prev.uv[i]) <= kEffUVWrap)
        uv[i] = prev.uv[i] + (curr.uv[i] - prev.uv[i]) * alpha;
  }

  // Writes the pose and trail at alpha. ring is scratch the caller reuses
  // across particles.
  void Blend(EffParticle_t &p, const EffEmitterSetup &em, float alpha,
             std::vector<float> &ring) {
    EffParticlePose out = curr;
    LerpElements(prev.drawPos, curr.drawPos, alpha, out.drawPos, 3);
    MatrixBlend::Lerp(prev.drawMatrix, curr.drawMatrix, alpha, out.drawMatrix);
    LerpElements(prev.size, curr.size, alpha, out.size, 3);
    LerpElements(prev.drawSize, curr.drawSize, alpha, out.drawSize, 3);
    LerpElements(prev.color, curr.color, alpha, out.color, 4);
    BlendUV(em, p.life, alpha, out.uv);
    p.SetPose(em.flags, out);
    if (!currRing.empty()) {
      const int points = int(currRing.size() / 4);
      const int older = int(prevRing.size() / 4);
      const int lead = older - points;
      ring.resize(currRing.size());
      for (int i = 0; i < points; ++i) {
        const float *c = &currRing[size_t(i) * 4];
        const int j = i + lead;
        if (j >= 0 && j < older)
          LerpElements(&prevRing[size_t(j) * 4], c, alpha,
                       &ring[size_t(i) * 4], 4);
        else
          std::copy_n(c, 4, &ring[size_t(i) * 4]);
      }
      p.SetTrail(em.flags, ring);
    }
    served = true;
  }
};

struct EffEmitterMotion {
  float prev[3];
  float curr[3];
  u64 tick = 0;
};

void ShiftTrail(std::vector<float> &points, const float delta[3]) {
  for (size_t i = 0; i + 4 <= points.size(); i += 4)
    for (int k = 0; k < 3; ++k)
      points[i + size_t(k)] -= delta[k];
}

// The live slots of a particle's trail ring, oldest first.
struct EffTrailRing {
  u32 base = 0;
  u32 count = 0;
  u32 head = 0;
  u32 size = 0;

  EffTrailRing(const EffParticle_t &p, u32 flags) {
    if ((flags & kEffEmitterTrail) == 0)
      return;
    const u32 ring = p.ring;
    const u32 live = p.ringCount;
    const u32 capacity = p.ringSize;
    if (ring == 0 || capacity == 0 || capacity > kMaxEffTrailPoints ||
        live > capacity)
      return;
    base = ring;
    count = live;
    head = p.ringHead;
    size = capacity;
  }

  explicit operator bool() const { return base != 0; }

  u32 Slot(u32 i) const {
    return base + ((head + i) % size) * u32(sizeof(EffTrailPoint_t));
  }
};

template <typename F> void ForEachEmitter(const EffSystem_t &sys, F &&fn) {
  u32 emitterEA = sys.emitters.GetAddress();
  auto *emitter = sys.emitters.GetHost();
  for (int e = 0; emitter && e < kMaxEffEmitters; ++e) {
    fn(emitterEA, *emitter);
    emitterEA = emitter->next.GetAddress();
    emitter = emitter->next.GetHost();
  }
}

template <typename F> void ForEachParticle(const EffSystem_t &sys, F &&fn) {
  ForEachEmitter(sys, [&](u32 emitterEA, EffEmitter_t &emitter) {
    EffEmitterSetup em;
    em.ea = emitterEA;
    if (auto *def = emitter.def.GetHost())
      em.flags = def->flags;
    em.uvCurves = emitter.UVCurves();
    u32 particleEA = emitter.particles.GetAddress();
    auto *particle = emitter.particles.GetHost();
    for (int p = 0; particle && p < kMaxEffParticles; ++p) {
      fn(em, particleEA, *particle);
      particleEA = particle->next.GetAddress();
      particle = particle->next.GetHost();
    }
  });
}

} // namespace

struct EffSystem::HostState {
  std::unordered_map<u32, EffParticleHistory> history;
  std::unordered_map<u32, EffEmitterMotion> emitterMotion;
  u64 prunedTick = 0;
};

namespace {

std::optional<EffSystem::HostState> g_host;

void PruneHistories() {
  const u64 tick = TickCount();
  if (g_host->prunedTick == tick)
    return;
  g_host->prunedTick = tick;
  std::erase_if(g_host->history, [tick](const auto &kv) {
    return tick - kv.second.tick > kEffHistoryLinger;
  });
  std::erase_if(g_host->emitterMotion, [tick](const auto &kv) {
    return tick - kv.second.tick > kEffHistoryLinger;
  });
}

} // namespace

bool EffCurve_t::Eval(float t, float &out) const {
  const u32 n = count;
  if (n < 2 || n > kMaxEffCurveKeys)
    return false;
  const auto *k = keys.GetHost();
  if (!k)
    return false;
  out = 0.0f;
  for (u32 i = 0; i + 1 < n; ++i) {
    const float t0 = k[2 * i];
    const float t1 = k[2 * i + 2];
    if (t < t0 || t > t1 || t1 <= t0)
      continue;
    const float v0 = k[2 * i + 1];
    const float v1 = k[2 * i + 3];
    out = v0 + (t - t0) / (t1 - t0) * (v1 - v0);
    return true;
  }
  return true;
}

const EffCurve_t *EffEmitter_t::UVCurves() const {
  const auto *fx = effect.GetHost();
  if (!fx)
    return nullptr;
  const u32 defEA = def.GetAddress();
  const u32 base = fx->emitterDefs;
  if (defEA < base)
    return nullptr;
  const u32 index = (defEA - base) / u32(sizeof(EffEmitterDef_t));
  // index comes from address math, so a def from another effect falls outside
  // this table and only the checked read keeps it from faulting.
  const auto *mask = fx->curveMasks
                         ? mem::try_at<const be_u32>(
                               fx->curveMasks.GetAddress() +
                               index * u32(sizeof(be_u32)))
                         : nullptr;
  const auto *curves = fx->curves.GetHost();
  if (!mask || !curves || (u32(*mask) & kEffCurveMaskUV) == 0)
    return nullptr;
  return curves + (kEffCurvesPerEmitter * index + kEffCurveUV);
}

EffParticlePose EffParticle_t::Pose() const {
  EffParticlePose o;
  o.age = age;
  ReadFloats(size, o.size, 3);
  ReadFloats(color, o.color, 4);
  ReadFloats(uv, o.uv, 2);
  ReadFloats(drawPos, o.drawPos, 3);
  ReadFloats(drawSize, o.drawSize, 3);
  ReadFloats(drawMatrix, o.drawMatrix, 16);
  return o;
}

void EffParticle_t::SetPose(u32 emitterFlags, const EffParticlePose &pose) {
  WriteFloats(size, pose.size, (emitterFlags & kEffEmitterTrail) != 0 ? 2 : 3);
  WriteFloats(color, pose.color, 4);
  WriteFloats(uv, pose.uv, 2);
  WriteFloats(drawPos, pose.drawPos, 3);
  WriteFloats(drawSize, pose.drawSize, 3);
  WriteFloats(drawMatrix, pose.drawMatrix, 16);
}

bool EffParticle_t::ReadTrail(u32 emitterFlags,
                              std::vector<float> &out) const {
  const EffTrailRing r(*this, emitterFlags);
  if (!r) {
    out.clear();
    return false;
  }
  out.resize(size_t(r.count) * 4);
  for (u32 i = 0; i < r.count; ++i) {
    auto *slot = mem::try_at<const EffTrailPoint_t>(r.Slot(i));
    if (!slot) {
      out.clear();
      return false;
    }
    ReadFloats(slot->v, &out[size_t(i) * 4], 4);
  }
  return true;
}

void EffParticle_t::SetTrail(u32 emitterFlags,
                             const std::vector<float> &points) {
  const EffTrailRing r(*this, emitterFlags);
  if (!r)
    return;
  const u32 n = std::min(r.count, u32(points.size() / 4));
  for (u32 i = 0; i < n; ++i) {
    auto *slot = mem::try_at<EffTrailPoint_t>(r.Slot(i));
    if (!slot)
      return;
    WriteFloats(slot->v, &points[size_t(i) * 4], 4);
  }
}

void EffSystem_t::RestoreParticles() {
  if (g_host->history.empty())
    return;
  ForEachParticle(*this, [](const EffEmitterSetup &em, u32 ea,
                            EffParticle_t &p) {
    auto it = g_host->history.find(ea);
    if (it == g_host->history.end() || !it->second.served)
      return;
    p.SetPose(em.flags, it->second.curr);
    p.SetTrail(em.flags, it->second.currRing);
    it->second.served = false;
  });
}

void EffSystem_t::CaptureParticles() {
  const u64 tick = TickCount();
  ForEachEmitter(*this, [tick](u32 ea, EffEmitter_t &e) {
    auto [it, inserted] = g_host->emitterMotion.try_emplace(ea);
    EffEmitterMotion &m = it->second;
    float pos[3];
    ReadFloats(e.worldPos, pos, 3);
    if (inserted || m.tick + 1 != tick)
      std::copy_n(pos, 3, m.prev);
    else
      std::copy_n(m.curr, 3, m.prev);
    std::copy_n(pos, 3, m.curr);
    m.tick = tick;
  });
  ForEachParticle(*this, [tick](const EffEmitterSetup &em, u32 ea,
                                EffParticle_t &p) {
    if ((u32(p.flags) & kEffParticleSnapshotted) == 0)
      return;
    auto [it, inserted] = g_host->history.try_emplace(ea);
    EffParticleHistory &h = it->second;
    const EffParticlePose live = p.Pose();
    if (inserted || h.captured != h.spawned) {
      h.prev = live;
      float anchor[3];
      ReadFloats(p.anchor, anchor, 3);
      float delta[3];
      for (int k = 0; k < 3; ++k)
        delta[k] = live.drawPos[k] - anchor[k];
      const auto motion = g_host->emitterMotion.find(em.ea);
      if (motion != g_host->emitterMotion.end())
        for (int k = 0; k < 3; ++k)
          delta[k] += motion->second.curr[k] - motion->second.prev[k];
      h.prev.Shift(delta);
      p.ReadTrail(em.flags, h.currRing);
      h.prevRing = h.currRing;
      ShiftTrail(h.prevRing, delta);
    } else if (h.tick + 1 == tick) {
      h.prev = h.curr;
      h.prevRing.swap(h.currRing);
      p.ReadTrail(em.flags, h.currRing);
    } else {
      h.prev = live;
      p.ReadTrail(em.flags, h.currRing);
      h.prevRing = h.currRing;
    }
    h.curr = live;
    h.tick = tick;
    h.captured = h.spawned;
    h.served = false;
  });
}

void EffSystem_t::BlendParticles() {
  const u64 tick = TickCount();
  const float alpha = FrameInterp::Get().CutThisTick() ? 1.0f : Alpha();
  std::vector<float> ring;
  ForEachParticle(*this, [&](const EffEmitterSetup &em, u32 ea,
                             EffParticle_t &p) {
    auto it = g_host->history.find(ea);
    if (it == g_host->history.end() || it->second.tick != tick)
      return;
    it->second.Blend(p, em, alpha, ring);
  });
}

void EffSystem::AttachTitle() {
  g_host.emplace();
}

void EffSystem::DetachTitle() {
  g_host.reset();
}

} // namespace bd::engine

REX_MIDASM_HOOK(bdParticleSpawnHook, (u32 particle)) {
  if (bd::engine::InterpolationActive())
    ++bd::engine::g_host->history[particle].spawned;
}
REX_MIDASM_AT(bdParticleSpawnHook, kbdParticleSpawnHook, after, r31);

REX_DETOUR(bdParticleSystemSnapshot, void,
           (bd::engine::EffSystem_t * system)) {
  const bool tick = bd::engine::TickDue();
  if (tick && system)
    system->RestoreParticles();
  original(system);
  if (!bd::engine::InterpolationActive()) {
    bd::engine::g_host->history.clear();
    bd::engine::g_host->emitterMotion.clear();
    return;
  }
  if (tick) {
    if (system)
      system->CaptureParticles();
    bd::engine::PruneHistories();
  }
  if (system)
    system->BlendParticles();
}

REX_DETOUR(bdEffectStepUpdate, void,
           (bd::engine::VisualEffManager_t * manager)) {
  manager->system.RestoreParticles();
  original(manager);
}
