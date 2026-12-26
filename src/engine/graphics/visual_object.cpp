/**
 * @file    engine/graphics/visual_object.cpp
 * @brief   Bone palette and color interpolation, the rotation key sampler and
 *          the animation holds of event scenes.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "engine/graphics/visual_object.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <map>
#include <optional>
#include <unordered_map>
#include <vector>

#include <rex/kernel/memory_view.h>
#include <rex/memory/mapped_ptr.h>
#include <rex/platform/perf.h>
#include <rex/ppc/context.h>
#include <rex/ppc/hook.h>
#include <rex/ppc/midasm.h>
#include <rex/types.h>

#include "core/mem.h"
#include "engine/graphics/frame_clock.h"
#include "engine/graphics/interp_track.h"
#include "engine/graphics/tick_step.h"
#include "engine/iss/iss_event.h"
#include "gpu/gpu.h"

namespace bd::engine {

namespace addr {
REX_GUEST_GLOBAL(be_f32, kSceneSpeedMul, 0x82DDA880);
REX_GUEST_GLOBAL(be_u32, kParticleModelPool, 0x82DC9BB0);
REX_GUEST_GLOBAL(be_u32, kParticleModelPoolCount, 0x82DC9BB8);
} // namespace addr

namespace {

constexpr u32 kMaxBoneMatrices = 1024;
// sizeof(mcl::effect_object), the particle model pool's element.
constexpr u32 kEffectObjectSize = 0x13BC;
constexpr double kBoneCopyFresh = kTickSeconds * 1.5;
constexpr double kBoneArrayLinger = 2.0;
constexpr u32 kScreenUVScaleReg = 50;

std::atomic<u32> g_stageEpoch{0};

// A fade moves the alpha by up to a third a tick and a color by up to 0.5.
// Anything faster is a flash or a reset, and shows at once.
constexpr f32 kFadeAlphaCut = 0.35f;
constexpr f32 kFadeColorCut = 0.55f;
// The red PlyTask__Draw gives a party member that takes damage. The next hit
// can come before the color has recovered, and still flashes at once.
constexpr f32 kDamageFlash[3] = {1.0f, 0.2f, 0.2f};

struct BoneBlend {
  bool snap = false;
  MatrixBlend matrix;

  // A bone whose origin moved further than a cut is not blended.
  static bool Snaps(const float *cur, const float *prv) {
    return !(DistSq(cur + 12, prv + 12) <= kCutDistance * kCutDistance);
  }
};

struct BoneArray {
  std::vector<float> prevPose;
  std::vector<float> tickTarget;
  // Raw big-endian words, so the per-acquire check is one memcmp.
  std::vector<u32> lastLive;
  std::vector<BoneBlend> blends;
  bool blendsStale = true;
  // The camera pass that last found the live bones unchanged.
  u64 verifiedPass = 0;
  u64 blendTick = ~0ull;
  u32 count = 0;
  u32 currEA = 0;
  double copyTime = 0.0;
  double blendTime = -1.0;
  u32 blended = 0;
  u32 scratch = 0;
  u32 scratchCount = 0;
  // The task whose tracked draw last submitted the object, or zero.
  u32 drawer = 0;

  // Takes live as the pose of this tick, the first time in the tick.
  void Roll(const be_f32 *live);

  // The blended palette for this frame, or zero to serve the live one.
  u32 Serve(double now);
};

thread_local bool t_inCameraRender = false;
thread_local bool t_boneWriter = false;
thread_local u64 t_cameraPass = 0;

} // namespace

struct VisualObject::HostState {
  std::unordered_map<u32, BoneArray> boneArrays;
  std::map<u32, u32> boneRanges;
  // The range or the gap between ranges the last lookup fell in.
  u32 lookupBegin = 0;
  u32 lookupEnd = 0;
  bool lookupOwned = false;
  // A pass id unique across threads, renewed when a nested bdCameraRender
  // returns, since the nested pass may have written bones.
  std::atomic<u64> cameraPassSeq{0};

  u64 NextCameraPass() {
    return cameraPassSeq.fetch_add(1, std::memory_order_relaxed) + 1;
  }

  void Unmap(u32 &slot) {
    if (slot) {
      boneRanges.erase(slot);
      lookupEnd = 0;
    }
    slot = 0;
  }

  void Map(u32 &slot, u32 start, u32 count) {
    if (slot != start)
      Unmap(slot);
    slot = start;
    if (start) {
      boneRanges[start] = start + count * 64u;
      lookupEnd = 0;
    }
  }

  bool OwnsBone(u32 va) {
    if (va >= lookupBegin && va < lookupEnd)
      return lookupOwned;
    const auto next = boneRanges.upper_bound(va);
    lookupBegin = 0;
    lookupEnd = next == boneRanges.end() ? ~0u : next->first;
    lookupOwned = false;
    if (next != boneRanges.begin()) {
      const auto &[start, end] = *std::prev(next);
      lookupOwned = va < end;
      lookupBegin = lookupOwned ? start : end;
      if (lookupOwned)
        lookupEnd = std::min(lookupEnd, end);
    }
    return lookupOwned;
  }
};

namespace {

std::optional<VisualObject::HostState> g_host;

// The color, the alpha and the blend mode of each object submitted this tick,
// by its address.
TickSteps<5> g_colors;

// The texture offsets of those objects, by the address of each U and V pair.
// The next update rewrites them while the render thread still draws this tick,
// so the draw takes them from here at any frame rate.
TickSteps<2> g_textureOffsets;

// Texture coordinates repeat after 1, so an offset that wraps goes the short
// way round.
void SampleOffset(u32 address, f32 u, f32 v, bool wraps) {
  auto &step = g_textureOffsets.At(address);
  if (!step.Sample({u, v}) || !wraps)
    return;
  for (size_t i = 0; i < step.from.size(); ++i)
    step.from[i] += std::round(step.to[i] - step.from[i]);
}

// The task being drawn, if its draw is tracked. The render thread waits then.
u32 g_drawer = 0;

void BoneArray::Roll(const be_f32 *live) {
  const u64 tick = TickCount();
  const size_t floats = size_t(count) * 16;
  const bool first = tickTarget.size() != floats;
  if (!first && blendTick == tick)
    return;
  if (first)
    tickTarget.resize(floats);
  else
    prevPose = tickTarget;
  ReadFloats(live, tickTarget.data(), int(floats));
  if (first)
    prevPose = tickTarget;
  blendTick = tick;
  blendsStale = true;
}

u32 BoneArray::Serve(double now) {
  if (now - copyTime > kBoneCopyFresh)
    return 0;
  if (blendTime == now) {
    if (!blended)
      return 0;
    if (FrameInterp::Get().CutThisTick()) {
      blended = 0;
      prevPose = tickTarget;
      blendsStale = true;
      return 0;
    }
    // A pass draws an object's nodes back to back, so one check per pass
    // catches a writer between passes.
    if (t_cameraPass != 0 && verifiedPass == t_cameraPass)
      return blended;
    auto *live = mem::try_at<const u32>(currEA);
    if (live && lastLive.size() == size_t(count) * 16 &&
        std::memcmp(live, lastLive.data(), lastLive.size() * sizeof(u32)) != 0)
      return 0;
    verifiedPass = t_cameraPass;
    return blended;
  }
  blendTime = now;
  blended = 0;
  const int floats = int(count) * 16;
  auto *cur = mem::try_at<be_f32>(currEA);
  if (!cur)
    return 0;
  if (scratch != 0 && scratchCount < count) {
    gpu::HostHeap::Get().FreeGuest(scratch);
    g_host->Unmap(scratch);
  }
  if (scratch == 0) {
    g_host->Map(scratch, gpu::HostHeap::Get().AllocGuest(u32(floats) * 4, 16),
                count);
    scratchCount = count;
  }
  if (scratch == 0)
    return 0;
  auto *dst = mem::at<be_f32>(scratch);
  Roll(cur);
  const auto *raw = reinterpret_cast<const u32 *>(cur);
  lastLive.assign(raw, raw + floats);
  if (FrameInterp::Get().CutThisTick()) {
    prevPose = tickTarget;
    blendsStale = true;
    return 0;
  }
  if (blendsStale || blends.size() != count) {
    blends.resize(count);
    for (u32 b = 0; b < count; ++b) {
      const float *prvM = &prevPose[size_t(b) * 16];
      const float *tgtM = &tickTarget[size_t(b) * 16];
      BoneBlend &blend = blends[b];
      blend.snap = BoneBlend::Snaps(tgtM, prvM);
      blend.matrix = blend.snap ? MatrixBlend{} : MatrixBlend::Prepare(prvM, tgtM);
    }
    blendsStale = false;
  }
  const float a = Alpha();
  float outM[16];
  for (int i = 0; i < floats; i += 16) {
    const float *prvM = &prevPose[size_t(i)];
    const float *tgtM = &tickTarget[size_t(i)];
    const BoneBlend &blend = blends[size_t(i / 16)];
    if (blend.snap)
      std::copy_n(tgtM, 16, outM);
    else
      blend.matrix.Apply(prvM, tgtM, a, outM);
    WriteFloats(dst + i, outM, 16);
  }
  blended = scratch;
  verifiedPass = t_cameraPass;
  return scratch;
}

constexpr i32 kHalfTurn = 32768;
constexpr i32 kFullTurn = 65536;
constexpr f32 kTurnUnitToRadians = 0.000095873802f;

// One key of a rotation track as the clip stores it, in turn units.
struct AnimRotKey_t {
  /* 0x00 */ be_i16 t;
  /* 0x02 */ be_i16 x;
  /* 0x04 */ be_i16 y;
  /* 0x06 */ be_i16 z;
};
static_assert(offsetof(AnimRotKey_t, z) == 0x06);
REX_STATIC_ASSERT_SIZE(AnimRotKey_t, 0x08);

