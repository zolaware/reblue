/**
 * @file    engine/graphics/eff_system.h
 * @brief   The engine's particle system, its emitters and particles, and the
 *          effect manager that steps it.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <cstddef>
#include <vector>

#include <rex/kernel/types/memory.h>
#include <rex/types.h>

namespace bd::engine {

struct EffEmitter_t;
struct EffParticle_t;

struct EffEmitterDef_t {
  /* 0x000 */ u8 unk_0x000[0x4C];
  /* 0x04C */ be_u32 flags;
  /* 0x050 */ u8 unk_0x050[0x230 - 0x50];
};
static_assert(offsetof(EffEmitterDef_t, flags) == 0x4C);
REX_STATIC_ASSERT_SIZE(EffEmitterDef_t, 0x230);

struct EffCurve_t {
  /* 0x00 */ be_u32 count;
  /* 0x04 */ rex::kernel::be_ptr<be_f32> keys;

  // The curve at t, linear between keys. False when the curve has no usable
  // keys, and out is zero when t falls outside every segment.
  bool Eval(float t, float &out) const;
};
REX_STATIC_ASSERT_SIZE(EffCurve_t, 0x08);

struct EffEffect_t {
  /* 0x00 */ u8 unk_0x00[0x04];
  /* 0x04 */ be_u32 emitterDefs;
  /* 0x08 */ u8 unk_0x08[0x1C - 0x08];
  /* 0x1C */ rex::kernel::be_ptr<be_u32> curveMasks;
  /* 0x20 */ rex::kernel::be_ptr<EffCurve_t> curves;
};
static_assert(offsetof(EffEffect_t, emitterDefs) == 0x04);
static_assert(offsetof(EffEffect_t, curveMasks) == 0x1C);
static_assert(offsetof(EffEffect_t, curves) == 0x20);

struct EffEmitter_t {
  /* 0x000 */ u8 unk_0x000[0x04];
  /* 0x004 */ rex::kernel::be_ptr<EffEmitter_t> next;
  /* 0x008 */ u8 unk_0x008[0xB0 - 0x08];
  /* 0x0B0 */ be_f32 worldPos[3];
  /* 0x0BC */ u8 unk_0x0BC[0xD0 - 0xBC];
  /* 0x0D0 */ rex::kernel::be_ptr<EffEffect_t> effect;
  /* 0x0D4 */ rex::kernel::be_ptr<EffEmitterDef_t> def;
  /* 0x0D8 */ u8 unk_0x0D8[0xDC - 0xD8];
  /* 0x0DC */ rex::kernel::be_ptr<EffParticle_t> particles;

  // The U and V curves of the emitter's definition, or null when the effect
  // animates no UV for it.
  const EffCurve_t *UVCurves() const;
};
static_assert(offsetof(EffEmitter_t, next) == 0x04);
static_assert(offsetof(EffEmitter_t, worldPos) == 0xB0);
static_assert(offsetof(EffEmitter_t, effect) == 0xD0);
static_assert(offsetof(EffEmitter_t, def) == 0xD4);
static_assert(offsetof(EffEmitter_t, particles) == 0xDC);
REX_STATIC_ASSERT_SIZE(EffEmitter_t, 0xE0);

// One point of a trail ring.
struct EffTrailPoint_t {
  /* 0x00 */ be_f32 v[4];
};
REX_STATIC_ASSERT_SIZE(EffTrailPoint_t, 0x10);

struct EffParticlePose {
  float age;
  float size[3];
  float color[4];
  float uv[2];
  float drawPos[3];
  float drawSize[3];
  float drawMatrix[16];

  void Shift(const float delta[3]) {
    for (int k = 0; k < 3; ++k) {
      drawPos[k] -= delta[k];
      drawMatrix[12 + k] -= delta[k];
    }
  }
};

struct EffParticle_t {
  /* 0x000 */ u8 unk_0x000[0x04];
  /* 0x004 */ rex::kernel::be_ptr<EffParticle_t> next;
  /* 0x008 */ u8 unk_0x008[0x10 - 0x08];
  /* 0x010 */ be_f32 life;
  /* 0x014 */ be_f32 age;
  /* 0x018 */ u8 unk_0x018[0x80 - 0x18];
  /* 0x080 */ be_f32 anchor[3];
  /* 0x08C */ u8 unk_0x08C[0xBC - 0x8C];
  /* 0x0BC */ be_f32 size[3];
  /* 0x0C8 */ be_f32 color[4];
  /* 0x0D8 */ u8 unk_0x0D8[0xE8 - 0xD8];
  /* 0x0E8 */ be_f32 uv[2];
  /* 0x0F0 */ u8 unk_0x0F0[0x170 - 0xF0];
  /* 0x170 */ be_u32 flags;
  /* 0x174 */ be_f32 trailHead[4];
  /* 0x184 */ be_f32 drawPos[3];
  /* 0x190 */ be_f32 drawSize[3];
  /* 0x19C */ be_f32 drawMatrix[16];
  /* 0x1DC */ be_u32 ring;
  /* 0x1E0 */ be_u32 ringCount;
  /* 0x1E4 */ be_u32 ringHead;
  /* 0x1E8 */ be_u32 ringSize;

  EffParticlePose Pose() const;
  // A trail emitter keeps its own size.z, so the pose leaves it alone.
  void SetPose(u32 emitterFlags, const EffParticlePose &pose);

