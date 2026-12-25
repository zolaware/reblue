/**
 * @file    gpu/resolve.cpp
 * @brief   EDRAM resolve emulation: surface-to-texture copy, the lazy resolve
 *          alias, the per-draw target bind and the fullscreen composite chain
 *          seeding.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "gpu/frame.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include <rex/platform/perf.h>

#include "core/logging.h"
#include "core/mem.h"
#include "gpu/backend.h"
#include "gpu/d3d.h"
#include "gpu/format.h"
#include "gpu/gpu_profiling.h"
#include "gpu/host_heap.h"
#include "gpu/nri_interface.h"
#include "gpu/output.h"

#if defined(REBLUE_D3D12)
#include "src/gpu/shaders/hlsl/copy_color_ps.hlsl.dxil.h"
#include "src/gpu/shaders/hlsl/copy_depth_ps.hlsl.dxil.h"
#include "src/gpu/shaders/hlsl/resolve_msaa_color_ps.hlsl.dxil.h"
#include "src/gpu/shaders/hlsl/resolve_msaa_depth_ps.hlsl.dxil.h"
#else
#include "src/gpu/shaders/hlsl/copy_color_ps.hlsl.spirv.h"
#include "src/gpu/shaders/hlsl/copy_depth_ps.hlsl.spirv.h"
#include "src/gpu/shaders/hlsl/resolve_msaa_color_ps.hlsl.spirv.h"
#include "src/gpu/shaders/hlsl/resolve_msaa_depth_ps.hlsl.spirv.h"
#endif

namespace bd::gpu {

namespace {

GuestTexture *ResolveSourceForFlagsLocked(VideoState &s, u32 flags) {
  if (flags & kResolveDepthStencil)
    return s.depth_stencil;
  if (s.render_target)
    return s.render_target;
  return s.back_buffer_surface;
}

NRIPtr<nri::Descriptor> CreateTargetView(const GuestTexture &t, nri::Dim_t mip,
                                         nri::Dim_t layer) {
  return CreateHostTextureView(
      {.texture = t.texture,
       .type = IsDepthFormat(t.format)
                   ? nri::TextureView::DEPTH_STENCIL_ATTACHMENT
                   : nri::TextureView::COLOR_ATTACHMENT,
       .format = t.format,
       .mipOffset = mip,
       .mipNum = 1,
       .layerOffset = layer,
       .layerNum = 1},
      "target");
}

// Clears every mip level and layer, depth to 1 and stencil to 0, and leaves the
// texture readable by shaders.
void ClearTargetLocked(VideoState &s, GuestTexture &t,
                       const nri::Color32f &color) {
  const nri::TextureDesc &desc = NRIInterface::Get().GetTextureDesc(*t.texture);
  const bool depth = IsDepthFormat(t.format);
  auto &cmd = *s.command_list;
  s.draw_framebuffer_bound = false;
  for (nri::Dim_t layer = 0; layer < desc.layerNum; ++layer) {
    for (nri::Dim_t mip = 0; mip < desc.mipNum; ++mip) {
      Attachment target = t.Target();
      NRIPtr<nri::Descriptor> view;
      if (layer || mip) {
        view = CreateTargetView(t, mip, layer);
        target.view = view.get();
      }
      if (!target.view)
        continue;
      if (depth) {
        cmd.SetTargets({}, target);
        cmd.ClearDepthStencil(1.0f, u8{0});
      } else {
        cmd.SetTargets(target, {});
        cmd.ClearColor(color);
      }
      cmd.ClearTargets();
      Video::ParkTextureUntilFenceLocked(std::move(view));
    }
  }
  cmd.Transition(t, kStateShaderRead);
}

bool HasOneSubresource(const GuestTexture &t) {
  return t.mipLevels <= 1 && t.viewDimension != TextureDimension::kCube &&
         t.viewDimension != TextureDimension::k3D;
}

bool CanAliasResolveLocked(const GuestTexture *src, const GuestTexture *dst) {
  return src && dst && src != dst && src->texture && dst->texture &&
         dst->CanCopyFrom(*src) &&
         dst->viewDimension != TextureDimension::kCube &&
         dst->mipLevels <= 1 && src->descriptorIndex != kInvalidDescriptorIndex;
}

// copy_color_ps reads a negative Param1 as an area-weighted downscale.
constexpr float kAreaFilterParam = -1.0f;

} // namespace

bool DrawFullscreenLocked(VideoState &s, GuestTexture &target,
                          const nri::Pipeline &pipeline, const void *constants,
                          u32 constants_size) {
  auto &cmd = *s.command_list;
  Attachment attachment = target.Target();
  u32 width = target.hostWidth;
  u32 height = target.hostHeight;
  NRIPtr<nri::Descriptor> view;
  if (target.viewDimension == TextureDimension::kCube) {
    view = CreateTargetView(target,
                            static_cast<nri::Dim_t>(target.resolveLevel),
                            static_cast<nri::Dim_t>(target.resolveFace));
    if (!view)
      return false;
    attachment.view = view.get();
    width = std::max(width >> target.resolveLevel, 1u);
    height = std::max(height >> target.resolveLevel, 1u);
  }
  if (IsDepthFormat(target.format))
    cmd.SetTargets({}, attachment);
  else
    cmd.SetTargets(attachment, {});
  cmd.SetFullViewport(width, height);
  cmd.SetPipeline(pipeline);
  cmd.SetRootConstants(kRootConstantsIndex, constants, constants_size,
                       kHostConstantsOffset);
  cmd.Draw({.vertexNum = 3, .instanceNum = 1});
  cmd.ClearTargets();
  Video::ParkTextureUntilFenceLocked(std::move(view));

  s.current_pso = nullptr;
  s.dirtyStates.pipelineState = true;
  s.draw_framebuffer_bound = false;
  return true;
}

void DetachSourceSurfaceLocked(VideoState &s, GuestTexture *texture) {
  if (!texture || !texture->sourceSurface)
    return;
  GuestTexture *source = texture->sourceSurface;
  source->destinationTextures.erase(texture);
  texture->SetSourceSurface(nullptr);
}

GuestTexture *SampledTexture(const VideoState &s, GuestTexture *tex) {
  if (!tex)
    return nullptr;
  GuestTexture *content = tex->Content();
  if (content != tex && content->sampleCount == 1 &&
      content != s.render_target && content != s.depth_stencil &&
      content->descriptorIndex != kInvalidDescriptorIndex)
    return content;
  return tex;
}

bool CopySurfaceToTextureLocked(VideoState &s, GuestTexture *src,
                                GuestTexture *dst, const char *reason,
                                bool area_filter) {
  EventScopeLocked event_scope(s, reason);
  if (!dst || !dst->texture || !src || !src->texture || src == dst) {
    return false;
  }
  if (!s.ready)
    return false;
  if (dst->sampleCount != 1) {
    REXBD_WARN_FIRST(8, "{}: MSAA destination {}x{} rejected (resolve targets must be "
                        "single-sample)",
                     reason, dst->width, dst->height);
    return false;
  }

  if (!BeginCommandList(s))
    return false;

  s.draw_framebuffer_bound = false;

  // A source BD never drew reads uninitialized memory. The copy covers the
  // whole of a destination that has one subresource.
  InitializeTargetLocked(s, src);
  if (!HasOneSubresource(*dst))
    InitializeTargetLocked(s, dst);

  const float resolve_scale = dst->resolveExpScale;
  const bool dst_is_cube = dst->viewDimension == TextureDimension::kCube;

  if (dst->CanCopyFrom(*src)) {
    s.command_list->Transition(*src, kStateCopySource);
    s.command_list->Transition(*dst, kStateCopyDestination);
    if (HasOneSubresource(*src) && HasOneSubresource(*dst)) {
      s.command_list->CopyTexture(dst->texture, src->texture);
    } else {
      const nri::TextureRegionDesc src_region{};
      nri::TextureRegionDesc dst_region{};
      if (dst_is_cube) {
        dst_region.mipOffset = static_cast<nri::Dim_t>(dst->resolveLevel);
        dst_region.layerOffset = static_cast<nri::Dim_t>(dst->resolveFace);
      }
      s.command_list->CopyTexture(dst->texture, src->texture, &dst_region,
                                  &src_region);
    }
  } else {
    if (src->descriptorIndex == kInvalidDescriptorIndex) {
      BindTextureSRVLocked(s, src);
    }
    if (src->descriptorIndex == kInvalidDescriptorIndex) {
      REXBD_ERROR_FIRST(8, "{}: source RT 0x{:x} not in bindless heap, can't "
                           "shader-resolve",
                        reason, reinterpret_cast<uintptr_t>(src));
      return false;
    }

    const bool depth_dst = IsDepthFormat(dst->format);
    if (!depth_dst && !IsRenderTargetCapable(dst->format)) {
      REXBD_ERROR_FIRST(8, "{}: dst format {} is not RT-capable, skipping shader "
                           "resolve (src={}x{} fmt={} dst={}x{} fmt={})",
                        reason, static_cast<int>(dst->format), src->width, src->height,
                        static_cast<int>(src->format), dst->width, dst->height,
                        static_cast<int>(dst->format));
      return false;
    }

    if (!dst->Target())
      return false;

    const nri::Pipeline *pipeline = nullptr;
    FullscreenPipelines &pipelines = s.fullscreen_pipelines;
    if (src->sampleCount != 1) {
      pipeline = depth_dst
                     ? pipelines.GetOrCreate(
                           REBLUE_SHADER_BLOB(resolve_msaa_depth_ps),
                           dst->format, "resolve-msaa")
                     : pipelines.GetOrCreate(
                           REBLUE_SHADER_BLOB(resolve_msaa_color_ps),
                           dst->format, "resolve-msaa");
    } else if (depth_dst) {
      pipeline = pipelines.GetOrCreate(REBLUE_SHADER_BLOB(copy_depth_ps),
                                       dst->format, "copy-depth");
    } else {
      pipeline = pipelines.GetOrCreate(REBLUE_SHADER_BLOB(copy_color_ps),
                                       dst->format, "resolve");
    }
    if (!pipeline) {
      REXBD_ERROR_FIRST(8, "{}: no pipeline for dst format {}", reason,
                        static_cast<int>(dst->format));
      return false;
    }

    u32 box_ratio = 0u;
    if (!depth_dst && src->sampleCount == 1 &&
        dst->hostWidth != 0u && dst->hostHeight != 0u &&
        src->hostWidth > dst->hostWidth && src->hostHeight > dst->hostHeight &&
        (src->hostWidth % dst->hostWidth) == 0u &&
        (src->hostHeight % dst->hostHeight) == 0u &&
        (src->hostWidth / dst->hostWidth) == (src->hostHeight / dst->hostHeight)) {
      box_ratio = src->hostWidth / dst->hostWidth;
    }
    float box_param = static_cast<float>(box_ratio);
    if (box_ratio == 0u && area_filter && !depth_dst &&
        src->sampleCount == 1)
      box_param = kAreaFilterParam;

    const CopyPushConstants push{src->descriptorIndex,
                                 depth_dst ? 1.0f : resolve_scale, box_param};
    s.command_list->Transition(*src, kStateShaderRead);
    if (!DrawFullscreenLocked(s, *dst, *pipeline, &push, sizeof(push)))
      return false;
  }

  s.command_list->Transition(*dst, kStateShaderRead);
  return true;
}

void InitializeTargetLocked(VideoState &s, GuestTexture *t) {
  if (!t || !t->texture || !t->fresh || !t->Target())
    return;
  if (!BeginCommandList(s))
    return;
  // A color target read before BD ever wrote it reads zero, as it did from a
  // zeroed heap.
  ClearTargetLocked(s, *t, {});
}

void Video::ClearTexture(GuestTexture *texture, u32 color_argb) {
  if (!texture || !texture->texture)
    return;
  auto &s = state();
  std::lock_guard lock(s.mutex);
  if (!s.ready || IsDepthFormat(texture->format) || texture->sampleCount != 1 ||
      !texture->Target())
    return;
  if (!BeginCommandList(s))
    return;
  ClearTargetLocked(s, *texture, ArgbToColor(color_argb));
}

void MaterializeOutboundLocked(VideoState &s, GuestTexture *source,
                               bool aliasable_only) {
  if (!source || source->destinationTextures.empty())
    return;
  const std::vector<GuestTexture *> destinations(
      source->destinationTextures.begin(), source->destinationTextures.end());
  if (source->fresh) {
    for (GuestTexture *dst : destinations) {
      if (dst && dst->sourceSurface == source) {
        DetachSourceSurfaceLocked(s, dst);
      }
    }
    source->destinationTextures.clear();
    return;
  }
  for (GuestTexture *dst : destinations) {
    if (!dst || dst == source || dst->sourceSurface != source)
      continue;
    if (dst->pendingDestroy) {
      DetachSourceSurfaceLocked(s, dst);
      continue;
    }
    const bool one_to_one = dst->CanCopyFrom(*source) &&
                            dst->viewDimension != TextureDimension::kCube;
    if (aliasable_only && !one_to_one)
      continue;
    if (CopySurfaceToTextureLocked(s, source, dst, "Materialize"))
      DetachSourceSurfaceLocked(s, dst);
  }
}

void MaterializeInboundLocked(VideoState &s, GuestTexture *dst) {
  if (!dst || !dst->sourceSurface || dst->sourceSurface == dst)
    return;
  if (dst->sourceSurface->fresh) {
    DetachSourceSurfaceLocked(s, dst);
    return;
  }
  if (CopySurfaceToTextureLocked(s, dst->sourceSurface, dst, "Materialize")) {
    DetachSourceSurfaceLocked(s, dst);
  }
}

void Video::TrackResolveSource(u32 flags, GuestTexture *dst, u32 level,
                               u32 face) {
  if (!dst || !dst->texture)
    return;
  auto &s = state();
  std::lock_guard lock(s.mutex);
  if (!s.ready)
    return;
  dst->resolveLevel = level;
  dst->resolveFace = face;
  const int exp_bias = static_cast<i32>(flags) >> kResolveExponentBiasShift;
  dst->resolveExpScale = static_cast<float>(std::ldexp(1.0, exp_bias));
  if (s.events_enabled.load(std::memory_order_relaxed) &&
      !s.open_events.empty() && !dst->roleNamed) {
    const std::string name =
        s.open_events.front() +
        ((flags & kResolveDepthStencil) ? " depth" : " color");
    NRIInterface::Get().SetDebugName(dst->texture, name.c_str());
    dst->roleNamed = true;
  }
  GuestTexture *src = ResolveSourceForFlagsLocked(s, flags);
  if (!src || !src->texture || src == dst) {
    DetachSourceSurfaceLocked(s, dst);
    return;
  }
  if (dst->sourceSurface && dst->sourceSurface != src)
    dst->sourceSurface->destinationTextures.erase(dst);
  dst->SetSourceSurface(src);
  src->destinationTextures.insert(dst);
  BindTextureSRVLocked(s, src);
}

namespace {

bool FullscreenChainClassLocked(const VideoState &s, const GuestTexture *t) {
  const GuestTexture *bb = s.back_buffer_surface;
  if (!t || !bb || t == bb || IsDepthFormat(t->format) || t->reflection)
    return false;
  constexpr u32 kDesignWidth = static_cast<u32>(kDesignCanvasWidth);
  const u32 min_full_width =
      bb->width > kDesignWidth ? kDesignWidth : bb->width;
  if (t->width < min_full_width)
    return false;
  const u64 a = u64(t->width) * bb->height;
  const u64 b = u64(t->height) * bb->width;
  const u64 diff = a > b ? a - b : b - a;
  return diff * 100ull <= b * 3ull;
}

void NoteTileContentLocked(VideoState &s, GuestTexture *dst) {
  if (!dst || !dst->texture || !FullscreenChainClassLocked(s, dst))
    return;
  s.fullscreen_chain_head = dst;
}

} // namespace

void Video::ResolveRtToTexture(GuestTexture *dst) {
  REX_PROFILE_SCOPE("ResolveRtToTexture");
  if (!dst || !dst->texture)
    return;
  auto &s = state();
  std::lock_guard lock(s.mutex);
  if (!s.ready)
    return;
  GuestTexture *src = dst->sourceSurface;
  if (!src || src == dst || !src->texture)
    return;

  if (CanAliasResolveLocked(src, dst)) {
    EventScopeLocked event_scope(s, "Resolve (alias)");
    s.last_resolved_dst = dst;
    NoteTileContentLocked(s, dst);
    s.draw_framebuffer_bound = false;
    return;
  }

  if (CopySurfaceToTextureLocked(s, src, dst, "Resolve")) {
    s.last_resolved_dst = dst;
    NoteTileContentLocked(s, dst);
    DetachSourceSurfaceLocked(s, dst);
  }
}

namespace {

// Tap steps in host texels. At or under the minimum the taps hit
// neighboring texels, so 720p without supersampling keeps its exact frame. The
// maximum is copy_color_ps's kMaxBoxTaps.
constexpr f32 kPrefilterMinStep = 1.25f;
constexpr f32 kPrefilterMaxStep = 16.0f;
constexpr f32 kZeroTapLength = 1.0e-3f;

// Every size a pass asked for, until the render size moves. Past the cap the
// whole set is dropped, which bounds what live quality changes leave behind.
constexpr size_t kMaxBlurScratch = 32;

struct BlurScratch {
  std::vector<std::unique_ptr<GuestTexture>> textures;
  u32 generation = 0;
};

// Leaked like VideoState: a static still owning GPU objects at exit aborts.
BlurScratch &blur_scratch() {
  static BlurScratch &b = *new BlurScratch;
  return b;
}

void RetireBlurScratchLocked() {
  auto &cache = blur_scratch();
  for (auto &t : cache.textures)
    GuestTexture::RetireLocked(t);
  cache.textures.clear();
}

GuestTexture *GetOrCreateBlurScratchLocked(u32 width, u32 height,
                                           nri::Format format) {
  auto &cache = blur_scratch();
  const u32 generation = Output::Generation();
  if (generation != cache.generation) {
    RetireBlurScratchLocked();
    cache.generation = generation;
  }
  for (auto &t : cache.textures) {
    if (t->hostWidth == width && t->hostHeight == height && t->format == format)
      return t.get();
  }
  if (cache.textures.size() >= kMaxBlurScratch)
    RetireBlurScratchLocked();

  auto t = GuestTexture::CreateScratchLocked(width, height, format,
                                             "blur-prefilter");
  if (!t)
    return nullptr;
  return cache.textures.emplace_back(std::move(t)).get();
}

// The shortest nonzero tap offset, in host texels of the texture it samples.
f32 ShortestTapStep(const D3DDevice &dev, const GuestTexture &src) {
  const f32 count =
      static_cast<f32>(dev.psFloatConstants[kMsWeightCountReg][0]);
  f32 step = std::numeric_limits<f32>::infinity();
  for (u32 i = 0; i < kMsWeightMaxTaps && count > static_cast<f32>(i); ++i) {
    const auto &offset = dev.psFloatConstants[kMsWeightOffsetReg + i];
    const f32 x = static_cast<f32>(offset[0]) * static_cast<f32>(src.hostWidth);
    const f32 y = static_cast<f32>(offset[1]) * static_cast<f32>(src.hostHeight);
    const f32 length = std::hypot(x, y);
    if (std::isfinite(length) && length > kZeroTapLength)
      step = std::min(step, length);
  }
  return step;
}

} // namespace

bool Video::PrefilterBlurSourceLocked(u32 device_guest) {
  auto &s = state();
  s.prefiltered_slot0 = nullptr;
  if (ShaderHash(s.pipelineState.pixelShader) != kMsWeightPSHash)
    return false;
  if (!s.ready || !s.command_list_open)
    return false;

  GuestTexture *bound = s.textures[0];
  GuestTexture *src = SampledTexture(s, bound);
  if (!src || !src->texture || src->descriptorIndex == kInvalidDescriptorIndex ||
      src->sampleCount != 1 ||
      src->mipLevels > 1 || !IsRenderTargetCapable(src->format) ||
      (src->viewDimension != TextureDimension::k2D &&
       src->viewDimension != TextureDimension::kUnknown))
    return false;
  GuestTexture *rt = nullptr;
  GuestTexture *ds = nullptr;
  ResolveEffectiveTargets(s, rt, ds);
  if (src == rt || src == ds)
    return false;

  const auto *dev = bd::mem::at<const D3DDevice>(device_guest);
  if (!dev)
    return false;
  const f32 step = ShortestTapStep(*dev, *src);
  if (!std::isfinite(step) || step <= kPrefilterMinStep)
    return false;
  const f32 ratio = std::min(step, kPrefilterMaxStep);
  const u32 width = std::max<u32>(
      1u, static_cast<u32>(std::lround(src->hostWidth / ratio)));
  const u32 height = std::max<u32>(
      1u, static_cast<u32>(std::lround(src->hostHeight / ratio)));
  if (width >= src->hostWidth && height >= src->hostHeight)
    return false;

  // The bind would copy the bound target into this texture before the draw,
  // so the copy has to happen before the prefilter reads it.
  if (src == bound && bound->sourceSurface &&
      (bound->sourceSurface == rt || bound->sourceSurface == ds))
    MaterializeInboundLocked(s, bound);

  GuestTexture *scratch =
      GetOrCreateBlurScratchLocked(width, height, src->format);
  if (!scratch) {
    REXBD_WARN_FIRST(4, "blur prefilter: scratch {}x{} fmt={} unavailable",
                     width, height, static_cast<u32>(src->format));
    return false;
  }
  if (!CopySurfaceToTextureLocked(s, src, scratch, "BlurPrefilter",
                                  /*area_filter=*/true))
    return false;
  s.prefiltered_slot0 = scratch;
  return true;
}