struct RotKey {
  i32 t = 0;
  i32 x = 0;
  i32 y = 0;
  i32 z = 0;

  static RotKey At(const AnimRotKey_t *keys, i32 index) {
    const AnimRotKey_t &k = keys[index];
    return {i32(i16(k.t)), i32(i16(k.x)), i32(i16(k.y)), i32(i16(k.z))};
  }

  static i32 WrapTurn(i32 v) { return i32(i16(v)); }

  static i32 ShortestArc(i32 from, i32 to) {
    i32 d = to - from;
    if (d < -kHalfTurn)
      d += kFullTurn;
    else if (d > kHalfTurn)
      d -= kFullTurn;
    return d;
  }

  // The same orientation as the other Euler representation.
  RotKey Mirrored() const {
    return {t, WrapTurn(x + kHalfTurn), WrapTurn(kHalfTurn - y),
            WrapTurn(z + kHalfTurn)};
  }

  i32 ArcDistance(const RotKey &b) const {
    return std::abs(ShortestArc(x, b.x)) + std::abs(ShortestArc(y, b.y)) +
           std::abs(ShortestArc(z, b.z));
  }
};

void StoreEuler(be_f32 *out, f32 x, f32 y, f32 z) {
  out[0] = x * kTurnUnitToRadians;
  out[1] = y * kTurnUnitToRadians;
  out[2] = z * kTurnUnitToRadians;
}

} // namespace

