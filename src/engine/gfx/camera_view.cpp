/**
 * @file    engine/gfx/camera_view.cpp
 * @brief   View, projection and camera point interpolation.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "engine/gfx/camera_view.h"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <unordered_map>

#include <rex/kernel/memory_view.h>
#include <rex/platform/perf.h>
#include <rex/ppc/context.h>
#include <rex/ppc/hook.h>
#include <rex/ppc/midasm.h>
#include <rex/types.h>

#include "core/guest_global.h"
#include "core/memory_helpers.h"
#include "engine/field_camera.h"
#include "engine/frame_clock.h"
#include "engine/interp_track.h"
#include "engine/state_layout.h"
#include "engine/gfx/scene_node.h"

namespace bd::engine {

namespace addr {
REX_GUEST_GLOBAL((be_u32[16]), kShadowLightView, 0x82DD6144);
REX_GUEST_GLOBAL((be_u32[16]), kRenderView, 0x82DE87E0);
REX_GUEST_GLOBAL((be_f32[3]), kShaderEye, 0x82DE8770);
REX_GUEST_GLOBAL((be_u32[16]), kCubeShadowLightView, 0x82776DA8);
inline constexpr u32 kWaterBottomLightView = 0x82776F34;
inline constexpr u32 kReflectSlots = 0x82DD7170;
inline constexpr u32 kReflectSlotsEnd = 0x82DD7D78;
REX_GUEST_GLOBAL(be_u32, kCameraViewList, 0x82DC9854);
} // namespace addr

namespace {

// The stack block bdCameraRenderSetup passes to bdRenderViewSubmit.
struct RenderViewArgs_t {
  /* 0x00 */ u8 unk_0x00[0x08];
  /* 0x08 */ be_u32 viewParams;
};
static_assert(offsetof(RenderViewArgs_t, viewParams) == 0x08);
REX_STATIC_ASSERT_SIZE(RenderViewArgs_t, 0x0C);

// The eye and at points, which the mirror projection and the shader eye read
// as one run.
constexpr int kCameraPointFloats = 6;
constexpr u32 kEyeToAt =
    offsetof(CameraViewParams_t, at) - offsetof(CameraViewParams_t, eye);
static_assert(kCameraPointFloats * sizeof(be_f32) ==
              sizeof(CameraViewParams_t::eye) + sizeof(CameraViewParams_t::at));
static_assert(kEyeToAt == sizeof(CameraViewParams_t::eye));

struct FrameLook {
  double time = -1.0;
  u32 view = 0;
  bool turned = false;
  PendingLook pending;
};

struct GlobalViewTrack : MatrixTrack {
  float written[16] = {};
  bool hasWritten = false;
};

struct Vec3Track : Track<3> {
  bool raw = false;
};

enum class Vec3Slot : u32 { DOFFocus, Count };

struct CameraPointTrack : Track<kCameraPointFloats> {
  bool raw = false;
};

thread_local u32 t_renderViewObj = 0;

} // namespace

struct CameraViewParams::HostState {
  std::unordered_map<u32, MatrixTrack> views;
  Scratch viewScratch;
  FrameLook frameLook;
  std::unordered_map<u64, GlobalViewTrack> globalViews;
  Scratch projScratch;
  std::unordered_map<u32, Vec3Track> vec3Tracks;
  Scratch vec3Scratch[u32(Vec3Slot::Count)];
  std::unordered_map<u32, CameraPointTrack> cameraPoints;
  Scratch cameraPointScratch;
};