void ResolveEffectiveTargets(VideoState &s, GuestTexture *&rt,
                             GuestTexture *&ds) {
  rt = s.render_target;
  ds = s.depth_stencil;
  if (rt && !rt->texture)
    rt = nullptr;
  if (ds && !ds->texture)
    ds = nullptr;
  if (!rt && !ds && s.back_buffer_surface && s.back_buffer_surface->texture) {
    rt = s.back_buffer_surface;
  }
}

void BoundTargetScale(VideoState &s, float &kx, float &ky) {
  GuestTexture *rt = nullptr;
  GuestTexture *ds = nullptr;
  ResolveEffectiveTargets(s, rt, ds);
  const GuestTexture *target = rt ? rt : ds;
  kx = target && target->width
           ? static_cast<float>(target->hostWidth) / target->width
           : 1.0f;
  ky = target && target->height
           ? static_cast<float>(target->hostHeight) / target->height
           : 1.0f;
}

namespace {

void TransitionSources(VideoState &s, const GuestTexture *rt,
                       const GuestTexture *ds) {
  for (GuestTexture *t : s.textures) {
    // A bound texture BD has not written yet (no upload, resolve or draw) is
    // still sampled through its bindless slot.
    if (t && t != rt && t != ds)
      InitializeTargetLocked(s, t);
    GuestTexture *src = t ? t->Content() : nullptr;
    if (src == t)
      continue;
    if (src == rt || src == ds)
      continue;
    InitializeTargetLocked(s, src);
    s.command_list->Transition(*src, kStateShaderRead);
  }
}

void SeedFreshColorTarget(VideoState &s, GuestTexture *rt, bool full_screen) {
  GuestTexture *seed_src = nullptr;
  const char *starved = nullptr;
  if (full_screen) {
    GuestTexture *head = s.fullscreen_chain_head;
    if (head == rt && rt->texture)
      return;
    if (!head) {
      starved = "head null";
    } else if (!head->texture) {
      starved = "head has no texture";
    } else if (!FullscreenChainClassLocked(s, head)) {
      starved = "head not fullscreen class";
    } else {
      seed_src = head;
    }
  }
  if (seed_src && seed_src->Content() != rt)
    seed_src = seed_src->Content();
  if (seed_src &&
      CopySurfaceToTextureLocked(s, seed_src, rt, "CompositeChainSeed"))
    return;
  if (full_screen) {
    u32 n;
    if (DiagShouldLog(DroppedDraw::NoSeed, rt, &n)) {
      REXBD_WARN("composite-seed #{} fullscreen {}x{} composite DISCARDED "
                 "({})",
                 n, rt->width, rt->height,
                 starved ? starved : "seed copy failed");
    }
  }
}

} // namespace

