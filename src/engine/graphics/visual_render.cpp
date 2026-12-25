/**
 * @file    engine/graphics/visual_render.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#include "engine/graphics/visual_render.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <format>
#include <iterator>
#include <optional>
#include <string_view>
#include <vector>

#include <rex/ppc/context.h>
#include <rex/ppc/hook.h>
#include <rex/ppc/midasm.h>

#include "core/cvar_table.h"
#include "core/mem.h"
#include "engine/cutscene/sofdec_player.h"
#include "engine/events.h"
#include "engine/graphics/camera_view.h"
#include "engine/graphics/frame_clock.h"
#include "engine/graphics/interp_track.h"
#include "engine/graphics/visual_object.h"
#include "engine/hud/design_canvas.h"
#include "engine/state_layout.h"
#include "gpu/gpu.h"

REX_IMPORT(__imp__bdSetRenderState, SetRenderStateUncached, void(u32, u32));

namespace bd::engine {

namespace addr {
// The camera view being rendered, 0 to 15, set by bdCameraRenderSetup.
REX_GUEST_GLOBAL(be_u32, kViewId, 0x82DC98C8);

struct PostEffectClass {
  u32 vtable;
  std::string_view name;
};

// The RTTI vtables of the mcl post effect classes.
inline constexpr PostEffectClass kPostEffectClasses[] = {
    {0x82070B34, "posteffect_manager"}, {0x8206C84C, "gaussian_filter"},
    {0x820709B0, "copy_filter"},        {0x820709C8, "dof_quoter_filter"},
    {0x820709E0, "brightpass_filter"},  {0x820709F8, "bloom_filter"},
    {0x82070A14, "dof_glare_filter"},   {0x82070A2C, "mergetex_filter"},
    {0x82070A44, "heatshimmer_filter"}, {0x82070A5C, "dof_filter"},
    {0x82070A74, "lenz_flare_filter"},  {0x82070A8C, "fisheye_filter"},
    {0x82070AA4, "discolor_filter"},    {0x82070ABC, "noise_filter"},
    {0x82070AD4, "reverse_filter"},     {0x82070AEC, "ntsc_filter"},
    {0x82070B04, "colorcoord_filter"},  {0x82070B1C, "packed_filter"},
};
} // namespace addr

namespace {

constexpr std::string_view kUnknownPostEffect = "post filter";
constexpr size_t kGroupNameBytes = 32;

// bdRenderViewSubmit runs each unit's vf03, its render list and
// bdShaderSystemFlush in sequence, so units never nest.
class RenderGroups {
public:
  void BeginUnit(std::string_view unit) {
    EndUnit();
    if (!gpu::Video::EventsEnabled())
      return;
    char name[kGroupNameBytes];
    const auto out = std::format_to_n(name, sizeof(name), "{} {}", unit,
                                      mem::global_load(addr::kViewId));
    gpu::Video::BeginEvent({name, static_cast<size_t>(out.out - name)});
    unitOpen_ = true;
  }

  void EndUnit() {
    EndStage();
    if (!unitOpen_)
      return;
    gpu::Video::EndEvent();
    unitOpen_ = false;
  }

  void BeginStage(u32 stage) {
    EndStage();
    if (!gpu::Video::EventsEnabled())
      return;
    char name[kGroupNameBytes];
    const auto out = std::format_to_n(name, sizeof(name), "stage {}", stage);
    gpu::Video::BeginEvent({name, static_cast<size_t>(out.out - name)});
    stageOpen_ = true;
  }

  void EndStage() {
    if (!stageOpen_)
      return;
    gpu::Video::EndEvent();
    stageOpen_ = false;
  }

private:
  bool unitOpen_ = false;
  bool stageOpen_ = false;
};

RenderGroups g_renderGroups;

struct HUDAnchor : Track<3> {
  u32 va = 0;
  StepGauge gauge;
  bool cut = false;
};

constexpr float kAnchorMatchDistance = 8.0f;
constexpr double kHudGapSeconds = kTickSeconds * 1.5;

// One track per world point the HUD projects. Several calls can project from
// the same address in one frame, so a call takes the nearest unused track.
class HUDAnchorTable {
public:
  HUDAnchor &ForCall(u32 anchorVa, const float live[3], u64 frame) {
    HUDAnchor *best = nullptr;
    float bestDistSq = 0.0f;
    for (HUDAnchor &a : anchors_) {
      if (a.va != anchorVa || a.lastSeen == frame)
        continue;
      const float reach =
          std::max(kAnchorMatchDistance, a.gauge.avgStep * kCutRatio);
      const float distSq = DistSq(a.curr, live);
      if (distSq > reach * reach || (best && distSq >= bestDistSq))
        continue;
      best = &a;
      bestDistSq = distSq;
    }
    if (!best) {
      best = &anchors_.emplace_back();
      best->va = anchorVa;
    }
    best->lastSeen = frame;
    return *best;
  }

  void BeginFrame(u64 frame) {
    std::erase_if(anchors_, [frame](const HUDAnchor &a) {
      return frame - a.lastSeen > kStaleFrames;
    });
  }

private:
  std::vector<HUDAnchor> anchors_;
};

std::string_view PostEffectName(u32 object) {
  const u32 vtable = mem::load<u32>(object);
  for (const addr::PostEffectClass &c : addr::kPostEffectClasses) {
    if (c.vtable == vtable)
      return c.name;
  }
  return kUnknownPostEffect;
}

// Visual::UnitBase, its leading fields.
struct VisualUnitBase_t {
  /* 0x00 */ be_u32 vtable;
  /* 0x04 */ be_u32 colorScreen;
  /* 0x08 */ be_u32 depthScreen;
  /* 0x0C */ be_u32 viewParams;
};
static_assert(offsetof(VisualUnitBase_t, depthScreen) == 0x08);
static_assert(offsetof(VisualUnitBase_t, viewParams) == 0x0C);

