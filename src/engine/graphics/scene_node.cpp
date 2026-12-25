/**
 * @file    engine/graphics/scene_node.cpp
 * @brief   World matrix interpolation for scene nodes and draw records.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "engine/graphics/scene_node.h"

#include <cmath>
#include <cstddef>
#include <optional>
#include <unordered_map>
#include <vector>

#include <rex/kernel/memory_view.h>
#include <rex/platform/perf.h>
#include <rex/ppc/context.h>
#include <rex/ppc/hook.h>
#include <rex/ppc/midasm.h>
#include <rex/types.h>

#include "core/mem.h"
#include "engine/graphics/camera_view.h"
#include "engine/graphics/frame_clock.h"
#include "engine/graphics/interp_track.h"
#include "engine/graphics/visual_object.h"

namespace bd::engine {

namespace addr {
REX_GUEST_GLOBAL(be_u32, kCameraRenderVO, 0x82DBA92C);
} // namespace addr

namespace {

constexpr int kWorldFloats = 16;
constexpr u32 kRecMatrix = offsetof(DrawRecord_t, worldMatrix);

enum class Snapshot { Missing, Ready, Rolled, First, Shared };

struct FloatSnapshot {
  std::vector<float> prev;
  std::vector<float> curr;
  StepGauge gauge;
  float spacing = 0.0f;
  double lastChange = 0.0;
  RewriteTick rewrite;
  u64 lastSeen = 0;
  bool valid = false;
  bool cut = false;
  bool subTick = false;
  bool subTickWriter = false;
  u16 streak = 0;

  Snapshot Advance(const be_f32 *src, int floats) {
    if (curr.size() != size_t(floats)) {
      curr.assign(size_t(floats), 0.0f);
      prev.assign(size_t(floats), 0.0f);
      valid = false;
    }
    const double now = FrameTime();
    if (!valid) {
      ReadFloats(src, curr.data(), floats);
      prev = curr;
      valid = true;
      lastChange = now;
      rewrite.Mark();
      subTick = false;
      return Snapshot::First;
    }
    bool changed = false;
    for (int i = 0; i < floats && !changed; ++i)
      changed = curr[size_t(i)] != float(src[i]);
    if (!changed)
      return Snapshot::Ready;
    spacing = float(now - lastChange);
    prev.swap(curr);
    ReadFloats(src, curr.data(), floats);
    lastChange = now;
    if (rewrite.Repeated()) {
      subTick = true;
      prev = curr;
      return Snapshot::Shared;
    }
    subTickWriter = subTick;
    subTick = false;
    return Snapshot::Rolled;
  }

  // Writes the blend at a into scratch. A matrix that turned past a cut is
  // written at its tick value.
  u32 LerpTo(Scratch &scratch, float a, int scratchFloats) const {
    if (!scratch.Reserve(u32(scratchFloats) * 4))
      return 0;
    auto *dst = mem::at<be_f32>(scratch.Address());
    const size_t floats = curr.size();
    float blended[16];
    size_t i = 0;
    for (; i + 16 <= floats; i += 16) {
      const float *prv = &prev[i];
      const float *cur = &curr[i];
      if (MinRowDot(cur, prv) < kObjCutRotDot)
        WriteFloats(dst + i, cur, 16);
      else {
        MatrixBlend::Lerp(prv, cur, a, blended);
        WriteFloats(dst + i, blended, 16);
      }
    }
    for (; i < floats; ++i)
      dst[i] = prev[i] + (curr[i] - prev[i]) * a;
    return scratch.Address();
  }
};

thread_local bool t_inRecordReplay = false;

} // namespace

struct SceneNode::HostState {
  std::unordered_map<u64, FloatSnapshot> objSnapshots;
  u64 worldKey = 0;
  u64 nodeScope = 0;
  u32 listObject = 0;
  u32 listSeq = 0;
  std::unordered_map<u32, u64> recordKeys;
  u32 recordSeq = 0;
  Scratch worldScratch;
};

namespace {

std::optional<SceneNode::HostState> g_host;

u64 NodeIdentity(u32 nodeIdx) {
  const u32 vo = mem::global_load(addr::kCameraRenderVO);
  return vo ? ((u64(nodeIdx) + 1) << 32) | vo : 0;
}

// The snapshot key of the next world matrix. It names the node being drawn,
// the alpha prim or draw record the matrix came from, the list object, or
// else the matrix address.
u64 WorldMatrixKey(u32 va) {
  u64 key = 0;
  if (g_host->worldKey) {
    key = (1ull << 63) | g_host->worldKey;
  } else if (auto it = g_host->recordKeys.find(va - kRecMatrix);
             it != g_host->recordKeys.end()) {
    key = (1ull << 63) | it->second;
  } else if (auto *rec = t_inRecordReplay
                             ? mem::try_at<const DrawRecord_t>(va - kRecMatrix)
                             : nullptr) {
    key = rec->Key();
  } else if (g_host->listObject) {
    key = (1ull << 62) | (u64(g_host->listSeq++) << 32) | g_host->listObject;
  } else {
    key = u64(va);
  }
  g_host->worldKey = 0;
  return key;
}

struct NodeDrawScope {
  explicit NodeDrawScope(u32 nodeIdx) {
    FrameInterp::Get().CountNodeDraw();
    if (InterpolationActive()) {
      g_host->worldKey = g_host->nodeScope = NodeIdentity(nodeIdx);
      g_host->recordSeq = 0;
    }
  }
  ~NodeDrawScope() {
    g_host->worldKey = 0;
    g_host->nodeScope = 0;
  }
};

void ServeUVOffset(u32 entry, u32 axis, f64 &offset) {
  const u32 pair = entry + offsetof(VisualUVAnimEntry_t, offsetU);
  if (!VisualObject::ServeTextureOffset(pair, axis, offset))
    FrameInterp::Get().LerpTickCounter(pair + axis * sizeof(be_f32), offset);
}

} // namespace

void SceneNode::ServeWorldMatrix(u32 &world) {
  REX_PROFILE_SCOPE("ServeWorldMatrix");
  const u32 va = world;
  FrameInterp::Lock lock;
  const u64 key = WorldMatrixKey(va);
  if (VisualObject::OwnsBoneAddress(lock, va))
    return;
  auto *src = mem::try_at<be_f32>(va);
  if (!src)
    return;
  FloatSnapshot &e = g_host->objSnapshots[key];
  e.lastSeen = FrameInterp::Get().Frame(lock);
  switch (e.Advance(src, kWorldFloats)) {
  case Snapshot::Rolled: {
    const float step = std::sqrt(DistSq(&e.curr[12], &e.prev[12]));
    const bool hard = step > kCutDistance ||
                      MinRowDot(e.curr.data(), e.prev.data()) < kObjCutRotDot ||
                      e.subTickWriter;
    e.cut = e.gauge.Roll(step, e.spacing, false, hard);
    if (e.cut)
      e.streak = 0;
    else if (e.streak < 0xFFFF)
      ++e.streak;
  }
    [[fallthrough]];
  case Snapshot::Ready:
    if (!e.cut && !FrameInterp::Get().CutThisTick() &&
        (!CameraViewParams::InShadowDepthPass() ||
         e.streak >= kTrustedStreak)) {
      if (const u32 scratch = e.LerpTo(g_host->worldScratch,
                                       EntityAlpha(e.lastChange), kWorldFloats))
        world = scratch;
    }
    break;
  case Snapshot::Shared:
    e.streak = 0;
    break;
  case Snapshot::First:
  case Snapshot::Missing:
    break;
  }
}

void SceneNode::Prune(const FrameInterp::Lock &lock) {
  REX_PROFILE_PLOT("obj snapshots", g_host->objSnapshots.size());
  PruneStale(g_host->objSnapshots, FrameInterp::Get().Frame(lock));
  g_host->recordKeys.clear();
}

void SceneNode::AttachTitle() {
  FrameInterp::Lock lock;
  g_host.emplace();
}

void SceneNode::DetachTitle() {
  FrameInterp::Lock lock;
  g_host.reset();
}

} // namespace bd::engine

REX_DETOUR(bdSceneNodeProcessRenderCmds, void,
           (u32 arg0, u32 node, u32 arg2, u32 arg3, u32 arg4, u32 arg5)) {
  REX_PROFILE_SCOPE("bdSceneNodeProcessRenderCmds");
  bd::engine::NodeDrawScope scope(node);
  original(arg0, node, arg2, arg3, arg4, arg5);
}

REX_DETOUR(bdSceneNodeDrawSingle, void,
           (u32 arg0, u32 node, u32 arg2, u32 arg3)) {
  REX_PROFILE_SCOPE("bdSceneNodeDrawSingle");
  bd::engine::NodeDrawScope scope(node);
  original(arg0, node, arg2, arg3);
}

REX_MIDASM_HOOK(bdUVAnimOffsetULerpHook, (PPCRegister &offset, u32 entry)) {
  bd::engine::ServeUVOffset(entry, 0, offset.f64);
}
REX_MIDASM_AT(bdUVAnimOffsetULerpHook, kbdUVAnimOffsetULerpHook_1, after, f0,
              r11);
REX_MIDASM_AT(bdUVAnimOffsetULerpHook, kbdUVAnimOffsetULerpHook_2, after, f0,
              r11);

REX_MIDASM_HOOK(bdUVAnimOffsetVLerpHook, (PPCRegister &offset, u32 entry)) {
  bd::engine::ServeUVOffset(entry, 1, offset.f64);
}
REX_MIDASM_AT(bdUVAnimOffsetVLerpHook, kbdUVAnimOffsetVLerpHook_1, after, f0,
              r11);
REX_MIDASM_AT(bdUVAnimOffsetVLerpHook, kbdUVAnimOffsetVLerpHook_2, after, f0,
              r11);

REX_MIDASM_HOOK(bdModelUVScrollULerpHook, (PPCRegister &offset, u32 object)) {
  bd::engine::VisualObject::ServeTextureOffset(
      object + offsetof(bd::engine::VisualObject_t, uvScrollOffset), 0,
      offset.f64);
}
REX_MIDASM_AT(bdModelUVScrollULerpHook, kbdModelUVScrollULerpHook_1, after, f0,
              r23);
REX_MIDASM_AT(bdModelUVScrollULerpHook, kbdModelUVScrollULerpHook_2, after, f0,
              r23);
REX_MIDASM_AT(bdModelUVScrollULerpHook, kbdModelUVScrollULerpHook_3, after, f0,
              r23);
REX_MIDASM_AT(bdModelUVScrollULerpHook, kbdModelUVScrollULerpHook_4, after, f0,
              r23);
REX_MIDASM_AT(bdModelUVScrollULerpHook, kbdModelUVScrollULerpHook_5, after, f0,
              r23);

REX_MIDASM_HOOK(bdModelUVScrollVLerpHook, (PPCRegister &offset, u32 object)) {
  bd::engine::VisualObject::ServeTextureOffset(
      object + offsetof(bd::engine::VisualObject_t, uvScrollOffset), 1,
      offset.f64);
}
REX_MIDASM_AT(bdModelUVScrollVLerpHook, kbdModelUVScrollVLerpHook_1, after, f0,
              r23);
REX_MIDASM_AT(bdModelUVScrollVLerpHook, kbdModelUVScrollVLerpHook_2, after, f0,
              r23);
REX_MIDASM_AT(bdModelUVScrollVLerpHook, kbdModelUVScrollVLerpHook_3, after, f0,
              r23);
REX_MIDASM_AT(bdModelUVScrollVLerpHook, kbdModelUVScrollVLerpHook_4, after, f0,
              r23);
REX_MIDASM_AT(bdModelUVScrollVLerpHook, kbdModelUVScrollVLerpHook_5, after, f13,
              r23);

// r3 is the block bdHeapBumpAlloc returns. A block allocated while a node
// draws keys the matrices later read from it to that node.
REX_MIDASM_HOOK(bdAlphaPrimCaptureHook, (u32 prim)) {
  auto &host = *bd::engine::g_host;
  if (host.nodeScope == 0 || prim == 0)
    return;
  bd::engine::FrameInterp::Lock lock;
  host.recordKeys[prim] = host.nodeScope | (u64(++host.recordSeq) << 48);
}
REX_MIDASM_AT(bdAlphaPrimCaptureHook, kbdAlphaPrimCaptureHook, before, r3);

REX_MIDASM_HOOK(bdListObjectBeginHook, (u32 object)) {
  bd::engine::g_host->listObject = object;
  bd::engine::g_host->listSeq = 0;
}
REX_MIDASM_AT(bdListObjectBeginHook, kbdListObjectBeginHook, before, r3);

REX_MIDASM_HOOK(bdListObjectEndHook, ()) { bd::engine::g_host->listObject = 0; }
REX_MIDASM_AT(bdListObjectEndHook, kbdListObjectEndHook, before);

REX_DETOUR(bdDrawRecordListReplay, void, ()) {
  REX_PROFILE_SCOPE("bdDrawRecordListReplay");
  bd::engine::t_inRecordReplay = true;
  original();
  bd::engine::t_inRecordReplay = false;
}