bool DoubleBuffer_t::Resolves(u32 bytes) const {
  for (const DoubleBufferSlot_t &slot : slots) {
    const u32 ptr = slot.buffer;
    if (!ptr)
      return false;
    const u32 buf = mem::try_load<u32>(ptr);
    if (!mem::try_at<be_f32>(buf) || !mem::readable(buf, bytes))
      return false;
  }
  return true;
}

VisualObject VisualObject::FromBoneHolder(u32 holder) {
  return VisualObject(holder - offsetof(VisualObject_t, boneStack));
}

u32 VisualObject::BoneCount() const {
  const auto *self = Self<const VisualObject_t>();
  return self ? u32(self->boneCount) : 0;
}

u32 VisualObject::BoneHolder() const {
  return address_ + offsetof(VisualObject_t, boneStack);
}

bool VisualObject::InParticleModelPool() const {
  const u32 base = mem::global_load_fast(addr::kParticleModelPool);
  const u32 count = mem::global_load_fast(addr::kParticleModelPoolCount);
  return base != 0 && address_ - base < count * kEffectObjectSize;
}

namespace {

void SampleColor(u32 address, const VisualObject_t &self) {
  if (!InterpolationActive())
    return;
  const TickStep<5>::Values live = {self.diffuse[0], self.diffuse[1],
                                    self.diffuse[2], self.alpha,
                                    static_cast<f32>(u32(self.alphaBlend))};
  auto &step = g_colors.At(address);
  if (!step.Sample(live))
    return;
  // The alpha means something else in another blend mode.
  bool jump = live[4] != step.from[4] ||
              std::equal(std::begin(kDamageFlash), std::end(kDamageFlash),
                         live.begin());
  for (size_t i = 0; i < 4; ++i)
    jump = jump || std::fabs(live[i] - step.from[i]) >
                       (i < 3 ? kFadeColorCut : kFadeAlphaCut);
  if (jump)
    step.Snap();
}

std::optional<VisualObject::Color> FindShownColor(u32 address) {
  const auto *step = g_colors.Find(address);
  if (!step || !step->Current())
    return std::nullopt;
  const auto shown = FrameInterp::Get().CutThisTick() ? step->to : step->Now();
  return VisualObject::Color{shown[0], shown[1], shown[2], shown[3]};
}

// The render thread needs the color of one object several times in a row.
struct LastShown {
  u64 frame = ~0ull;
  u32 address = 0;
  std::optional<VisualObject::Color> color;
};
LastShown g_lastShown;

void SampleTextureOffsets(u32 address, const VisualObject_t &self) {
  // A particle model takes another scroll for each particle.
  if (self.uvScrollAll && !VisualObject(address).InParticleModelPool())
    SampleOffset(address + offsetof(VisualObject_t, uvScrollOffset),
                 self.uvScrollOffset[0], self.uvScrollOffset[1], true);
  if (!self.uvAnim)
    return;
  for (i32 i = 0; i < self.uvAnimCount; ++i) {
    const u32 entry = self.uvAnim + u32(i) * sizeof(VisualUVAnimEntry_t);
    const auto *anim = mem::try_at<const VisualUVAnimEntry_t>(entry);
    if (!anim)
      return;
    // Only offsets that follow an angle are known to wrap. Others, such as a
    // gaze, may really jump.
    if (anim->scrollEnable)
      SampleOffset(entry + offsetof(VisualUVAnimEntry_t, offsetU),
                   anim->offsetU, anim->offsetV, anim->uvconRot != 0);
  }
}

} // namespace