void DrawMainViewAO(u32 unit) {
  if (!cvars::Get().ambient_occlusion.Get())
    return;
  const auto mode =
      static_cast<CameraRenderMode>(mem::global_load(addr::kCameraRenderMode));
  if (mode != CameraRenderMode::kMain || mem::global_load(addr::kViewId) != 0)
    return;
  const auto *self = mem::try_at<const VisualUnitBase_t>(unit);
  if (!self)
    return;
  const auto *depth =
      mem::try_at<const VisualScreen_t>(u32(self->depthScreen));
  const auto *params =
      mem::try_at<const CameraViewParams_t>(u32(self->viewParams));
  const u32 texture = depth ? u32(depth->texture) : 0;
  if (!texture || !params)
    return;
  f32 projection[16];
  for (size_t i = 0; i < std::size(projection); ++i)
    projection[i] = params->proj[i];
  gpu::Video::DrawAmbientOcclusion(texture, projection);
}

struct VisualRender_t {
  /* 0x0000 */ u8 _pad0000[0x1A38];
  /* 0x1A38 */ be_f32 screenW;
  /* 0x1A3C */ be_f32 screenH;
  /* 0x1A40 */ u8 _pad1A40[0x1B2C - 0x1A40];
  /* 0x1B2C */ be_f32 brightness[VisualRender::kBrightnessChannels];
  /* 0x1B38 */ u8 _pad1B38[0x1B44 - 0x1B38];
  /* 0x1B44 */ be_f32 screenPosX;
  /* 0x1B48 */ be_f32 screenPosY;
  /* 0x1B4C */ u8 _pad1B4C[0x1B58 - 0x1B4C];
  /* 0x1B58 */ be_f32 safeRate;
  /* 0x1B5C */ u8 _pad1B5C[0x1B68 - 0x1B5C];
  /* 0x1B68 */ be_u32 shadowList;
  /* 0x1B6C */ u8 _pad1B6C[0x1BC4 - 0x1B6C];
  /* 0x1BC4 */ be_f32 renderRate;
  /* 0x1BC8 */ be_u32 fsaa;
};
static_assert(offsetof(VisualRender_t, screenW) == 0x1A38);
static_assert(offsetof(VisualRender_t, screenH) == 0x1A3C);
static_assert(offsetof(VisualRender_t, brightness) == 0x1B2C);
static_assert(offsetof(VisualRender_t, screenPosX) == 0x1B44);
static_assert(offsetof(VisualRender_t, screenPosY) == 0x1B48);
static_assert(offsetof(VisualRender_t, safeRate) == 0x1B58);
static_assert(offsetof(VisualRender_t, shadowList) == 0x1B68);
static_assert(offsetof(VisualRender_t, renderRate) == 0x1BC4);
static_assert(offsetof(VisualRender_t, fsaa) == 0x1BC8);