  // The trail ring in age order, four floats a point. False and empty when
  // the particle has no trail or a point does not resolve.
  bool ReadTrail(u32 emitterFlags, std::vector<float> &out) const;
  void SetTrail(u32 emitterFlags, const std::vector<float> &points);
};
static_assert(offsetof(EffParticle_t, next) == 0x04);
static_assert(offsetof(EffParticle_t, life) == 0x10);
static_assert(offsetof(EffParticle_t, age) == 0x14);
static_assert(offsetof(EffParticle_t, anchor) == 0x80);
static_assert(offsetof(EffParticle_t, size) == 0xBC);
static_assert(offsetof(EffParticle_t, color) == 0xC8);
static_assert(offsetof(EffParticle_t, uv) == 0xE8);
static_assert(offsetof(EffParticle_t, flags) == 0x170);
static_assert(offsetof(EffParticle_t, trailHead) == 0x174);
static_assert(offsetof(EffParticle_t, drawPos) == 0x184);
static_assert(offsetof(EffParticle_t, drawSize) == 0x190);
static_assert(offsetof(EffParticle_t, drawMatrix) == 0x19C);
static_assert(offsetof(EffParticle_t, ring) == 0x1DC);
static_assert(offsetof(EffParticle_t, ringCount) == 0x1E0);
static_assert(offsetof(EffParticle_t, ringHead) == 0x1E4);
static_assert(offsetof(EffParticle_t, ringSize) == 0x1E8);
REX_STATIC_ASSERT_SIZE(EffParticle_t, 0x1EC);

// The engine snapshots each particle once per tick, and the methods below
// serve every frame between at the frame's alpha. Main thread only.
struct EffSystem_t {
  /* 0x00 */ u8 unk_0x00[0x0C];
  /* 0x0C */ rex::kernel::be_ptr<EffEmitter_t> emitters;

  // Writes back the tick pose over a blended one before the engine steps.
  void RestoreParticles();
  void CaptureParticles();
  void BlendParticles();
};
static_assert(offsetof(EffSystem_t, emitters) == 0x0C);
REX_STATIC_ASSERT_SIZE(EffSystem_t, 0x10);

struct ParticleVertex_t {
  /* 0x00 */ be_f32 position[3];
  /* 0x0C */ be_f32 uv[2];
  /* 0x14 */ be_u32 color;
};
REX_STATIC_ASSERT_SIZE(ParticleVertex_t, 0x18);

enum ParticleDrawFlag : u32 {
  kParticleDepthWriteOff = 0x8,
  kParticleFog = 0x10,
  kParticleDepthTestOff = 0x80,
  kParticleBlendMask = 0xFF00,
  // Drawn after the others, from a copy of the scene.
  kParticleDistortionMask = 0xC0000,
};

// One triangle strip bdParticleQueueVertices queued. Visual__DrawSortedQueues
// lists the records by depth in 1024 buckets and draws the last bucket first.
struct ParticleDrawRecord_t {
  /* 0x00 */ be_f32 depth;
  /* 0x04 */ rex::kernel::be_ptr<ParticleDrawRecord_t> next;
  /* 0x08 */ be_u32 texture;
  /* 0x0C */ be_u32 vertices;
  /* 0x10 */ be_f32 tint[4];
  /* 0x20 */ be_u32 vertexCount;
  /* 0x24 */ be_u32 flags;
  /* 0x28 */ be_f32 center[3];

  bool SameDrawState(const ParticleDrawRecord_t &other) const;
};
static_assert(offsetof(ParticleDrawRecord_t, next) == 0x04);
static_assert(offsetof(ParticleDrawRecord_t, texture) == 0x08);
static_assert(offsetof(ParticleDrawRecord_t, vertices) == 0x0C);
static_assert(offsetof(ParticleDrawRecord_t, tint) == 0x10);
static_assert(offsetof(ParticleDrawRecord_t, vertexCount) == 0x20);
static_assert(offsetof(ParticleDrawRecord_t, flags) == 0x24);
static_assert(offsetof(ParticleDrawRecord_t, center) == 0x28);
REX_STATIC_ASSERT_SIZE(ParticleDrawRecord_t, 0x34);

// The row vector to clip space matrix of the particle vertex shaders.
class ParticleClip {
public:
  explicit ParticleClip(u32 device);

  // Every vertex lies outside the same side of the view.
  bool Rejects(const ParticleDrawRecord_t &record) const;

private:
  // One shader register for each clip coordinate.
  f32 rows_[4][4];
  bool valid_;
};

// Consecutive particle records that need the same draw state, joined into one
// strip. Records outside the view are passed over. Render thread only.
class ParticleDrawRun {
public:
  // Starts at a record and takes the ones the engine would draw after it.
  // bucketOffset is the byte offset of the record's depth bucket.
  ParticleDrawRun(u32 record, u32 bucketOffset);

  // Uses the draw state the engine set for the first record. Draws nothing when
  // that record is outside the view.
  void Draw() const;

  u32 LastRecord() const { return lastRecord_; }
  u32 LastBucketOffset() const { return lastBucketOffset_; }

private:
  bool Add(const ParticleDrawRecord_t &record);
  void AppendVertices(const ParticleDrawRecord_t &record) const;

  u32 lastRecord_;
  u32 lastBucketOffset_;
  u32 vertexCount_ = 0;
  // The largest value of each channel in the run.
  f32 tint_[4]{};
  bool sameTint_ = true;
};

// Visual::Eff::Manager.
struct VisualEffManager_t {
  /* 0x0000 */ u8 unk_0x0000[0x14];
  /* 0x0014 */ EffSystem_t system;
  /* 0x0024 */ u8 unk_0x0024[0xD060 - 0x24];
};
static_assert(offsetof(VisualEffManager_t, system) == 0x14);
REX_STATIC_ASSERT_SIZE(VisualEffManager_t, 0xD060);

class EffSystem {
public:
  // The particle and emitter histories, defined in eff_system.cpp.
  struct HostState;

  // Before the title launches.
  static void AttachTitle();

  // After the title unloaded. Clears every history without touching game
  // memory.
  static void DetachTitle();
};

} // namespace bd::engine