void VisualObject::Sample() const {
  const auto *self = Self<const VisualObject_t>();
  if (!self)
    return;
  SampleColor(address_, *self);
  SampleTextureOffsets(address_, *self);
}

std::optional<VisualObject::Color> VisualObject::ShownColor() const {
  if (!IsRenderThread())
    return FindShownColor(address_);
  LastShown &last = g_lastShown;
  if (last.frame != RenderFrame() || last.address != address_)
    last = {RenderFrame(), address_, FindShownColor(address_)};
  return last.color;
}

bool VisualObject::ServeTextureOffset(u32 address, u32 axis, f64 &offset) {
  const auto *step = g_textureOffsets.Find(address);
  if (!step || step->tick != TickCount())
    return false;
  offset = InterpolationActive() ? step->Now()[axis] : step->to[axis];
  return true;
}

void VisualObject::RegisterBones() {
  if (!InterpolationActive() || address_ == 0)
    return;
  const u32 count = BoneCount();
  if (count == 0 || count > kMaxBoneMatrices)
    return;
  const auto *buffer = mem::try_at<const DoubleBuffer_t>(BoneHolder());
  if (!buffer || !buffer->Resolves(count * 64u))
    return;
  FrameInterp::Lock lock;
  BoneArray &e = g_host->boneArrays[BoneHolder()];
  e.count = count;
  g_host->Map(e.currEA, e.currEA, count);
  e.copyTime = FrameTime();
  if (g_drawer)
    e.drawer = g_drawer;
}