// bdShaderConstantFlush's argument. The range ends before endRegister.
struct ShaderConstantFlush_t {
  /* 0x00 */ be_u32 flags;
  /* 0x04 */ be_u32 startRegister;
  /* 0x08 */ be_u32 endRegister;
  /* 0x0C */ be_u32 data;
};
static_assert(offsetof(ShaderConstantFlush_t, data) == 0x0C);

constexpr u32 kFlushPixelShader = 2;
// g_vWaveParams1 in bd_water_ps.
constexpr u32 kWaveParams1Register = 51;

// bdSetRenderState takes the byte offset of a render state, its index * 4.
constexpr u32 kRsAlphaTestEnable = 24 * 4;
constexpr u32 kRsAlphaRef = 25 * 4;
constexpr f32 kAlphaRefScale = 1.0f / 256.0f;

} // namespace

struct VisualRender::HostState {
  HUDAnchorTable hudAnchors;
  MatrixTrack hudView;
  MatrixTrack hudProj;
  double hudLastCall = 0.0;
  Scratch hudScratch;
};

namespace {

std::optional<VisualRender::HostState> g_host;

// Points anchor at the world point blended at the frame's alpha, moved to
// where the blended camera puts it relative to the live one.
void ProjectBlended(u32 &anchor, bool radius) {
  if (!InterpolationActive())
    return;
  const u32 anchorVa = anchor;
  auto *in = mem::try_at<be_f32>(anchorVa);
  float liveView[16];
  float liveProj[16];
  if (!in || !CameraView::Main().Matrices(liveView, liveProj))
    return;
  float live[4] = {0.0f, 0.0f, 0.0f, 0.0f};
  ReadFloats(in, live, radius ? 4 : 3);
  FrameInterp::Lock lock;
  const double now = FrameTime();
  if (now - g_host->hudLastCall > kHudGapSeconds) {
    g_host->hudView = MatrixTrack{};
    g_host->hudProj = MatrixTrack{};
  }
  g_host->hudLastCall = now;
  HUDAnchor &a = g_host->hudAnchors.ForCall(anchorVa, live,
                                            FrameInterp::Get().Frame(lock));
  float view[16];
  if (g_host->hudView.ServeView(liveView, now, view) || g_host->hudView.cut ||
      FrameInterp::Get().CutThisTick())
    return;
  float proj[16];
  g_host->hudProj.ServeProj(liveProj, now, proj);
  const float sx =
      std::fabs(liveProj[0]) > 1e-6f ? proj[0] / liveProj[0] : 1.0f;
  const float sy =
      std::fabs(liveProj[5]) > 1e-6f ? proj[5] / liveProj[5] : 1.0f;
  switch (a.Advance(live, now)) {
  case Roll::Rolled: {
    const float step = std::sqrt(DistSq(a.prev, a.curr));
    a.cut = a.gauge.Roll(step, a.spacing, false, step > kCutDistance);
    break;
  }
  case Roll::Shared:
    a.cut = false;
    break;
  case Roll::Held:
    break;
  }
  float pos[3];
  if (a.cut)
    std::copy_n(a.curr, 3, pos);
  else
    LerpElements(a.prev, a.curr, a.Alpha(), pos, 3);
  float q[3];
  for (int j = 0; j < 3; ++j)
    q[j] = pos[0] * view[j] + pos[1] * view[4 + j] + pos[2] * view[8 + j] +
           view[12 + j] - liveView[12 + j];
  const float scale[3] = {sx, sy, 1.0f};
  for (int j = 0; j < 3; ++j)
    q[j] = (q[j] + liveView[12 + j]) * scale[j] - liveView[12 + j];
  float out[4];
  for (int i = 0; i < 3; ++i)
    out[i] = q[0] * liveView[4 * i] + q[1] * liveView[4 * i + 1] +
             q[2] * liveView[4 * i + 2];
  out[3] = live[3];
  if (const u32 scratch = g_host->hudScratch.Write(out, 4))
    anchor = scratch;
}

} // namespace

