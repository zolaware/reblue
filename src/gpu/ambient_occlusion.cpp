/**
 * @file    gpu/ambient_occlusion.cpp
 * @brief   Screen space ambient occlusion: the occlusion term from the scene
 *          depth, two blurs, and the composite onto the bound target.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "gpu/frame.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <mutex>

#include <rex/utility.h>

#include "core/cvar_table.h"
#include "core/logging.h"
#include "gpu/backend.h"
#include "gpu/format.h"
#include "gpu/host_heap.h"
#include "gpu/nri_interface.h"
#include "gpu/output.h"

#if defined(REBLUE_D3D12)
#include "src/gpu/shaders/hlsl/ao_blur_ps.hlsl.dxil.h"
#include "src/gpu/shaders/hlsl/ao_composite_ps.hlsl.dxil.h"
#include "src/gpu/shaders/hlsl/ao_occlusion_ps.hlsl.dxil.h"
#include "src/gpu/shaders/hlsl/gtao_occlusion_ps.hlsl.dxil.h"
#else
#include "src/gpu/shaders/hlsl/ao_blur_ps.hlsl.spirv.h"
#include "src/gpu/shaders/hlsl/ao_composite_ps.hlsl.spirv.h"
#include "src/gpu/shaders/hlsl/ao_occlusion_ps.hlsl.spirv.h"
#include "src/gpu/shaders/hlsl/gtao_occlusion_ps.hlsl.spirv.h"
#endif

namespace bd::gpu {

namespace {

// Matches AOPushConstants in ao_common.hlsli.
struct AOPushConstants {
  u32 depthDescriptorIndex;
  u32 occlusionDescriptorIndex;
  f32 params[12];
  u32 quality;
  u32 flags;
};
REX_STATIC_ASSERT_SIZE(AOPushConstants, kCopyPushConstantBlockSize);

// AOPushConstants::flags bits, as in ao_common.hlsli.
constexpr u32 kAOFlagFullResolution = 1u << 0;
constexpr u32 kAOFlagSecondBlur = 1u << 1;

constexpr nri::Format kAOFormat = nri::Format::R8_UNORM;

// AOPushConstants::params indices. Linear view depth is m43 / (d + m33).
constexpr u32 kAOParamProjectionM11 = 0;
constexpr u32 kAOParamProjectionM22 = 1;
constexpr u32 kAOParamProjectionM33 = 2;
constexpr u32 kAOParamProjectionM43 = 3;
constexpr u32 kAOParamInverseDepthWidth = 4;
constexpr u32 kAOParamInverseDepthHeight = 5;
constexpr u32 kAOParamInverseOcclusionWidth = 6;
constexpr u32 kAOParamInverseOcclusionHeight = 7;
constexpr u32 kAOParamRadius = 8;
constexpr u32 kAOParamStrength = 9;
constexpr u32 kAOParamFadeStart = 10;
constexpr u32 kAOParamFadeEnd = 11;

// D3DX matrix elements in a row major float[16].
constexpr u32 kProjection11 = 0;
constexpr u32 kProjection22 = 5;
constexpr u32 kProjection33 = 10;
constexpr u32 kProjection34 = 11;
constexpr u32 kProjection43 = 14;

// A right handed D3DX perspective projection carries -1 in _34. An orthographic
// one carries 0, and its depth is not view distance.
constexpr f32 kPerspectiveW = -1.0f;
constexpr f32 kPerspectiveWTolerance = 1.0e-3f;

// Shortest fade band, in view distance. smoothstep over an empty band is
// undefined.
constexpr f32 kMinFadeBand = 1.0e-3f;

struct AOScratch {
  std::unique_ptr<GuestTexture> occlusion;
  std::unique_ptr<GuestTexture> blur;
  u32 width = 0;
  u32 height = 0;
  u32 generation = 0;
  // A failed target or pipeline is retried only after the size or the
  // generation changes.
  bool failed = false;
  bool gtao_failed = false;
};

// Leaked like VideoState. A static that holds GPU objects at exit aborts.
AOScratch &ao_scratch() {
  static AOScratch &a = *new AOScratch;
  return a;
}

bool GetOrCreateAOScratchLocked(u32 width, u32 height) {
  auto &cache = ao_scratch();
  const u32 generation = Output::Generation();
  if (generation != cache.generation || width != cache.width ||
      height != cache.height) {
    GuestTexture::RetireLocked(cache.occlusion);
    GuestTexture::RetireLocked(cache.blur);
    cache.width = width;
    cache.height = height;
    cache.generation = generation;
    cache.failed = false;
    cache.gtao_failed = false;
  }
  if (cache.failed)
    return false;
  if (!cache.occlusion)
    cache.occlusion = GuestTexture::CreateScratchLocked(
        width, height, kAOFormat, "ao-occlusion");
  if (!cache.blur)
    cache.blur =
        GuestTexture::CreateScratchLocked(width, height, kAOFormat, "ao-blur");
  cache.failed = !cache.occlusion || !cache.blur;
  return !cache.failed;
}

} // namespace

void Video::DrawAmbientOcclusion(u32 depth_texture_va, const f32 *projection) {
  auto &settings = ::bd::cvars::AOTable::Get();
  if (!::bd::cvars::Get().ambient_occlusion.Get() || !projection)
    return;
  const f64 strength = settings.strength.Get();
  const f64 radius = settings.radius.Get();
  if (!(strength > 0.0) || !(radius > 0.0))
    return;

  const f32 m11 = projection[kProjection11];
  const f32 m22 = projection[kProjection22];
  const f32 m33 = projection[kProjection33];
  const f32 m43 = projection[kProjection43];
  if (!(std::fabs(projection[kProjection34] - kPerspectiveW) <=
        kPerspectiveWTolerance) ||
      !std::isfinite(m11) || !(m11 > 0.0f) || !std::isfinite(m22) ||
      !(m22 > 0.0f) || !std::isfinite(m33) || !std::isfinite(m43))
    return;

  GuestTexture *depth =
      HostResourceHeap::FromGuest<GuestTexture>(depth_texture_va);
  if (!depth)
    return;

  auto &s = state();
  std::lock_guard lock(s.mutex);
  if (!s.ready)
    return;

  // An aliased resolve left the depth in the surface it came from.
  GuestTexture *depth_src = depth->Content();
  if (!depth_src->texture ||
      depth_src->sampleCount != 1 ||
      depth_src->fresh)
    return;
  GuestTexture *rt = nullptr;
  GuestTexture *ds = nullptr;
  ResolveEffectiveTargets(s, rt, ds);
  if (!rt || !rt->texture || IsDepthFormat(rt->format) ||
      rt->fresh || rt == depth_src)
    return;

  if (!BeginCommandList(s))
    return;
  EventScopeLocked event_scope(s, "Ambient occlusion");

  const bool full_res = settings.full_res.Get();
  const u32 width =
      full_res ? rt->hostWidth : std::max<u32>(1u, Video::OutputWidth() / 2u);
  const u32 height =
      full_res ? rt->hostHeight : std::max<u32>(1u, Video::OutputHeight() / 2u);
  if (!GetOrCreateAOScratchLocked(width, height)) {
    REXBD_WARN_FIRST(1, "ambient occlusion: {}x{} targets unavailable", width,
                     height);
    return;
  }
  GuestTexture *occlusion = ao_scratch().occlusion.get();
  GuestTexture *blur = ao_scratch().blur.get();

  if (BindTextureSRVLocked(s, depth_src) == kInvalidDescriptorIndex) {
    REXBD_WARN_FIRST(1, "ambient occlusion: depth fmt={} not sampleable",
                     static_cast<u32>(depth_src->format));
    return;
  }

  const bool view = settings.view.Get() && ::bd::cvars::Get().devmode.Get();
  const bool gtao = settings.gtao.Get();
  if (gtao && ao_scratch().gtao_failed)
    return;
  FullscreenPipelines &pipelines = s.fullscreen_pipelines;
  const nri::Pipeline *occlusion_pipeline =
      gtao ? pipelines.GetOrCreate(REBLUE_SHADER_BLOB(gtao_occlusion_ps),
                                   kAOFormat, "gtao-occlusion")
           : pipelines.GetOrCreate(REBLUE_SHADER_BLOB(ao_occlusion_ps),
                                   kAOFormat, "ao-occlusion");
  if (gtao && !occlusion_pipeline) {
    ao_scratch().gtao_failed = true;
    REXBD_WARN_FIRST(1, "ambient occlusion: GTAO pipeline unavailable");
    return;
  }
  const nri::Pipeline *blur_pipeline = pipelines.GetOrCreate(
      REBLUE_SHADER_BLOB(ao_blur_ps), kAOFormat, "ao-blur");
  // The view shows the occlusion term in place of the scene.
  const nri::Pipeline *composite_pipeline = pipelines.GetOrCreate(
      REBLUE_SHADER_BLOB(ao_composite_ps), rt->format, "ao-composite",
      view ? FullscreenOutput::ReplaceRGB : FullscreenOutput::MultiplyRGB,
      rt->sampleCount);
  if (!occlusion_pipeline || !blur_pipeline || !composite_pipeline ||
      !occlusion->Target() || !blur->Target() || !rt->Target()) {
    REXBD_WARN_FIRST(1, "ambient occlusion: pipeline or target for fmt={} "
                        "samples={} unavailable",
                     static_cast<u32>(rt->format),
                     static_cast<u32>(rt->sampleCount));
    ao_scratch().failed = true;
    return;
  }

  AOPushConstants push{};
  push.depthDescriptorIndex = depth_src->descriptorIndex;
  push.quality = static_cast<u32>(settings.quality.Get());
  push.flags = full_res ? kAOFlagFullResolution : 0u;
  push.params[kAOParamProjectionM11] = m11;
  push.params[kAOParamProjectionM22] = m22;
  push.params[kAOParamProjectionM33] = m33;
  push.params[kAOParamProjectionM43] = m43;
  push.params[kAOParamInverseDepthWidth] =
      1.0f / static_cast<f32>(std::max<u32>(1u, depth_src->hostWidth));
  push.params[kAOParamInverseDepthHeight] =
      1.0f / static_cast<f32>(std::max<u32>(1u, depth_src->hostHeight));
  push.params[kAOParamInverseOcclusionWidth] = 1.0f / static_cast<f32>(width);
  push.params[kAOParamInverseOcclusionHeight] =
      1.0f / static_cast<f32>(height);
  push.params[kAOParamRadius] = static_cast<f32>(radius);
  push.params[kAOParamStrength] = static_cast<f32>(strength);
  const f32 fade_start = static_cast<f32>(settings.fade_start.Get());
  push.params[kAOParamFadeStart] = fade_start;
  push.params[kAOParamFadeEnd] =
      std::max(static_cast<f32>(settings.fade_end.Get()),
               fade_start + kMinFadeBand);

  auto &cmd = *s.command_list;
  cmd.Transition(*depth_src, kStateShaderRead);
  DrawFullscreenLocked(s, *occlusion, *occlusion_pipeline, &push, sizeof(push));

  cmd.Transition(*occlusion, kStateShaderRead);
  push.occlusionDescriptorIndex = occlusion->descriptorIndex;
  DrawFullscreenLocked(s, *blur, *blur_pipeline, &push, sizeof(push));

  // Blur a second time, back into the occlusion target. Two small blurs cross
  // the polygon edges of a round shape, where one wide blur would stop.
  cmd.Transition(*blur, kStateShaderRead);
  push.occlusionDescriptorIndex = blur->descriptorIndex;
  push.flags |= kAOFlagSecondBlur;
  DrawFullscreenLocked(s, *occlusion, *blur_pipeline, &push, sizeof(push));

  // A draw onto the target pays its pending resolve links first, as the
  // engine's own draws do in BindDrawFramebufferLocked.
  MaterializeInboundLocked(s, rt);
  MaterializeOutboundLocked(s, rt);
  cmd.Transition(*occlusion, kStateShaderRead);
  push.occlusionDescriptorIndex = occlusion->descriptorIndex;
  DrawFullscreenLocked(s, *rt, *composite_pipeline, &push, sizeof(push));
}

} // namespace bd::gpu
