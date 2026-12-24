/**
 * @file    engine/graphics/eff_system.cpp
 * @brief   Particle interpolation between the engine's tick snapshots, and
 *          the draws of the sorted particles.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "engine/graphics/eff_system.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <optional>
#include <unordered_map>

#include <rex/memory/endian.h>
#include <rex/ppc/context.h>
#include <rex/ppc/hook.h>
#include <rex/ppc/midasm.h>
#include <rex/types.h>

#include "core/mem.h"
#include "engine/graphics/frame_clock.h"
#include "engine/graphics/frame_interp.h"
#include "engine/graphics/interp_track.h"
#include "engine/state_layout.h"
#include "gpu/gpu.h"

namespace bd::engine {

namespace addr {
REX_GUEST_GLOBAL(be_u32, kParticleDepthBuckets, 0x82DC97A0);
} // namespace addr

namespace {

// g_vObjectDiffuse of bd_effect_ps and g_vDiffuse of bd_effect_fog_ps. Both
// shaders multiply it with the vertex color.
constexpr u32 kParticleTintRegister = 3;
// matVP of bd_effect_vs and bd_effect_fog_vs, one register per clip coordinate.
constexpr u32 kParticleMatrixRegister = 32;
constexpr u32 kParticleDrawStateMask =
    kParticleDepthWriteOff | kParticleFog | kParticleDepthTestOff |
    kParticleBlendMask | kParticleDistortionMask;
// The two repeated vertices between joined strips. Their triangles have no
// area, and the particle pass draws both faces.
constexpr u32 kStripJoinVertices = 2;
constexpr u32 kMaxRunVertices = 4096;
// A run whose tints differ moves them into the 8 bit vertex colors, scaled by
// the largest one. Up to this value the rounding stays within one color step.
constexpr f32 kMaxVertexColorTint = 2.0f;

struct ParticleHostVertex {
  f32 position[3];
  f32 uv[2];
  u32 color;
};
static_assert(sizeof(ParticleHostVertex) == sizeof(ParticleVertex_t));

thread_local std::vector<const ParticleDrawRecord_t *> t_runRecords;
thread_local std::vector<ParticleHostVertex> t_runVertices;

// The bit offsets of red, green, blue and alpha in a D3DCOLOR.
constexpr std::array<u32, 4> kColorShifts = {16, 8, 0, 24};

u32 ScaleColor(u32 color, const f32 scale[4]) {
  u32 out = 0;
  for (size_t i = 0; i < kColorShifts.size(); ++i) {
    const f32 channel = static_cast<f32>((color >> kColorShifts[i]) & 0xFF);
    out |= static_cast<u32>(channel * scale[i] + 0.5f) << kColorShifts[i];
  }
  return out;
}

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

bool ParticleDrawRecord_t::SameDrawState(
    const ParticleDrawRecord_t &other) const {
  return u32(texture) == u32(other.texture) &&
         ((u32(flags) ^ u32(other.flags)) & kParticleDrawStateMask) == 0;
}

ParticleClip::ParticleClip(u32 device)
    : valid_(gpu::Video::VertexShaderConstants(
          device, kParticleMatrixRegister, rows_, std::size(rows_))) {}

bool ParticleClip::Rejects(const ParticleDrawRecord_t &record) const {
  const u32 count = record.vertexCount;
  const auto *vertices = mem::at<const ParticleVertex_t>(record.vertices);
  if (!valid_ || !vertices)
    return false;
  u32 outside = 0xF;
  for (u32 i = 0; i < count && outside; ++i) {
    const f32 x = vertices[i].position[0];
    const f32 y = vertices[i].position[1];
    const f32 z = vertices[i].position[2];
    f32 clip[4];
    for (size_t k = 0; k < std::size(clip); ++k)
      clip[k] = x * rows_[k][0] + y * rows_[k][1] + z * rows_[k][2] +
                rows_[k][3];
    const f32 w = clip[3];
    // A NaN fails every compare and keeps the record.
    outside &= u32{clip[0] < -w} | u32{clip[0] > w} << 1 |
               u32{clip[1] < -w} << 2 | u32{clip[1] > w} << 3;
  }
  return outside != 0;
}

ParticleDrawRun::ParticleDrawRun(u32 record, u32 bucketOffset)
    : lastRecord_(record), lastBucketOffset_(bucketOffset) {
  t_runRecords.clear();
  const auto *first = mem::at<const ParticleDrawRecord_t>(record);
  if (!first)
    return;
  const ParticleClip clip(mem::global_load_fast(addr::kD3DDevice));
  const bool visible = !clip.Rejects(*first);
  if (visible)
    Add(*first);
  const auto *buckets = mem::at<const be_u32>(
      mem::global_load_fast(addr::kParticleDepthBuckets));
  if (!buckets)
    return;
  const ParticleDrawRecord_t *last = first;
  while (true) {
    u32 next = last->next.GetAddress();
    u32 offset = lastBucketOffset_;
    while (!next && offset) {
      offset -= sizeof(be_u32);
      next = buckets[offset / sizeof(be_u32)];
    }
    const auto *candidate = mem::at<const ParticleDrawRecord_t>(next);
    // The engine queues the distortion records itself.
    if (!candidate || (u32(candidate->flags) & kParticleDistortionMask))
      return;
    if (!clip.Rejects(*candidate) &&
        (!visible || !first->SameDrawState(*candidate) || !Add(*candidate)))
      return;
    last = candidate;
    lastRecord_ = next;
    lastBucketOffset_ = offset;
  }
}

bool ParticleDrawRun::Add(const ParticleDrawRecord_t &record) {
  const u32 count = record.vertexCount;
  if (t_runRecords.empty()) {
    for (size_t i = 0; i < std::size(tint_); ++i)
      tint_[i] = record.tint[i];
    vertexCount_ = count;
    t_runRecords.push_back(&record);
    return true;
  }
  if (vertexCount_ + kStripJoinVertices + count > kMaxRunVertices)
    return false;

  const ParticleDrawRecord_t &first = *t_runRecords.front();
  bool same = sameTint_;
  f32 largest[4];
  for (size_t i = 0; i < std::size(tint_); ++i) {
    const f32 value = record.tint[i];
    same = same && value == f32(first.tint[i]);
    largest[i] = std::max(tint_[i], value);
  }
  if (!same) {
    // Written so that a NaN fails too.
    const auto fits = [](f32 value) {
      return value >= 0.0f && value <= kMaxVertexColorTint;
    };
    for (size_t i = 0; i < std::size(tint_); ++i)
      if (!fits(first.tint[i]) || !fits(record.tint[i]))
        return false;
  }
  std::copy(std::begin(largest), std::end(largest), tint_);
  sameTint_ = same;
  vertexCount_ += kStripJoinVertices + count;
  t_runRecords.push_back(&record);
  return true;
}

void ParticleDrawRun::AppendVertices(const ParticleDrawRecord_t &record) const {
  const u32 count = record.vertexCount;
  const auto *source = mem::at<const ParticleVertex_t>(record.vertices);
  if (!count || !source)
    return;
  const bool join = !t_runVertices.empty();
  if (join)
    t_runVertices.push_back(t_runVertices.back());
  const size_t begin = t_runVertices.size() + (join ? 1 : 0);
  t_runVertices.resize(begin + count);
  rex::memory::copy_and_swap_32_unaligned(
      &t_runVertices[begin], source,
      size_t{count} * (sizeof(ParticleVertex_t) / sizeof(u32)));
  if (!sameTint_) {
    f32 scale[4];
    for (size_t i = 0; i < std::size(scale); ++i)
      scale[i] = tint_[i] > 0.0f ? f32(record.tint[i]) / tint_[i] : 0.0f;
    for (size_t i = begin; i < t_runVertices.size(); ++i)
      t_runVertices[i].color = ScaleColor(t_runVertices[i].color, scale);
  }
  if (join)
    t_runVertices[begin - 1] = t_runVertices[begin];
}

void ParticleDrawRun::Draw() const {
  if (t_runRecords.empty())
    return;
  t_runVertices.clear();
  for (const ParticleDrawRecord_t *record : t_runRecords)
    AppendVertices(*record);
  const u32 device = mem::global_load_fast(addr::kD3DDevice);
  gpu::Video::SetPixelShaderConstant(device, kParticleTintRegister, tint_);
  gpu::Video::DrawTriangleStrip(device, t_runVertices.data(),
                                static_cast<u32>(t_runVertices.size()),
                                sizeof(ParticleHostVertex));
}

} // namespace bd::engine

// Replaces the Visual__DrawVerticesUP call of Visual__DrawSortedQueues. The
// loop goes on from the last record of the run.
REX_MIDASM_BRANCH(bdParticleDrawRunHook,
                  (PPCRegister & record, PPCRegister &bucketOffset)) {
  const bd::engine::ParticleDrawRun run(record.u32, bucketOffset.u32);
  run.Draw();
  record.u64 = run.LastRecord();
  bucketOffset.u64 = run.LastBucketOffset();
  return true;
}
REX_MIDASM_AT(bdParticleDrawRunHook, kbdParticleDrawRunHook, before,
              kbdParticleDrawRunHook_Target, r31, r27);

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