void VisualRender::PruneAnchors(const FrameInterp::Lock &lock) {
  g_host->hudAnchors.BeginFrame(FrameInterp::Get().Frame(lock));
}

void VisualRender::DropAnchors() {
  FrameInterp::Lock lock;
  g_host->hudAnchors = {};
}

f32 VisualRender::SceneRenderScale() {
  const f32 rate = Get().RenderRate();
  return rate > 0.0f ? rate : 1.0f;
}

void VisualRender::Init() {
  gpu::Video::SetMoviePlayingTest(&SofdecPlayer::Playing);
  gpu::Video::SetSparseFrameTest(
      [] { return FrameInterp::Get().SparseFrame(); });
  gpu::Video::SetSceneRenderScaleSource(&SceneRenderScale);
  gpu::Video::SetUpVerticesFilter(&DesignCanvas::FilterUpVertices);
  Events::Subscribe<PostMapLoaded>([](const PostMapLoaded &) {
    VisualObject::AdvanceStageEpoch();
  });
  Events::Subscribe<PreMapUnloaded>([](const PreMapUnloaded &) {
    VisualObject::AdvanceStageEpoch();
  });
}

void VisualRender::AttachTitle() {
  FrameInterp::Lock lock;
  g_host.emplace();
}

void VisualRender::DetachTitle() {
  FrameInterp::Lock lock;
  g_host.reset();
}

VisualRender VisualRender::Get() {
  return VisualRender(mem::global_load(addr::kVisualRender));
}

f32 VisualRender::ScreenW() const {
  const auto *self = Self<VisualRender_t>();
  return self ? static_cast<f32>(self->screenW) : 0.0f;
}

bool VisualRender::SetBrightness(u32 channel, f32 v) {
  if (channel >= kBrightnessChannels)
    return false;
  auto *self = Self<VisualRender_t>();
  if (!self)
    return false;
  self->brightness[channel] = v;
  return true;
}

bool VisualRender::SetScreenPosX(f32 v) {
  auto *self = Self<VisualRender_t>();
  if (!self)
    return false;
  self->screenPosX = v;
  return true;
}

bool VisualRender::SetScreenPosY(f32 v) {
  auto *self = Self<VisualRender_t>();
  if (!self)
    return false;
  self->screenPosY = v;
  return true;
}

bool VisualRender::SetSafeRate(f32 v) {
  auto *self = Self<VisualRender_t>();
  if (!self)
    return false;
  self->safeRate = v;
  return true;
}

bool VisualRender::DrawsShadowList() const {
  const auto *self = Self<VisualRender_t>();
  return self && self->shadowList != 0;
}

f32 VisualRender::RenderRate() const {
  const auto *self = Self<VisualRender_t>();
  return self ? static_cast<f32>(self->renderRate) : 0.0f;
}

bool VisualRender::SetRenderRate(f32 v) {
  auto *self = Self<VisualRender_t>();
  if (!self)
    return false;
  self->renderRate = v;
  return true;
}

bool VisualRender::SetFSAA(bool on) {
  auto *self = Self<VisualRender_t>();
  if (!self)
    return false;
  self->fsaa = on ? 1u : 0u;
  return true;
}

} // namespace bd::engine

// r11 is VisualRender+0x1B78, the Ctrl+F2 SSSCATT debug switch the subsurface
// scattering prepass runs on. The other condition, CameraView+0x678, is 1 from
// CameraView__ctor on and nothing clears it.
REX_MIDASM_HOOK(bdRenderViewSubmitSsScatterHook, (PPCRegister &r11)) {
  if (bd::cvars::SsScatterTable::Get().chara.Get())
    r11.u32 = 1;
}
REX_MIDASM_AT(bdRenderViewSubmitSsScatterHook, kbdRenderViewSubmitSsScatterHook,
              before, r11);