void VisualObject::SetDrawer(u32 task) { g_drawer = task; }

void VisualObject::KeepPoses(u32 task) {
  FrameInterp::Lock lock;
  for (auto &[holder, e] : g_host->boneArrays) {
    if (e.drawer != task)
      continue;
    const auto *buffer = mem::try_at<const DoubleBuffer_t>(holder);
    if (!buffer || !buffer->Resolves(e.count * 64u))
      continue;
    e.Roll(mem::at<be_f32>(mem::try_load<u32>(buffer->slots[0].buffer)));
  }
}

bool VisualObject::OwnsBoneAddress(const FrameInterp::Lock &, u32 va) {
  return g_host->OwnsBone(va);
}

void VisualObject::PruneBones(const FrameInterp::Lock &) {
  REX_PROFILE_PLOT("bone arrays", g_host->boneArrays.size());
  const double now = FrameTime();
  for (auto it = g_host->boneArrays.begin(); it != g_host->boneArrays.end();) {
    if (now - it->second.copyTime > kBoneArrayLinger) {
      if (it->second.scratch)
        gpu::HostHeap::Get().FreeGuest(it->second.scratch);
      g_host->Unmap(it->second.scratch);
      g_host->Unmap(it->second.currEA);
      it = g_host->boneArrays.erase(it);
    } else {
      ++it;
    }
  }
}

u32 VisualObject::StageEpoch() {
  return g_stageEpoch.load(std::memory_order_relaxed);
}

void VisualObject::AdvanceStageEpoch() {
  g_stageEpoch.fetch_add(1, std::memory_order_relaxed);
}

void VisualObject::AttachTitle() {
  FrameInterp::Lock lock;
  g_host.emplace();
}

void VisualObject::DetachTitle() {
  AdvanceStageEpoch();
  FrameInterp::Lock lock;
  g_host.reset();
}

} // namespace bd::engine

REX_DETOUR(bdVisualObjectSetAnimation, void,
           (rex::memory::MappedPtr<bd::engine::VisualObject_t> visualObject,
            u32 slot, u32 clip, f32 blend, u32 arg4, u32 arg5)) {
  bd::engine::VisualObject_t *anim =
      slot == 0 ? visualObject.GetHostPtr() : nullptr;
  const f32 before = anim ? f32(anim->animCursor) : 0.0f;
  const u32 clipBefore = anim ? anim->anim.GetAddress() : 0;
  original(visualObject, slot, clip, blend, arg4, arg5);
  if (anim && f32(anim->animCursor) == 0.0f &&
      (before != 0.0f || anim->anim.GetAddress() != clipBefore))
    bd::engine::IssEvent::MarkClipRestarted(visualObject.GetGuestAddress());
}

REX_DETOUR(bdAnimationUpdate, void,
           (bd::engine::VisualObject_t * visualObject, i32 mode, u32 slot)) {
  bd::engine::VisualObject_t *vo =
      bd::engine::IssEvent::WindowClosing() ? visualObject : nullptr;
  bool hold = false;
  f32 length = 0.0f;
  if (vo && i32(vo->animLoop) != 0) {
    auto *animSlot = vo->anim.GetHost();
    auto *clip = animSlot ? animSlot->clip.GetHost() : nullptr;
    if (clip) {
      length = f32(u16(clip->length));
      const f32 cursor = vo->animCursor;
      const f32 step = f32(vo->animCursorRate) *
                       bd::mem::global_load_fast(bd::engine::addr::kSceneSpeedMul);
      hold = length > 0.0f && cursor <= length && cursor + step > length;
    }
  }
  f32 cursorRate = 0.0f;
  if (hold) {
    cursorRate = vo->animCursorRate;
    vo->animCursor = length;
    vo->animCursorRate = 0.0f;
  }
  original(visualObject, mode, slot);
  if (hold)
    vo->animCursorRate = cursorRate;
}

REX_IMPORT(__imp__bdAnimRotationKeysSample, SampleRotationKeys,
           void(u32, u32, f32, i32));
