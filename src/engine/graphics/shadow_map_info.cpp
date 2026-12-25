/**
 * @file    engine/graphics/shadow_map_info.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "engine/graphics/shadow_map_info.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <optional>
#include <unordered_map>

#include <rex/ppc/context.h>
#include <rex/ppc/hook.h>
#include <rex/ppc/midasm.h>
#include <rex/setting.h>
#include <rex/types.h>

#include "core/cvar_table.h"
#include "core/mem.h"
#include "core/settings.h"
#include "engine/events.h"
#include "engine/graphics/camera_view.h"
#include "engine/graphics/visual_render.h"
#include "engine/iss/iss_event.h"
#include "engine/state_layout.h"
#include "gpu/gpu.h"

// The sun shadow unit's three steps, run again for the near map. BeginFrame
// runs the unit's vf03 (target, light camera), SubmitRenderList draws a list
// through it, and Flush runs vf05 (resolve into ShadowMapInfo::texture).
REX_IMPORT(__imp__bdShaderSystemBeginFrame, ShaderSystemBeginFrame,
           void(u32, u32));
REX_IMPORT(__imp__bdSceneNodeSubmitRenderList, SceneNodeSubmitRenderList,
           void(u32, u32));
REX_IMPORT(bdShaderSystemFlush, ShaderSystemFlush, u32(u32));
// The hooked creation, so the texture gets its host resource.
REX_IMPORT(D3DDevice_CreateTexture, CreateTexture,
           u32(u32, u32, u32, u32, u32, u32, u32, u32));

namespace bd::engine {

namespace {

// Visual__BuildLightViewProjMatrix's cull frustum, cached per pass for the
// frame.
struct CullCacheEntry_t {
  be_u32 built;
  be_f32 planes[13];
};
REX_STATIC_ASSERT_SIZE(CullCacheEntry_t, 56);

// The active camera bdBuildViewMatrix and the shadow unit set, from the shader
// eye through the cull planes built from the view and projection.
struct ActiveCamera_t {
  u8 bytes[0x134];
};

} // namespace

namespace addr {
REX_GUEST_GLOBAL((CullCacheEntry_t[2]), kCullCache, 0x82DD7F38);
} // namespace addr

namespace {

// The sun shadow pass in the cull cache, bdShaderSystemBeginFrame and
// CameraViewParams::renderList.
constexpr u32 kSunShadowCullPass = 1;
constexpr u32 kSunShadowPassMode = 1;
constexpr u32 kSunShadowList = 2;
constexpr u32 kFocusObjectMode = 2;
// vf08's format and type for the sun map texture.
constexpr u32 kShadowTextureFormat = 0x2D200196;
constexpr u32 kShadowTextureType = 3;
// The game's own map is 1024 texels over one reach (Shadow Quality 1x).
constexpr f64 kGameShadowTexels = 1024.0;
// The part of the near map, from its edge, where it fades into the far map.
constexpr f32 kNearBand = 0.1f;
// BD's coverage follows the camera's distance from its look-at point, or below
// 1.5 units the distance to where the view ray meets the ground. In play it
// wobbles by under 1%, but right after a load the camera has not settled and
// the first value can be a fraction of the usual one, which would hold a tiny
// map for the whole stage.
constexpr f64 kCoverageRecapture = 0.10;

// What the stabilization holds for one shadow camera in one render view: BD's
// coverage and view, and the center that view was built around. BD rebuilds
// the sun camera for every view around that view's own focus (a dialogue's
// close-up next to the field view), so each view holds its own. They are
// taken from the first build after a stage load, an event scene or a setting
// change, and again when BD's coverage moves from the held value by more than
// kCoverageRecapture.
struct Hold {
  bool enabled = false;
  f64 distance = 0;
  bool hasCoverage = false;
  f64 coverage = 0;
  bool hasView = false;
  f32 view[16]{};
  f32 anchor[3]{};
  // The shadow light follows the camera's zone, and a zone change swaps in
  // another sun, so new angles take a new view.
  f32 angles[2]{};
  // Set by the coverage hook, which only the sun branch of the builder runs.
  bool sunBuild = false;
};

// Game memory copied out and back, so the near pass leaves no trace.
template <class T> struct Snapshot {
  u32 va = 0;
  T value{};
  bool Take(u32 address) {
    const auto *src = mem::try_at<const T>(address);
    if (!src || !mem::readable(address, sizeof(T)))
      return false;
    va = address;
    std::memcpy(&value, src, sizeof(T));
    return true;
  }
  void Put() const {
    if (auto *dst = mem::try_at<T>(va))
      std::memcpy(dst, &value, sizeof(T));
  }
};

using Matrix = std::array<f64, 16>;

Matrix ViewProjection(const be_f32 *view, const be_f32 *projection) {
  Matrix m{};
  for (int r = 0; r < 4; ++r)
    for (int c = 0; c < 4; ++c) {
      f64 sum = 0.0;
      for (int k = 0; k < 4; ++k)
        sum += static_cast<f64>(view[r * 4 + k]) * projection[k * 4 + c];
      m[r * 4 + c] = sum;
    }
  return m;
}

// The near map's clip coordinates as the far map's times scale plus offset,
// per axis. Both maps are orthographic with the same rotation and depth range,
// so each world axis maps through both with one ratio. False when they do not.
bool NearFromFar(const Matrix &farMap, const Matrix &nearMap, f64 scale[3],
                 f64 offset[3]) {
  for (int r = 0; r < 3; ++r)
    if (std::abs(farMap[r * 4 + 3]) > 1e-6 || std::abs(nearMap[r * 4 + 3]) > 1e-6)
      return false;
  for (int c = 0; c < 3; ++c) {
    int pivot = 0;
    for (int r = 1; r < 3; ++r)
      if (std::abs(farMap[r * 4 + c]) > std::abs(farMap[pivot * 4 + c]))
        pivot = r;
    const f64 base = farMap[pivot * 4 + c];
    if (std::abs(base) < 1e-12)
      return false;
    scale[c] = nearMap[pivot * 4 + c] / base;
    f64 magnitude = 0.0;
    for (int r = 0; r < 3; ++r)
      magnitude = std::max(magnitude, std::abs(nearMap[r * 4 + c]));
    for (int r = 0; r < 3; ++r)
      if (std::abs(nearMap[r * 4 + c] - scale[c] * farMap[r * 4 + c]) >
          1e-4 * magnitude)
        return false;
    offset[c] = nearMap[12 + c] - scale[c] * farMap[12 + c];
  }
  return true;
}

// The near map's held view turned to the far map's rotation. BD builds each
// rotation from the sun angles, but around its own center, so the two carry
// different float rounding and NearFromFar can reject them until the next
// recapture. With one rotation the maps differ only by center and coverage.
// The near anchor keeps the view-space position the near view gave it.
void AlignRotation(Hold &nearHold, const Hold &farHold) {
  f64 anchor[3];
  for (int j = 0; j < 3; ++j) {
    anchor[j] = nearHold.view[12 + j];
    for (int i = 0; i < 3; ++i)
      anchor[j] += static_cast<f64>(nearHold.anchor[i]) * nearHold.view[4 * i + j];
  }
  for (int i = 0; i < 12; ++i)
    nearHold.view[i] = farHold.view[i];
  for (int j = 0; j < 3; ++j) {
    f64 t = anchor[j];
    for (int i = 0; i < 3; ++i)
      t -= static_cast<f64>(nearHold.anchor[i]) * farHold.view[4 * i + j];
    nearHold.view[12 + j] = static_cast<f32>(t);
  }
}

} // namespace

struct ShadowMapInfo::HostState {
  // Kept by the settings watch and read by the render thread.
  std::atomic<i32> dimension{0};
  std::atomic<EnhancedShadows> nearLevel{EnhancedShadows::Off};
  std::atomic<f64> nearReach{1.0};
  std::atomic<f64> distance{1.0};
  rex::ScopeGuard watch;
  // Bumped on stage load and unload.
  std::atomic<u32> stageEpoch{0};

  // The render thread's from here.
  std::unordered_map<u64, Hold> holds;
  u32 holdsEpoch = 0;
  bool nearPass = false;
  bool stabilized = false;
  bool nearPublished = false;
  u32 nearTexture = 0;
  Snapshot<ShadowMapInfo_t> info;
  Snapshot<CullCacheEntry_t> cull;
  Snapshot<ActiveCamera_t> active;

  void ApplySettings(i32 chosen, i32 newDimension, f64 newDistance);
  // Event scenes keep BD's coverage.
  f64 FarDistance() const;
  // Never more than the far map's.
  f64 NearDistance() const;
  Hold &HoldFor(u32 camera, bool nearMap);
  // This view's far hold, without creating one.
  const Hold *FarHold(u32 camera) const;
  void FollowCenter(const Hold &hold, ShadowMapInfo_t &shadow) const;
  void Coverage(f64 &coverage, u32 camera);
  void Stabilize(u32 camera);
  u32 NearTexture();
  void DrawNear(u32 unit);
};

namespace {
std::optional<ShadowMapInfo::HostState> g_host;
} // namespace

// The near map has the far map's texels and a texel the level's sharpness
// times smaller than Shadow Quality 1x, so its reach grows with Shadow Quality.
void ShadowMapInfo::HostState::ApplySettings(i32 chosen, i32 newDimension,
                                             f64 newDistance) {
  const EnhancedShadows level = EffectiveEnhancedShadows(
      static_cast<EnhancedShadows>(chosen), newDimension);
  dimension = newDimension;
  nearLevel = level;
  nearReach = newDimension /
              (kGameShadowTexels * EnhancedShadowsSharpness(level));
  distance = newDistance;
}

f64 ShadowMapInfo::HostState::FarDistance() const {
  return IssEvent::LiveCount() > 0 ? 1.0 : distance.load();
}

f64 ShadowMapInfo::HostState::NearDistance() const {
  return std::min(nearReach.load(), FarDistance());
}

Hold &ShadowMapInfo::HostState::HoldFor(u32 camera, bool nearMap) {
  const u32 epoch = stageEpoch.load(std::memory_order_relaxed);
  if (holdsEpoch != epoch) {
    holdsEpoch = epoch;
    holds.clear();
  }
  const u64 view = CameraViewParams::SubmittingView();
  // The camera is 4-byte aligned, so bit 0 keys the near map's hold.
  Hold &hold = holds[(view << 32) | camera | (nearMap ? 1u : 0u)];
  // Event scenes keep BD's own shadow framing, as they keep its coverage.
  const bool enabled = IssEvent::LiveCount() == 0;
  const f64 want = nearMap ? NearDistance() : FarDistance();
  if (hold.enabled != enabled || hold.distance != want) {
    hold = {};
    hold.enabled = enabled;
    hold.distance = want;
  }
  return hold;
}

const Hold *ShadowMapInfo::HostState::FarHold(u32 camera) const {
  const u64 view = CameraViewParams::SubmittingView();
  const auto it = holds.find((view << 32) | camera);
  return it != holds.end() ? &it->second : nullptr;
}

// Keeps the held rotation and moves the view with BD's center. The view is
// row-vector, so a world delta d moves view space by d * R. The sun projection
// is orthographic, so a move of whole texels in x and y renders the same map
// one texel over and receivers sample the world where they did.
void ShadowMapInfo::HostState::FollowCenter(const Hold &hold,
                                            ShadowMapInfo_t &shadow) const {
  f64 shift[3]{};
  for (int i = 0; i < 3; ++i) {
    const f64 delta = static_cast<f64>(hold.anchor[i]) - shadow.center[i];
    for (int j = 0; j < 3; ++j)
      shift[j] += delta * hold.view[4 * i + j];
  }
  for (int i = 0; i < 12; ++i)
    shadow.view[i] = hold.view[i];
  shadow.view[14] = static_cast<f32>(hold.view[14] + shift[2]);
  shadow.view[15] = hold.view[15];

  const i32 texels = dimension.load();
  for (int axis = 0; axis < 2; ++axis) {
    f64 move = shift[axis];
    const f64 scale = shadow.projection[axis * 5];
    if (scale != 0.0) {
      const f64 pitch = std::abs(2.0 * shadow.projection[15] / (texels * scale));
      if (std::isfinite(pitch) && pitch > 1e-8)
        move = std::round(move / pitch) * pitch;
    }
    shadow.view[12 + axis] = static_cast<f32>(hold.view[12 + axis] + move);
  }
}

// coverage is the sun frustum's scale. BD's curve saturates at 1, a
// half-extent of 512 times the scene's ShadowFovk world units, so the Shadow
// Distance setting widens it. Outside
// event scenes the value is held so the texel size stays fixed, and a larger
// change takes a new coverage and view together, so the texel grid the view
// snaps to matches the new size.
void ShadowMapInfo::HostState::Coverage(f64 &coverage, u32 camera) {
  Hold &hold = HoldFor(camera, nearPass);
  if (hold.distance != 1.0)
    coverage *= hold.distance;
  // Mode 2 aims the map at an object from a point of BD's own choosing and is
  // left as BD built it.
  const auto *shadow = mem::try_at<const ShadowMapInfo_t>(camera);
  if (!hold.enabled || !shadow ||
      (shadow->focusMode == kFocusObjectMode && shadow->focusObject != 0))
    return;
  hold.sunBuild = true;
  if (!hold.hasCoverage ||
      std::abs(coverage - hold.coverage) > kCoverageRecapture * hold.coverage) {
    hold.coverage = coverage;
    hold.hasCoverage = true;
    hold.hasView = false;
  }
  coverage = hold.coverage;
}

// Both view builders have written the view. BD centers it on a point that
// slides with the camera, so edges shimmer as the map moves by fractions of a
// texel. The held view moved to BD's center in whole texels replaces it before
// the game projects anything through it.
void ShadowMapInfo::HostState::Stabilize(u32 camera) {
  // The far map's build decides what the receivers and the interpolation see.
  // The near pass is put back to it afterwards.
  const bool farSun = camera == addr::kProjectorMapInfos && !nearPass;
  Hold &hold = HoldFor(camera, nearPass);
  const bool sunBuild = hold.sunBuild;
  hold.sunBuild = false;
  if (farSun) {
    stabilized = false;
    const f64 reach = std::clamp(FarDistance(), 1.0, kMaxShadowDistance);
    const f64 texels = std::max(512, dimension.load());
    gpu::Video::SetShadowPcfScale(
        static_cast<f32>(std::max(1.0 / reach, kGameShadowTexels / texels)));
    // A view without a near pass must not sample the last view's near map.
    if (nearPublished) {
      gpu::Video::SetSunShadowNear({});
      nearPublished = false;
    }
  }
  auto *shadow = mem::try_at<ShadowMapInfo_t>(camera);
  if (!hold.enabled || !sunBuild || !shadow)
    return;
  if (hold.hasView && (hold.angles[0] != shadow->sunAngles[0] ||
                       hold.angles[1] != shadow->sunAngles[1]))
    hold.hasView = false;
  if (!hold.hasView) {
    std::copy_n(shadow->view, 16, hold.view);
    std::copy_n(shadow->center, 3, hold.anchor);
    std::copy_n(shadow->sunAngles, 2, hold.angles);
    hold.hasView = true;
  }
  // The near pass runs after this view's far build, whose hold has the
  // rotation the far map was just drawn with. Without one (no far build yet,
  // or another sun) the near view keeps its own.
  const Hold *farHold = nearPass ? FarHold(camera) : nullptr;
  if (farHold && farHold->enabled && farHold->hasView &&
      farHold->angles[0] == hold.angles[0] &&
      farHold->angles[1] == hold.angles[1]) {
    Hold aligned = hold;
    AlignRotation(aligned, *farHold);
    FollowCenter(aligned, *shadow);
  } else {
    FollowCenter(hold, *shadow);
  }
  if (farSun)
    stabilized = true;
}

// Exempt from the render scale like the far map's texture. The resize hook
// keeps it at the Shadow Quality size, as it does the far one.
u32 ShadowMapInfo::HostState::NearTexture() {
  if (!nearTexture) {
    const u32 texels = static_cast<u32>(dimension.load());
    gpu::SurfaceRegistry::ExemptNext(texels, texels);
    nearTexture = CreateTexture(texels, texels, 1, 1, 0, kShadowTextureFormat,
                                0, kShadowTextureType);
  }
  return nearTexture;
}

// After the sun pass's Flush, with its unit still built: run the unit again
// into the near texture with a smaller held camera, then put the shadow
// camera, the active camera and the cull cache back as the far pass left
// them, so every later pass and receiver sees the far map.
void ShadowMapInfo::HostState::DrawNear(u32 unit) {
  if (nearLevel.load() == EnhancedShadows::Off || !stabilized)
    return;
  const f64 farDistance = FarDistance();
  const f64 nearDistance = NearDistance();
  // A near map as wide as the far one would only draw it twice.
  if (nearDistance >= farDistance)
    return;
  const auto *params = mem::try_at<const CameraViewParams_t>(
      CameraViewParams::SubmittingView());
  const VisualRender render = VisualRender::Get();
  if (!params || !render)
    return;
  const u32 texture = NearTexture();
  if (!texture)
    return;
  const u32 cullEntry = addr::kCullCache.GetAddress() +
                        kSunShadowCullPass * sizeof(CullCacheEntry_t);
  if (!info.Take(addr::kProjectorMapInfos) || !cull.Take(cullEntry) ||
      !active.Take(addr::kShaderEye.GetAddress()))
    return;

  auto *shadow = mem::try_at<ShadowMapInfo_t>(addr::kProjectorMapInfos);
  auto *cached = mem::try_at<CullCacheEntry_t>(cullEntry);
  shadow->texture = texture;
  cached->built = 0;
  // The push from the look-at point is sized for the far map and can outrun the
  // near map's half-width. Scaled by the near map's size, it sits where the
  // far map's sits relative to its own.
  shadow->centerShiftK =
      static_cast<f32>(shadow->centerShiftK * (nearDistance / farDistance));

  nearPass = true;
  gpu::Video::BeginSunShadowNearPass(texture);
  ShaderSystemBeginFrame(unit, kSunShadowPassMode);
  if (render.DrawsShadowList())
    SceneNodeSubmitRenderList(unit,
                              static_cast<u32>(params->renderList[kSunShadowList]));
  ShaderSystemFlush(unit);
  gpu::Video::EndSunShadowNearPass();
  nearPass = false;

  // The far camera is still in the saved copy, the near one in the object.
  f64 scale[3];
  f64 offset[3];
  if (NearFromFar(ViewProjection(info.value.view, info.value.projection),
                  ViewProjection(shadow->view, shadow->projection), scale,
                  offset)) {
    // Receivers take u = x / 2 + 1/2 and v = 1/2 - y / 2 from clip space.
    gpu::Video::SunShadowNear nearMap;
    nearMap.texture = texture;
    nearMap.uv[0] = static_cast<f32>(scale[0]);
    nearMap.uv[1] = static_cast<f32>(scale[1]);
    nearMap.uv[2] = static_cast<f32>(0.5 * (1.0 - scale[0]) + 0.5 * offset[0]);
    nearMap.uv[3] = static_cast<f32>(0.5 * (1.0 - scale[1]) - 0.5 * offset[1]);
    nearMap.depth[0] = static_cast<f32>(scale[2]);
    nearMap.depth[1] = static_cast<f32>(offset[2]);
    nearMap.band = kNearBand;
    gpu::Video::SetSunShadowNear(nearMap);
    nearPublished = true;
  }

  info.Put();
  cull.Put();
  active.Put();
}

ShadowMapInfo ShadowMapInfo::Sun() {
  return ShadowMapInfo(addr::kProjectorMapInfos);
}

bool ShadowMapInfo::Stabilized() { return g_host && g_host->stabilized; }

void ShadowMapInfo::Init() {
  const auto invalidate = [] {
    if (g_host)
      g_host->stageEpoch.fetch_add(1, std::memory_order_relaxed);
  };
  Events::Subscribe<PostMapLoaded>(
      [invalidate](const PostMapLoaded &) { invalidate(); });
  Events::Subscribe<PreMapUnloaded>(
      [invalidate](const PreMapUnloaded &) { invalidate(); });
}

void ShadowMapInfo::AttachTitle() {
  g_host.emplace();
  auto &c = cvars::Get();
  g_host->watch = rex::Bind(
      [state = &*g_host](const i32 &chosen, const i32 &dimension,
                         const f64 &distance) {
        state->ApplySettings(chosen, dimension, distance);
      },
      c.enhanced_shadows, c.shadow_dimension, c.shadow_distance);
}

void ShadowMapInfo::DetachTitle() { g_host.reset(); }

} // namespace bd::engine

REX_MIDASM_HOOK(bdShadowCoverageScaleHook, (PPCRegister & f1, u32 camera)) {
  if (bd::engine::g_host)
    bd::engine::g_host->Coverage(f1.f64, camera);
}
REX_MIDASM_AT(bdShadowCoverageScaleHook, kbdShadowCoverageScaleHook, before,
              f1, r31);

REX_MIDASM_HOOK(bdShadowStabilizeHook, (u32 camera)) {
  if (bd::engine::g_host)
    bd::engine::g_host->Stabilize(camera);
}
REX_MIDASM_AT(bdShadowStabilizeHook, kbdShadowStabilizeHook, before, r9);

// r3 is the sun pass's unit, which bdRenderViewSubmit builds on its stack.
REX_MIDASM_HOOK(bdShadowNearPassHook, (u32 unit)) {
  if (bd::engine::g_host)
    bd::engine::g_host->DrawNear(unit);
}
REX_MIDASM_AT(bdShadowNearPassHook, kbdShadowNearPassHook, after, r3);

// The far map's texture, and the near map's during its pass, follow the Shadow
// Quality size. The light frustum is world-space and receivers sample by UV,
// so a larger map is finer.
REX_MIDASM_HOOK(bdShadowMapTextureResizeHook,
                (bd::engine::ShadowMapInfo_t * info)) {
  if (!info || !bd::engine::g_host)
    return;
  auto *texture = bd::gpu::HostResourceHeap::FromGuest<bd::gpu::GuestTexture>(
      static_cast<u32>(info->texture));
  if (!texture)
    return;
  const u32 d = static_cast<u32>(bd::engine::g_host->dimension.load());
  texture->Resize(d, d);
}
REX_MIDASM_AT(bdShadowMapTextureResizeHook, kbdShadowMapTextureResizeHook,
              before, r31);

REX_MIDASM_HOOK(bdShadowResolutionScaleHook,
                (PPCRegister &r3, PPCRegister &r4)) {
  const u32 d = static_cast<u32>(bd::cvars::Get().shadow_dimension.Get());
  r3.u32 = d;
  r4.u32 = d;
  bd::gpu::SurfaceRegistry::ExemptNext(d, d);
}
REX_MIDASM_AT(bdShadowResolutionScaleHook, kbdShadowResolutionScaleHook_1,
              before, r3, r4);
REX_MIDASM_AT(bdShadowResolutionScaleHook, kbdShadowResolutionScaleHook_2,
              before, r3, r4);

// The cube shadow depth surface is created at its own size.
REX_MIDASM_HOOK(bdShadowTargetExemptHook, (u32 width, u32 height)) {
  bd::gpu::SurfaceRegistry::ExemptNext(width, height);
}
REX_MIDASM_AT(bdShadowTargetExemptHook, kbdShadowTargetExemptHook, before, r3,
              r4);