// The engine packs the clear color without clamping, so a channel above 1.0
// wraps modulo 256 in the D3DCOLOR.
REX_MIDASM_HOOK(bdSsScatterClearColorHook,
                (PPCRegister &f29, PPCRegister &f30, PPCRegister &f31)) {
  const auto &settings = bd::cvars::SsScatterTable::Get();
  if (!settings.chara.Get())
    return;
  const f64 backlight = settings.backlight.Get();
  for (PPCRegister *channel : {&f31, &f30, &f29})
    channel->f64 = std::clamp(channel->f64 * backlight, 0.0, 1.0);
}
REX_MIDASM_AT(bdSsScatterClearColorHook, kbdSsScatterClearColorHook, before,
              f29, f30, f31);

REX_MIDASM_HOOK(Visual__UnitNormal__BeginEventHook, ()) {
  bd::engine::g_renderGroups.BeginUnit("Normal");
}
REX_MIDASM_AT(Visual__UnitNormal__BeginEventHook,
              kVisual__UnitNormal__BeginEventHook, before);

REX_MIDASM_HOOK(Visual__UnitShadow__BeginEventHook, ()) {
  bd::engine::g_renderGroups.BeginUnit("Shadow");
}
REX_MIDASM_AT(Visual__UnitShadow__BeginEventHook,
              kVisual__UnitShadow__BeginEventHook, before);

REX_MIDASM_HOOK(Visual__UnitCubeShadowMap__BeginEventHook, ()) {
  bd::engine::g_renderGroups.BeginUnit("CubeShadowMap");
}
REX_MIDASM_AT(Visual__UnitCubeShadowMap__BeginEventHook,
              kVisual__UnitCubeShadowMap__BeginEventHook, before);

REX_MIDASM_HOOK(Visual__UnitReflect__BeginEventHook, ()) {
  bd::engine::g_renderGroups.BeginUnit("Reflect");
}
REX_MIDASM_AT(Visual__UnitReflect__BeginEventHook,
              kVisual__UnitReflect__BeginEventHook, before);

REX_MIDASM_HOOK(Visual__UnitWaterBottom__BeginEventHook, ()) {
  bd::engine::g_renderGroups.BeginUnit("WaterBottom");
}
REX_MIDASM_AT(Visual__UnitWaterBottom__BeginEventHook,
              kVisual__UnitWaterBottom__BeginEventHook, before);

REX_MIDASM_HOOK(Visual__UnitCubeReflect__BeginEventHook, ()) {
  bd::engine::g_renderGroups.BeginUnit("CubeReflect");
}
REX_MIDASM_AT(Visual__UnitCubeReflect__BeginEventHook,
              kVisual__UnitCubeReflect__BeginEventHook, before);

REX_MIDASM_HOOK(Visual__UnitSsScatter__BeginEventHook, ()) {
  bd::engine::g_renderGroups.BeginUnit("SsScatter");
}
REX_MIDASM_AT(Visual__UnitSsScatter__BeginEventHook,
              kVisual__UnitSsScatter__BeginEventHook, before);

REX_MIDASM_HOOK(Visual__UnitFresco__BeginEventHook, ()) {
  bd::engine::g_renderGroups.BeginUnit("Fresco");
}
REX_MIDASM_AT(Visual__UnitFresco__BeginEventHook,
              kVisual__UnitFresco__BeginEventHook, before);

REX_MIDASM_HOOK(Visual__UnitDoor__BeginEventHook, ()) {
  bd::engine::g_renderGroups.BeginUnit("Door");
}
REX_MIDASM_AT(Visual__UnitDoor__BeginEventHook,
              kVisual__UnitDoor__BeginEventHook, before);

// r30 is the unit, after its depth resolve and before its color resolve.
REX_MIDASM_HOOK(Visual__UnitNormal__EndAOHook, (u32 unit)) {
  bd::engine::DrawMainViewAO(unit);
}
REX_MIDASM_AT(Visual__UnitNormal__EndAOHook, kVisual__UnitNormal__EndAOHook,
              before, r30);