namespace {

std::optional<CameraViewParams::HostState> g_host;

bool ProjectorView(u32 va) {
  return va == addr::kCubeShadowLightView.GetAddress() ||
         (va >= addr::kProjectorMapInfos && va < addr::kProjectorMapInfosEnd);
}

// Rebuilt from the tick camera once per view submitted, into one global, so a
// track keyed by the address alone lerps between two views' matrices.
bool GlobalLightView(u32 va) {
  return va == addr::kShadowLightView.GetAddress() ||
         va == addr::kWaterBottomLightView;
}

// Built from camera points this layer served, so tracking it again
// interpolates an interpolated value.
bool ReflectSlotView(u32 va) {
  return va >= addr::kReflectSlots && va < addr::kReflectSlotsEnd;
}

MatrixTrack &ViewTrack(const FrameInterp::Lock &lock, u32 va) {
  MatrixTrack &e = g_host->views[va];
  e.lastSeen = FrameInterp::Get().Frame(lock);
  return e;
}

u32 ServeCameraPoints(u32 eyeVa) {
  auto *src = mem::try_at<be_f32>(eyeVa);
  if (!src)
    return 0;
  float live[kCameraPointFloats];
  ReadFloats(src, live, kCameraPointFloats);
  float out[kCameraPointFloats];
  {
    FrameInterp::Lock lock;
    CameraPointTrack &t = g_host->cameraPoints[eyeVa];
    t.lastSeen = FrameInterp::Get().Frame(lock);
    switch (t.Advance(live, FrameTime())) {
    case Roll::Shared:
      t.raw = true;
      break;
    case Roll::Rolled:
      t.raw = DistSq(t.prev, t.curr) > kCutDistance * kCutDistance ||
              DistSq(t.prev + 3, t.curr + 3) > kCutDistance * kCutDistance;
      break;
    case Roll::Held:
      break;
    }
    if (t.raw || FrameInterp::Get().CutThisTick())
      return 0;
    LerpElements(t.prev, t.curr, t.Alpha(), out, kCameraPointFloats);
  }
  return g_host->cameraPointScratch.Write(out, kCameraPointFloats);
}

u32 ServeVec3(u32 key, u32 va, Vec3Slot slot) {
  auto *src = mem::try_at<be_f32>(va);
  if (!src)
    return 0;
  float live[3];
  ReadFloats(src, live, 3);
  float out[3];
  {
    FrameInterp::Lock lock;
    Vec3Track &t = g_host->vec3Tracks[key];
    t.lastSeen = FrameInterp::Get().Frame(lock);
    switch (t.Advance(live, FrameTime())) {
    case Roll::Shared:
      t.raw = true;
      break;
    case Roll::Rolled:
      t.raw = DistSq(t.prev, t.curr) > kCutDistance * kCutDistance;
      break;
    case Roll::Held:
      break;
    }
    if (t.raw || FrameInterp::Get().CutThisTick())
      return 0;
    LerpElements(t.prev, t.curr, t.Alpha(), out, 3);
  }
  return g_host->vec3Scratch[u32(slot)].Write(out, 3);
}

void ServeGlobalView(be_f32 *global, u32 va) {
  float liveView[16];
  ReadFloats(global, liveView, 16);
  float view[16];
  {
    FrameInterp::Lock lock;
    GlobalViewTrack &e =
        g_host->globalViews[(u64(t_renderViewObj) << 32) | va];
    e.lastSeen = FrameInterp::Get().Frame(lock);
    e.derived = true;
    if (e.hasWritten && std::equal(liveView, liveView + 16, e.written))
      return;
    if (e.ServeView(liveView, FrameTime(), view))
      return;
    std::copy_n(view, 16, e.written);
    e.hasWritten = true;
  }
  WriteFloats(global, view, 16);
}

void ServeShaderEye() {
  if (!InterpolationActive() || !t_renderViewObj)
    return;
  const u32 eyeVa = t_renderViewObj + offsetof(CameraViewParams_t, eye);
  auto *staged = mem::try_global(addr::kShaderEye);
  auto *raw = mem::try_at<be_f32>(eyeVa);
  if (!staged || !raw)
    return;
  for (int i = 0; i < 3; ++i)
    if (float((*staged)[i]) != float(raw[i]))
      return;
  const u32 scratch = ServeCameraPoints(eyeVa);
  if (!scratch)
    return;
  float eye[3];
  ReadFloats(mem::at<be_f32>(scratch), eye, 3);
  WriteFloats(*staged, eye, 3);
}

} // namespace

CameraView CameraView::Main() {
  u32 va = mem::global_load(addr::kCameraViewList);
  const auto *v = mem::try_at<const CameraView_t>(va);
  while (v && u32(v->id) != 0) {
    va = v->next;
    v = mem::try_at<const CameraView_t>(va);
  }
  return CameraView(v ? va : 0);
}

bool CameraView::Matrices(float view[16], float proj[16]) const {
  const auto *self = Self<const CameraView_t>();
  if (!self)
    return false;
  ReadFloats(self->view, view, 16);
  ReadFloats(self->proj, proj, 16);
  return true;
}

bool CameraViewParams::InShadowDepthPass() {
  const auto *view = mem::try_global(addr::kRenderView);
  const auto *sun = mem::try_global(addr::kShadowLightView);
  const auto *cube = mem::try_global(addr::kCubeShadowLightView);
  if (!view)
    return false;
  bool isSun = sun != nullptr;
  bool isCube = cube != nullptr;
  for (int i = 0; i < 16 && (isSun || isCube); ++i) {
    const u32 v = (*view)[i];
    if (isSun && u32((*sun)[i]) != v)
      isSun = false;
    if (isCube && u32((*cube)[i]) != v)
      isCube = false;
  }
  return isSun || isCube;
}

