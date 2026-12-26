/**
 * @file    engine/graphics/camera_view.cpp
 * @brief   View, projection and camera point interpolation.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "engine/graphics/camera_view.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <numbers>
#include <optional>
#include <unordered_map>

#include <rex/kernel/memory_view.h>
#include <rex/platform/perf.h>
#include <rex/ppc/context.h>
#include <rex/ppc/hook.h>
#include <rex/ppc/midasm.h>
#include <rex/types.h>

#include "core/cvar_table.h"
#include "core/mem.h"
#include "engine/battle/battle_camera_task.h"
#include "engine/cutscene/cutscene_pause.h"
#include "engine/game/game.h"
#include "engine/graphics/field_camera.h"
#include "engine/graphics/frame_clock.h"
#include "engine/graphics/free_dfs_task.h"
#include "engine/graphics/interp_track.h"
#include "engine/graphics/scene_node.h"
#include "engine/graphics/shadow_map_info.h"
#include "engine/graphics/visual_render.h"
#include "engine/iss/iss_event.h"
#include "engine/state_layout.h"
#include "gpu/gpu.h"

REX_IMPORT(__imp__bdCameraRenderMotionBlur, RenderMotionBlur, void(u32));

namespace bd::engine {

namespace addr {
REX_GUEST_GLOBAL((be_u32[16]), kShadowLightView, 0x82DD6144);
REX_GUEST_GLOBAL((be_u32[16]), kRenderView, 0x82DE87E0);
REX_GUEST_GLOBAL((be_u32[16]), kCubeShadowLightView, 0x82776DA8);
inline constexpr u32 kRenderProjection = 0x82DE8820;
inline constexpr u32 kRenderFrustum = 0x82DE8870;
REX_GUEST_GLOBAL(be_u32, kAllSpheresInView, 0x82DBEC68);
REX_GUEST_GLOBAL(be_u32, kSceneRenderContext, 0x827A826C);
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

// The engine's test. It covers the reflection, cube map, fresco and door modes
// too.
REX_IMPORT(__imp__bdSphereInView, EngineSphereInView, u32(u32, f32));

struct Sphere {
  f32 x;
  f32 y;
  f32 z;
  f32 radius;
};

// The depths in the light's view a caster has to reach.
constexpr f32 kLightNearLimit = 1000.0f;
constexpr f32 kLightFarLimit = -2000.0f;
// The stages of bdSceneNodeSetupRenderPass that keep small casters.
constexpr u32 kSmallCasterStages[] = {7, 11};

// The compares of both tests are written so that a NaN stays in view.
bool InsidePlanes(const Sphere &s) {
  const auto *frustum = mem::at<const RenderFrustum_t>(addr::kRenderFrustum);
  if (!frustum)
    return true;
  for (const auto &plane : frustum->planes) {
    if (s.x * f32(plane[0]) + s.y * f32(plane[1]) + s.z * f32(plane[2]) +
            f32(plane[3]) >
        s.radius)
      return false;
  }
  return true;
}

bool InsideLightMap(const Sphere &s, const ShadowMapInfo_t &sun) {
  const auto *view = mem::at<const be_f32>(addr::kRenderView.GetAddress());
  const auto *proj = mem::at<const be_f32>(addr::kRenderProjection);
  if (!view || !proj)
    return true;
  f32 v[4];
  for (int i = 0; i < 4; ++i)
    v[i] = s.x * f32(view[i]) + s.y * f32(view[4 + i]) +
           s.z * f32(view[8 + i]) + f32(view[12 + i]);
  if (v[2] - s.radius > kLightNearLimit || v[2] + s.radius < kLightFarLimit)
    return false;
  f32 p[2];
  for (int i = 0; i < 2; ++i)
    p[i] = v[0] * f32(proj[i]) + v[1] * f32(proj[4 + i]) +
           v[2] * f32(proj[8 + i]) + v[3] * f32(proj[12 + i]);
  const f32 extent = std::fabs(s.radius * f32(proj[0]) + f32(proj[12]));
  if (extent < f32(sun.eraseProjSize) &&
      std::ranges::find(kSmallCasterStages,
                        mem::global_load_fast(addr::kSceneRenderContext)) ==
          std::end(kSmallCasterStages)) {
    const f32 dx = f32(sun.eraseTarget[0]) - p[0];
    const f32 dy = f32(sun.eraseTarget[1]) - p[1];
    if (dx * dx + dy * dy > f32(sun.eraseTargetBand) &&
        p[0] * p[0] + p[1] * p[1] > f32(sun.eraseCenterBand))
      return false;
  }
  return !(p[0] + extent < -1.0f || p[0] - extent > 1.0f ||
           p[1] + extent < -1.0f || p[1] - extent > 1.0f);
}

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
  MatrixTrack mainView; // for CameraView::MainCut, on the game thread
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
  auto *staged = addr::kShaderEye.TryGetHost();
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

bool CameraView::MainCut() {
  float view[16];
  float proj[16];
  if (!Main().Matrices(view, proj))
    return false;
  MatrixTrack &track = g_host->mainView;
  track.derived = true;
  if (track.Advance(view, FrameTime()) == Roll::Rolled)
    track.DetectCut();
  const FrameInterp &interp = FrameInterp::Get();
  return interp.CutThisTick() ||
         (track.cut && track.changeTick == TickCount() &&
          !interp.SteeredThisTick());
}

bool CameraViewParams::InShadowDepthPass() {
  const auto *view = addr::kRenderView.TryGetHost();
  const auto *sun = addr::kShadowLightView.TryGetHost();
  const auto *cube = addr::kCubeShadowLightView.TryGetHost();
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

u32 CameraViewParams::SphereInView(u32 center, f32 radius) {
  if (mem::global_load_fast(addr::kAllSpheresInView))
    return 1;
  const auto *c = mem::at<const be_f32>(center);
  const auto *sun = mem::at<const ShadowMapInfo_t>(addr::kProjectorMapInfos);
  if (!c || !sun)
    return 1;
  const Sphere sphere{c[0], c[1], c[2], radius};
  switch (static_cast<CameraRenderMode>(
      mem::global_load_fast(addr::kCameraRenderMode))) {
  case CameraRenderMode::kShadow:
  case CameraRenderMode::kWaterBottom:
    return sun->directional ? InsideLightMap(sphere, *sun)
                            : InsidePlanes(sphere);
  case CameraRenderMode::kMain:
  case CameraRenderMode::kSsScatterPrepass:
    return InsidePlanes(sphere);
  default:
    return EngineSphereInView(center, radius);
  }
}

u32 CameraViewParams::SubmittingView() { return t_renderViewObj; }

void CameraViewParams::ServeCameraMatrices(u32 &viewPtr, u32 &projPtr) {
  REX_PROFILE_SCOPE("ServeCameraMatrices");
  const u32 viewVa = viewPtr;
  auto *live = mem::try_at<be_f32>(viewVa);
  if (!live)
    return;
  if (ReflectSlotView(viewVa))
    return;
  if (GlobalLightView(viewVa)) {
    // The stabilized sun view moves only in whole shadow texels, and a lerp
    // between two snapped views falls between texels. Casters and receivers
    // both take the live view, so the map needs no smoothing.
    if (viewVa == addr::kShadowLightView.GetAddress() &&
        ShadowMapInfo::Stabilized())
      return;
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

REX_HOOK(bdSphereInView, bd::engine::CameraViewParams::SphereInView);

// The blur follows the way the camera moved since the last tick. After a cut
// that is the way from the old shot to the new one, so only the first frame
// shows it. A paused cutscene has no movement to blur.
void bdCameraRenderMotionBlur_hook(u32 viewParams) {
  const bool cut =
      !bd::engine::TickDue() && bd::engine::FrameInterp::Get().CutThisTick();
  if (!cut && !bd::engine::CutscenePause::Get().Frozen())
    RenderMotionBlur(viewParams);
}
REX_HOOK(bdCameraRenderMotionBlur, bdCameraRenderMotionBlur_hook);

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
REX_MIDASM_AT(bdDofFocusLerpHook, kbdDofFocusLerpHook, before, r11);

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

namespace bd::engine {
namespace {

constexpr f32 kViewFitSlack = 8.0f;

// The field of view the game frames itself at, horizontal degrees at 16:9.
// bdCameraInit seeds every camera with 3*pi/20 of vertical view, 27 degrees,
// which is this across that ratio. bd_fov_offset moves off it, and 0 keeps it.
constexpr i32 kAuthoredFOVDegrees = 46;

f64 FOVTanScale() {
  const i32 offset = bd::cvars::Get().fov_offset.Get();
  if (offset == 0)
    return 1.0;
  constexpr f64 kHalfDegreesToRadians = std::numbers::pi / 360.0;
  return std::tan((kAuthoredFOVDegrees + offset) * kHalfDegreesToRadians) /
         std::tan(kAuthoredFOVDegrees * kHalfDegreesToRadians);
}

// An authored sequence sizes its screen-covering effect quads to span the fov
// the game frames itself at, so a wider frame leaves them short of the edges.
// Battle carries the summon and corporeal sequences, which run off the battle
// action steps rather than an .evt scene.
bool AuthoredFraming() {
  return IssEvent::LiveCount() > 0 ||
         static_cast<bool>(Game::Get().BattleCameraTask());
}

// The engine sees the design canvas, so a full-frame view is as wide as it. A
// width that carries the scene rate is divided by it first.
bool IsFullFrameView(f64 width) {
  return width + kViewFitSlack >= gpu::kDesignCanvasWidth;
}

} // namespace
} // namespace bd::engine

// The projection aspect is a camera field seeded with a literal 16:9, not
// derived from the screen, so widening the render target alone stretches the
// image. The composed ratio holds the vertical view and opens the horizontal.
// Going narrower holds the horizontal instead of cropping. Cameras carrying an
// aspect keep it. bd_fov_offset applies here too, since scaling the half-angle
// tangent changes the term, and is off under AuthoredFraming. All three places
// BD open-codes this matrix are hooked, and patching the register leaves the
// globals BD reads for its own fov conversions at their written ratio.
REX_MIDASM_HOOK(bdProjectionAspectHook,
                (PPCRegister &fov_half, PPCRegister &aspect)) {
  constexpr f64 kDesignAspect = bd::gpu::kDesignCanvasAspect;
  constexpr f64 kEpsilon = bd::gpu::kDesignCanvasAspectEpsilon;
  if (std::fabs(aspect.f64 - kDesignAspect) > kEpsilon)
    return;

  double tan_scale =
      bd::engine::AuthoredFraming() ? 1.0 : bd::engine::FOVTanScale();
  const double target = bd::gpu::Output::ProjectionAspect();
  if (std::fabs(target - kDesignAspect) > kEpsilon) {
    aspect.f64 = target;
    if (target < kDesignAspect)
      tan_scale *= kDesignAspect / target;
  }
  // Left exactly alone when nothing asked for a change, rather than rebuilt
  // through atan(tan(x)) and moved by the float residue.
  if (tan_scale != 1.0)
    fov_half.f64 = std::atan(std::tan(fov_half.f64) * tan_scale);
}
REX_MIDASM_AT(bdProjectionAspectHook, kbdProjectionAspectHook_1, after, f1,
              f29);
REX_MIDASM_AT(bdProjectionAspectHook, kbdProjectionAspectHook_2, after, f1,
              f29);
REX_MIDASM_AT(bdProjectionAspectHook, kbdProjectionAspectHook_3, after, f1,
              f29);

// The sub-view render rate is a supersampling cost cap. Only the full-frame
// view takes the scene rate.
REX_MIDASM_HOOK(bdSubViewRenderScaleHook,
                (bd::engine::CameraView_t * view)) {
  if (!view || bd::cvars::Get().supersampling.Get() <= 1 ||
      bd::engine::IsFullFrameView(static_cast<float>(view->renderSize[0])))
    return;
  view->rate = 1.0f;
}
REX_MIDASM_AT(bdSubViewRenderScaleHook, kbdSubViewRenderScaleHook, before, r31);

// This site takes its aspect from the view's own width over height, which for
// the full-frame view is the render rect's. It gets the framing every other
// full-frame camera does, so it is handed in as the design ratio. A sub-view is
// drawn into a rect of its own ratio and keeps it.
REX_MIDASM_HOOK(bdViewProjectionAspectHook,
                (const bd::engine::BaseDfs_t *task, PPCRegister &fov_half,
                 PPCRegister &aspect)) {
  if (!task)
    return;
  const f32 width = static_cast<float>(task->width);
  if (!bd::engine::IsFullFrameView(
          width / bd::engine::VisualRender::SceneRenderScale()))
    return;
  aspect.f64 = bd::gpu::kDesignCanvasAspect;
  bdProjectionAspectHook(fov_half, aspect);
}
REX_MIDASM_AT(bdViewProjectionAspectHook, kbdViewProjectionAspectHook, after,
              r31, f1, f30);