// Every unit's vf05 runs from here, as the tail call on the flushed unit.
REX_DETOUR(bdShaderSystemFlush, u32, (u32 unit)) {
  bd::engine::g_renderGroups.EndStage();
  const u32 result = original(unit);
  bd::engine::g_renderGroups.EndUnit();
  return result;
}

// r4 is the stage id of the render list node.
REX_MIDASM_HOOK(bdSceneSubmitRenderListStageHook, (u32 stage)) {
  bd::engine::g_renderGroups.BeginStage(stage);
}
REX_MIDASM_AT(bdSceneSubmitRenderListStageHook,
              kbdSceneSubmitRenderListStageHook, before, r4);

// The slot array holds the one posteffect_manager, and r3 is the slot object
// whose vf00 the bctrl calls.
REX_MIDASM_HOOK(bdEffectSlotArrayApplyBeginHook, (u32 effect)) {
  if (bd::gpu::Video::EventsEnabled())
    bd::gpu::Video::BeginEvent(bd::engine::PostEffectName(effect));
}
REX_MIDASM_AT(bdEffectSlotArrayApplyBeginHook, kbdEffectSlotArrayApplyBeginHook,
              before, r3);

REX_MIDASM_HOOK(bdEffectSlotArrayApplyEndHook, ()) {
  bd::gpu::Video::EndEvent();
}
REX_MIDASM_AT(bdEffectSlotArrayApplyEndHook, kbdEffectSlotArrayApplyEndHook,
              before);

// The two helpers that run one mcl::pe_processor (a post filter) on a target,
// called by posteffect_manager::Render and UnitSsScatter vf05.
REX_MIDASM_HOOK(PeProcessorBeginHook, (u32 effect)) {
  if (bd::gpu::Video::EventsEnabled())
    bd::gpu::Video::BeginEvent(bd::engine::PostEffectName(effect));
}
REX_MIDASM_AT(PeProcessorBeginHook, kPeProcessorBeginHook_1, before, r3);
REX_MIDASM_AT(PeProcessorBeginHook, kPeProcessorBeginHook_2, before, r3);

REX_MIDASM_HOOK(PeProcessorEndHook, ()) { bd::gpu::Video::EndEvent(); }
REX_MIDASM_AT(PeProcessorEndHook, kPeProcessorEndHook_1, before);
REX_MIDASM_AT(PeProcessorEndHook, kPeProcessorEndHook_2, before);

REX_DETOUR(bdWorldToScreenPos3, void,
           (u32 arg0, u32 arg1, u32 out, u32 in)) {
  bd::engine::ProjectBlended(in, false);
  original(arg0, arg1, out, in);
}

REX_DETOUR(bdWorldToScreenPos4, void,
           (u32 arg0, u32 arg1, u32 out, u32 in)) {
  bd::engine::ProjectBlended(in, true);
  original(arg0, arg1, out, in);
}

REX_MIDASM_HOOK(bdSceneRenderScaleHook, (u32 renderVA)) {
  bd::engine::VisualRender render(renderVA);
  const f32 rate = static_cast<f32>(bd::cvars::Get().supersampling.Get());
  if (render.RenderRate() != rate)
    render.SetRenderRate(rate);
  render.SetFSAA(bd::cvars::Get().msaa.Get() > 0);
}
REX_MIDASM_AT(bdSceneRenderScaleHook, kbdSceneRenderScaleHook_1, after, r31);
REX_MIDASM_AT(bdSceneRenderScaleHook, kbdSceneRenderScaleHook_2, before, r31);

namespace {

// BD builds the scanout ramp as pow(sqrt(x), (2 - sub) * mul).
void bdBuildGammaRampLUT_hook(MappedF32 sub, MappedF32 mul) {
  if (!sub || !mul)
    return;
  const be_f32 *s = sub;
  const be_f32 *m = mul;
  float g = 0.0f;
  for (int ch = 0; ch < 3; ++ch) {
    g += (2.0f - s[ch]) * m[ch];
  }
  bd::gpu::Video::SetGammaExponent(g / 6.0f);
}

} // namespace