void bdAnimRotationKeysSample_hook(u32 outEA, u32 keysEA, f32 time, i32 last) {
  using bd::engine::RotKey;
  if (keysEA == 0 || last < 0 || !bd::mem::try_at<be_i16>(keysEA)) {
    SampleRotationKeys(outEA, keysEA, time, last);
    return;
  }
  const auto *keys = bd::mem::at<const bd::engine::AnimRotKey_t>(keysEA);
  auto *out = bd::mem::at<be_f32>(outEA);
  const i32 whole = i32(time);
  i32 lo = 0;
  i32 hi = last;
  i32 mid = 0;
  while (lo <= hi) {
    mid = (lo + hi) >> 1;
    const i32 t = RotKey::At(keys, mid).t;
    if (t == whole)
      break;
    if (t <= whole)
      lo = mid + 1;
    else
      hi = mid - 1;
  }
  RotKey k = RotKey::At(keys, mid);
  if (f32(k.t) < time && mid != last)
    k = RotKey::At(keys, ++mid);
  if (f32(k.t) <= time || mid == 0) {
    bd::engine::StoreEuler(out, f32(k.x), f32(k.y), f32(k.z));
    return;
  }
  RotKey p = RotKey::At(keys, mid - 1);
  const RotKey mirrored = p.Mirrored();
  if (mirrored.ArcDistance(k) < p.ArcDistance(k))
    p = mirrored;
  const f32 span = f32(k.t) - f32(p.t);
  const f32 w = span != 0.0f ? (time - f32(p.t)) / span : 0.0f;
  bd::engine::StoreEuler(out, f32(p.x) + f32(RotKey::ShortestArc(p.x, k.x)) * w,
                         f32(p.y) + f32(RotKey::ShortestArc(p.y, k.y)) * w,
                         f32(p.z) + f32(RotKey::ShortestArc(p.z, k.z)) * w);
}
REX_HOOK(bdAnimRotationKeysSample, bdAnimRotationKeysSample_hook);

REX_IMPORT(__imp__bdDoubleBufferAcquire, AcquireDoubleBuffer, u32(u32));
REX_DETOUR(bdVisualObjectCopyShadowBones, void, (u32 visualObject)) {
  const bd::engine::VisualObject vo(visualObject);
  original(visualObject);
  if (!bd::engine::InterpolationActive() || !visualObject)
    return;
  const u32 count = vo.BoneCount();
  if (count == 0 || count > bd::engine::kMaxBoneMatrices)
    return;
  const u32 currEA = AcquireDoubleBuffer(vo.BoneHolder());
  if (!bd::mem::try_at<be_f32>(currEA))
    return;
  bd::engine::FrameInterp::Lock lock;
  bd::engine::BoneArray &e = bd::engine::g_host->boneArrays[vo.BoneHolder()];
  e.count = count;
  bd::engine::g_host->Map(e.currEA, currEA, count);
  e.copyTime = bd::engine::FrameTime();
}

REX_DETOUR(bdCameraRender, void, (u32 visualObject)) {
  const bool outer = !bd::engine::t_inCameraRender;
  bd::engine::t_inCameraRender = true;
  bd::engine::t_cameraPass = bd::engine::g_host->NextCameraPass();
  bd::engine::VisualObject(visualObject).RegisterBones();
  original(visualObject);
  if (outer)
    bd::engine::t_inCameraRender = false;
  bd::engine::t_cameraPass =
      outer ? 0 : bd::engine::g_host->NextCameraPass();
}

// The hips acquires ahead of bdCameraRender share one palette check. A pass
// that was open on entry is renewed on exit, as after a nested bdCameraRender.
REX_DETOUR(CharaVO__vf01, void, (u32 visualObject)) {
  const u64 entered = bd::engine::t_cameraPass;
  bd::engine::t_cameraPass = bd::engine::g_host->NextCameraPass();
  original(visualObject);
  bd::engine::t_cameraPass =
      entered ? bd::engine::g_host->NextCameraPass() : 0;
}

REX_DETOUR(bdVisualObjectInitBones, void, (u32 visualObject)) {
  bd::engine::t_boneWriter = true;
  original(visualObject);
  bd::engine::t_boneWriter = false;
}