void CameraViewParams::ServeCameraMatrices(u32 &viewPtr, u32 &projPtr) {
  REX_PROFILE_SCOPE("ServeCameraMatrices");
  const u32 viewVa = viewPtr;
  auto *live = mem::try_at<be_f32>(viewVa);
  if (!live)
    return;
  if (ReflectSlotView(viewVa))
    return;
  if (GlobalLightView(viewVa)) {
    ServeGlobalView(live, viewVa);
    return;
  }
  if (ProjectorView(viewVa))
    return;
  const double now = FrameTime();
  if (auto *liveProj = projPtr ? mem::try_at<be_f32>(projPtr) : nullptr) {
    float liveP[16];
    ReadFloats(liveProj, liveP, 16);
    float proj[16];
    bool shared = false;
    {
      FrameInterp::Lock lock;
      shared = ViewTrack(lock, projPtr).ServeProj(liveP, now, proj);
    }
    if (!shared)
      if (const u32 scratch = g_host->projScratch.Write(proj, 16))
        projPtr = scratch;
  }
  float liveView[16];
  ReadFloats(live, liveView, 16);
  float view[16];
  bool shared = false;
  float alpha = 1.0f;
  {
    FrameInterp::Lock lock;
    MatrixTrack &track = ViewTrack(lock, viewVa);
    shared = track.ServeView(liveView, now, view);
    alpha = track.Alpha();
  }
  if (shared)
    return;
  const bool cut = FrameInterp::Get().CutThisTick();
  FrameLook &look = g_host->frameLook;
  if (look.time != now || look.view != viewVa) {
    look.time = now;
    look.view = viewVa;
    look.turned =
        !cut && PendingMouseLook(TickCount(), alpha, look.pending);
  }
  if (look.turned)
    TurnView(view, look.pending);
  if (const u32 scratch = g_host->viewScratch.Write(view, 16))
    viewPtr = scratch;
}

void CameraViewParams::Prune(const FrameInterp::Lock &lock) {
  const u64 frame = FrameInterp::Get().Frame(lock);
  PruneStale(g_host->views, frame);
  PruneStale(g_host->globalViews, frame);
  PruneStale(g_host->vec3Tracks, frame);
  PruneStale(g_host->cameraPoints, frame);
}

void CameraViewParams::AttachTitle() {
  FrameInterp::Lock lock;
  g_host.emplace();
}

void CameraViewParams::DetachTitle() {
  FrameInterp::Lock lock;
  g_host.reset();
}

} // namespace bd::engine

REX_DETOUR(bdBuildMirrorViewProjection, void,
           (u32 out, u32 points, u32 target)) {
  if (bd::engine::InterpolationActive() &&
      target == points + bd::engine::kEyeToAt) {
    if (const u32 served = bd::engine::ServeCameraPoints(points)) {
      points = served;
      target = served + bd::engine::kEyeToAt;
    }
  }
  original(out, points, target);
}

REX_DETOUR(bdRenderViewSubmit, void, (u32 view)) {
  const auto *args = bd::mem::try_at<const bd::engine::RenderViewArgs_t>(view);
  bd::engine::t_renderViewObj = args ? u32(args->viewParams) : 0;
  original(view);
  bd::engine::t_renderViewObj = 0;
}

REX_MIDASM_HOOK(bdDofFocusLerpHook, (u32 slot)) {
  if (!bd::engine::InterpolationActive())
    return;
  const u32 viewParams = bd::engine::t_renderViewObj;
  const u32 lerped = bd::engine::ServeVec3(viewParams ? viewParams : slot, slot,
                                           bd::engine::Vec3Slot::DOFFocus);
  if (!lerped)
    return;
  float focus[3];
  bd::engine::ReadFloats(bd::mem::at<be_f32>(lerped), focus, 3);
  bd::engine::WriteFloats(bd::mem::at<be_f32>(slot), focus, 3);
}
REX_MIDASM_AT(bdDofFocusLerpHook, 0x821865B8, before, r11);

REX_DETOUR(Visual__RenderInfo__BeginFrame, void, (u32 info, i32 flag)) {
  bd::engine::ServeShaderEye();
  original(info, flag);
}

REX_DETOUR(bdBuildViewMatrix, void, (u32 world, u32 view, u32 proj)) {
  REX_PROFILE_SCOPE("bdBuildViewMatrix");
  if (bd::engine::InterpolationActive()) {
    if (world && !view && !proj)
      bd::engine::SceneNode::ServeWorldMatrix(world);
    else if (view)
      bd::engine::CameraViewParams::ServeCameraMatrices(view, proj);
  }
  original(world, view, proj);
}