REX_HOOK(bdBuildGammaRampLUT, bdBuildGammaRampLUT_hook);

REX_MIDASM_BRANCH(bdSceneTilingSuppressHook, ()) { return true; }
REX_MIDASM_AT(bdSceneTilingSuppressHook, kbdSceneTilingSuppressHook, before,
              kbdSceneTilingSuppressHook_Target);

// The fountain water object authors c51.w = 1000 and bd_water_ps computes
// color = 2*c51.w*lit, so a glint reaches ~5748 HDR. 1.0 matches the milder
// sibling water object.
REX_MIDASM_HOOK(bdWaterSpecIntensityClampHook,
                (const bd::engine::ShaderConstantFlush_t *d)) {
  constexpr f32 kCeiling = 1.0f;
  if (!d)
    return;
  if ((static_cast<u32>(d->flags) & bd::engine::kFlushPixelShader) == 0)
    return;
  const u32 startReg = d->startRegister;
  const u32 endReg = d->endRegister;
  if (startReg > bd::engine::kWaveParams1Register ||
      endReg <= bd::engine::kWaveParams1Register)
    return;
  const u32 data = d->data;
  if (!data)
    return;
  auto *c = bd::mem::at<bd::engine::ShaderConstant_t>(
      data + (bd::engine::kWaveParams1Register - startReg) *
                 static_cast<u32>(sizeof(bd::engine::ShaderConstant_t)));
  if (c && static_cast<f32>(c->w) > kCeiling)
    c->w = kCeiling;
}
REX_MIDASM_AT(bdWaterSpecIntensityClampHook, kbdWaterSpecIntensityClampHook_1,
              before, r3);
REX_MIDASM_AT(bdWaterSpecIntensityClampHook, kbdWaterSpecIntensityClampHook_2,
              before, r3);

// The game writes nearly every render state through bdSetRenderState. The
// per-state setters are reached through the dispatch table at 0x82751D68. Five
// are also called directly: ClipPlaneEnable, ColorWriteEnable, HalfPixelOffset,
// PresentInterval and PresentImmediateThreshold.
void bdSetRenderState_hook(u32 offset, u32 value) {
  if (offset == bd::engine::kRsAlphaTestEnable) {
    bd::gpu::Video::SetAlphaTestMode(value != 0);
  } else if (offset == bd::engine::kRsAlphaRef) {
    bd::gpu::Video::SetAlphaThreshold(static_cast<f32>(value) *
                                      bd::engine::kAlphaRefScale);
  }
  // The engine function skips a value the cache already holds.
  const auto *cached = bd::mem::at<const be_u32>(
      bd::gpu::addr::kRenderStateCache + offset);
  if (cached && u32(*cached) == value)
    return;
  if (offset == bd::gpu::kRsColorWriteEnable)
    bd::gpu::Video::SetColorWriteOverride(-1);
  SetRenderStateUncached(offset, value);
}
REX_HOOK(bdSetRenderState, bdSetRenderState_hook);

// Visual__UnitNormal__End restores 0xF through this setter without going
// through bdSetRenderState, so the cache keeps the 7 Begin wrote while the
// device holds 0xF. The next bdSetRenderState of that same 7 is skipped on the
// console, so the cache is left alone and the device value rides as an
// override.
REX_DETOUR(D3DDevice_SetRenderState_ColorWriteEnable, void,
           (u32 device, u32 value)) {
  original(device, value);
  bd::gpu::Video::SetColorWriteOverride(static_cast<i32>(value));
}

// SAFE/RATE under the Mindows RENDER>DEBUG tree, the f32 scale of the guide box
// the renderer draws when SAFE/DISP is on. Stock 0.9 is the CRT overscan
// margin, which hides nothing on a display that shows the whole frame.
constexpr f32 kSafeAreaRate = 0.99f;

REX_DETOUR(VisualRender__ctor, u32, (u32 self)) {
  const u32 result = original(self);
  if (self)
    bd::engine::VisualRender(self).SetSafeRate(kSafeAreaRate);
  return result;
}