REX_DETOUR(bdDoubleBufferAcquire, u32, (u32 holder)) {
  const u32 result = original(holder);
  if (!bd::engine::InterpolationActive())
    return result;
  bd::engine::FrameInterp::Lock lock;
  auto &arrays = bd::engine::g_host->boneArrays;
  auto it = arrays.find(holder);
  if (it == arrays.end())
    return result;
  bd::engine::BoneArray &e = it->second;
  if (e.currEA != result)
    bd::engine::g_host->Map(e.currEA, result, e.count);
  if (bd::engine::t_boneWriter ||
      (!bd::engine::t_inCameraRender && !bd::engine::IsRenderThread()) ||
      bd::engine::VisualObject::FromBoneHolder(holder).InParticleModelPool())
    return result;
  if (const u32 served = e.Serve(bd::engine::FrameTime()))
    return served;
  return result;
}

// The NDC->UV half-scale is always 0.5, but the game derives it as
// sceneRT.dim/1280x720*0.5, so every resolution setting leaks into screen-space
// FX. Pixel stage only: Toon/Fur/caustics/cloud author VS reg50 as their own
// per-object data. The hook runs right before the writer ORs its group into
// m_Mask[1], so the pin rides the same upload.
REX_MIDASM_HOOK(bdCameraRefractionUvScaleHook, (bd::gpu::D3DDevice *dev)) {
  if (!dev)
    return;
  be_f32 *ps = dev->psFloatConstants[bd::engine::kScreenUVScaleReg];
  ps[0] = 0.5f;
  ps[1] = 0.5f;
}
REX_MIDASM_AT(bdCameraRefractionUvScaleHook, kbdCameraRefractionUvScaleHook_1,
              before, r11);
REX_MIDASM_AT(bdCameraRefractionUvScaleHook, kbdCameraRefractionUvScaleHook_2,
              before, r11);

// The object is in the render list of a view, and its color, alpha and texture
// offsets are the ones the game wants drawn. Camp__Warp__MainTask__Update
// submits the party leader while the render thread still draws. It keeps its
// live values.
REX_MIDASM_HOOK(bdModelColorSampleHook, (u32 visualObject)) {
  if (bd::engine::InTickUpdate())
    return;
  bd::engine::VisualObject vo(visualObject);
  vo.Sample();
  if (bd::engine::g_drawer)
    vo.RegisterBones();
}
REX_MIDASM_AT(bdModelColorSampleHook, kbdModelColorSampleHook, before, r30);

// bdSceneTreeDraw has just copied the color and alpha it draws with. The two
// optional models carry a color of their own, which bdCameraRender swaps in.
REX_MIDASM_HOOK(bdModelColorDrawHook, (u32 visualObject, u32 model)) {
  auto *self = bd::mem::at<bd::engine::VisualObject_t>(visualObject);
  if (model == self->optModels[0] || model == self->optModels[1])
    return;
  const auto color = bd::engine::VisualObject(visualObject).ShownColor();
  if (!color)
    return;
  for (size_t i = 0; i < std::size(self->drawColor); ++i)
    self->drawColor[i] = (*color)[i];
}
REX_MIDASM_AT(bdModelColorDrawHook, kbdModelColorDrawHook, before, r31, r30);

// The other reads of the alpha: the alpha test of the depth pre-pass, whether
// there is a pre-pass, and whether the model is drawn at all.
REX_MIDASM_HOOK(bdModelAlphaHook, (PPCRegister &alpha, u32 visualObject)) {
  if (const auto color = bd::engine::VisualObject(visualObject).ShownColor())
    alpha.f64 = (*color)[3];
}
REX_MIDASM_AT(bdModelAlphaHook, kbdModelAlphaHook_1, after, f13, r31);
REX_MIDASM_AT(bdModelAlphaHook, kbdModelAlphaHook_2, after, f0, r31);
REX_MIDASM_AT(bdModelAlphaHook, kbdModelAlphaHook_3, after, f0, r31);
REX_MIDASM_AT(bdModelAlphaHook, kbdModelAlphaHook_4, after, f0, r31);