bool Video::BindDrawFramebufferLocked(bool color_clear_follows) {
  auto &s = state();
  if (!s.ready || !s.command_list_open)
    return false;

  GuestTexture *rt = nullptr;
  GuestTexture *ds = nullptr;
  ResolveEffectiveTargets(s, rt, ds);

  for (GuestTexture *t : {rt, ds}) {
    if (!t)
      continue;
    MaterializeInboundLocked(s, t);
    MaterializeOutboundLocked(s, t);
  }

  // Read before the walk. A change made during the walk forces the next one.
  const u64 generation = GuestTexture::StateGeneration();
  if (!s.sources_transitioned || rt != s.sources_rt || ds != s.sources_ds ||
      generation != s.sources_generation) {
    TransitionSources(s, rt, ds);
    s.sources_transitioned = true;
    s.sources_generation = generation;
    s.sources_rt = rt;
    s.sources_ds = ds;
  }

  if (s.draw_framebuffer_bound && rt == s.bound_fb_rt && ds == s.bound_fb_ds) {
    return true;
  }
  BD_GPU_ZONE("BindDrawFramebuffer");

  if (!rt && !ds) {
    u32 n;
    if (DiagShouldLog(DroppedDraw::NoTarget, s.render_target, &n)) {
      REXBD_WARN("draw-diag #{} draw dropped: no effective RT/DS "
                 "(s.render_target={} s.depth_stencil={})",
                 n, static_cast<void *>(s.render_target),
                 static_cast<void *>(s.depth_stencil));
    }
    return false;
  }

  // Cleared before the seed, whose copy would otherwise initialize the target
  // it is about to fill.
  const bool fresh_rt = rt && rt->fresh;
  if (rt)
    rt->fresh = false;
  if (ds)
    ds->fresh = false;

  const bool full_screen = FullscreenChainClassLocked(s, rt);
  const bool msaa_rt = rt && rt->sampleCount != 1;
  if (fresh_rt && !msaa_rt && !color_clear_follows)
    SeedFreshColorTarget(s, rt, full_screen);
  if (full_screen)
    s.fullscreen_chain_head = rt;

  const Attachment color = rt ? rt->Target() : Attachment{};
  const Attachment depth = ds ? ds->Target() : Attachment{};
  if ((rt && !color) || (ds && !depth))
    return false;
  s.command_list->SetTargets(color, depth);
  s.dirtyStates.viewport = true;
  s.dirtyStates.scissorRect = true;
  Video::FlushViewport();
  if (fresh_rt && msaa_rt && !color_clear_follows)
    s.command_list->ClearColor({});
  s.draw_framebuffer_bound = true;
  s.bound_fb_rt = rt;
  s.bound_fb_ds = ds;
  if (rt)
    s.last_drawn_rt = rt;
  return true;
}

} // namespace bd::gpu
