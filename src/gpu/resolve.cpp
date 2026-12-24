/**
 * @file    gpu/resolve.cpp
 * @brief   EDRAM resolve emulation: surface-to-texture copy, the lazy resolve
 *          alias, and the fullscreen composite chain seeding.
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
#include <string_view>
#include <utility>
#include <vector>

#include <rex/platform/perf.h>

#include "core/cvar_table.h"
#include "core/logging.h"
#include "core/mem.h"
#include "gpu/backend.h"
#include "gpu/d3d.h"
#include "gpu/format.h"
#include "gpu/host_resource_heap.h"
#include "gpu/nri_interface.h"
#include "gpu/output.h"

namespace bd::gpu {

namespace {

GuestTexture *ResolveSourceForFlagsLocked(VideoState &s, u32 flags) {
  if (flags & kResolveDepthStencil)
    return s.depth_stencil;
  if (s.render_target)
    return s.render_target;
  return s.back_buffer_surface;
}

// Draws one triangle over the whole of target and leaves nothing bound.
void DrawFullscreenLocked(VideoState &s, GuestTexture &target,
                          const nri::Pipeline &pipeline, const void *constants,
                          u32 constants_size) {
  auto &cmd = *s.command_list;
  const Attachment attachment = target.Target();
  if (IsDepthFormat(target.format))
    cmd.SetTargets({}, attachment);
  else
    cmd.SetTargets(attachment, {});
  cmd.SetViewport({.width = static_cast<f32>(target.hostWidth),
                   .height = static_cast<f32>(target.hostHeight),
                   .depthMax = 1.0f});
  cmd.SetScissor({.width = static_cast<nri::Dim_t>(target.hostWidth),
                  .height = static_cast<nri::Dim_t>(target.hostHeight)});
  cmd.SetPipeline(pipeline);
  cmd.SetRootConstants(kRootConstantsIndex, constants, constants_size,
                       kHostConstantsOffset);
  cmd.Draw({.vertexNum = 3, .instanceNum = 1});
  cmd.ClearTargets();

  s.current_pso = nullptr;
  s.dirtyStates.pipelineState = true;
  s.draw_framebuffer_bound = false;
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
        view = CreateHostTextureView(
            {.texture = t.texture,
             .type = depth ? nri::TextureView::DEPTH_STENCIL_ATTACHMENT
                           : nri::TextureView::COLOR_ATTACHMENT,
             .format = t.format,
             .mipOffset = mip,
             .mipNum = 1,
             .layerOffset = layer,
             .layerNum = 1},
            "clear-target");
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
         src->sampleCount == 1 &&
         src->hostWidth == dst->hostWidth && src->hostHeight == dst->hostHeight &&
         src->format == dst->format && dst->resolveExpScale == 1.0f &&
         dst->viewDimension != TextureDimension::kCube &&
         dst->mipLevels <= 1 && src->descriptorIndex != kInvalidDescriptorIndex;
}

// copy_color_ps reads a negative Param1 as an area-weighted downscale.
constexpr float kAreaFilterParam = -1.0f;

} // namespace

void DetachSourceSurfaceLocked(VideoState &s, GuestTexture *texture) {
  if (!texture || !texture->sourceSurface)
    return;
  GuestTexture *source = texture->sourceSurface;
  source->destinationTextures.erase(texture);
  texture->SetSourceSurface(nullptr);
}

GuestTexture *SampledTexture(const VideoState &s, GuestTexture *tex) {
  if (tex && tex->sourceSurface && tex->sourceSurface->texture &&
      tex->sourceSurface->sampleCount == 1 &&
      tex->sourceSurface != s.render_target &&
      tex->sourceSurface != s.depth_stencil &&
      tex->sourceSurface->descriptorIndex != kInvalidDescriptorIndex) {
    return tex->sourceSurface;
  }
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

  BeginCommandList(s);
  if (!s.command_list_open)
    return false;

  s.draw_framebuffer_bound = false;

  // A source BD never drew reads uninitialized memory. The copy covers the
  // whole of a destination that has one subresource.
  InitializeTargetLocked(s, src);
  if (!HasOneSubresource(*dst))
    InitializeTargetLocked(s, dst);

  const bool dims_match =
      src->hostWidth == dst->hostWidth && src->hostHeight == dst->hostHeight;
  const bool format_match = src->format == dst->format;
  const float resolve_scale = dst->resolveExpScale;
  const bool needs_scale = (resolve_scale != 1.0f);
  const bool dst_is_cube = dst->viewDimension == TextureDimension::kCube;

  if (dims_match && format_match && !needs_scale &&
      src->sampleCount == 1) {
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
  } else if (dst_is_cube) {
    REXBD_WARN_FIRST(8, "{}: cube resolve dst needs convert/scale (src={}x{} fmt={} "
                        "dst fmt={} scale={}), no per-face target, skipping",
                     reason, src->width, src->height, static_cast<int>(src->format),
                     static_cast<int>(dst->format), resolve_scale);
    return false;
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
    if (src->sampleCount != 1) {
      pipeline = GetOrCreateResolveMSAAPipeline(s, dst->format,
                                                src->sampleCount, depth_dst);
    } else if (depth_dst) {
      pipeline = GetOrCreateCopyDepthPipeline(s, dst->format);
    } else {
      pipeline = GetOrCreateResolvePipeline(s, dst->format);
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

    const CopyPushConstants push{src->descriptorIndex, 0u,
                                 depth_dst ? 1.0f : resolve_scale, box_param};
    s.command_list->Transition(*src, kStateShaderRead);
    DrawFullscreenLocked(s, *dst, *pipeline, &push, sizeof(push));
  }

  s.command_list->Transition(*dst, kStateShaderRead);
  return true;
}

void InitializeTargetLocked(VideoState &s, GuestTexture *t) {
  if (!t || !t->texture || !t->fresh || !t->Target())
    return;
  BeginCommandList(s);
  if (!s.command_list_open)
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
  BeginCommandList(s);
  if (!s.command_list_open)
    return;
  ClearTargetLocked(s, *texture, ArgbToColor(color_argb));
}

bool MaterializeOutboundLocked(VideoState &s, GuestTexture *source,
                               bool aliasable_only) {
  if (!source || source->destinationTextures.empty())
    return false;
  if (source->fresh) {
    std::vector<GuestTexture *> destinations(source->destinationTextures.begin(),
                                             source->destinationTextures.end());
    for (GuestTexture *dst : destinations) {
      if (dst && dst->sourceSurface == source) {
        DetachSourceSurfaceLocked(s, dst);
      }
    }
    source->destinationTextures.clear();
    return false;
  }
  bool recorded = false;
  std::vector<GuestTexture *> destinations(source->destinationTextures.begin(),
                                           source->destinationTextures.end());
  for (GuestTexture *dst : destinations) {
    if (!dst || dst == source || dst->sourceSurface != source)
      continue;
    if (dst->pendingDestroy) {
      DetachSourceSurfaceLocked(s, dst);
      continue;
    }
    const bool one_to_one =
        source->hostWidth == dst->hostWidth &&
        source->hostHeight == dst->hostHeight &&
        source->format == dst->format &&
        source->sampleCount == 1 &&
        dst->resolveExpScale == 1.0f &&
        dst->viewDimension != TextureDimension::kCube;
    if (aliasable_only && !one_to_one)
      continue;
    if (CopySurfaceToTextureLocked(s, source, dst, "Materialize")) {
      recorded = true;
      DetachSourceSurfaceLocked(s, dst);
    }
  }
  return recorded;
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

// bd_pe_ps_ms_weight, the one pixel shader behind every post blur. c0 to c12
// are the tap UV offsets and c26.x is how many of them it takes.
constexpr u64 kMsWeightPSHash = 0x1E2676BD7DBBE4F7ull;
constexpr u32 kMsWeightOffsetReg = 0;
constexpr u32 kMsWeightMaxTaps = 13;
constexpr u32 kMsWeightCountReg = 26;

// Tap steps in host texels. At or under the minimum the taps hit
// neighboring texels, so 720p without supersampling keeps its exact frame. The
// maximum is copy_color_ps's kMaxBoxTaps.
constexpr f32 kPrefilterMinStep = 1.25f;
constexpr f32 kPrefilterMaxStep = 16.0f;
constexpr f32 kZeroTapLength = 1.0e-3f;

// A sampled color target that a host pass writes and a later one reads. nullptr
// on failure.
std::unique_ptr<GuestTexture> CreateScratchLocked(VideoState &s, u32 width,
                                                  u32 height,
                                                  nri::Format format,
                                                  std::string_view tag) {
  auto t = std::make_unique<GuestTexture>(ResourceType::RenderTarget);
  t->SetSize(width, height);
  t->format = format;
  t->SetViewDimension(TextureDimension::k2D);
  t->textureHolder =
      CreateHostTexture(HostTextureDesc(format, width, height), tag);
  if (!t->textureHolder)
    return nullptr;
  t->SetTexture(t->textureHolder.get());
  if (BindTextureSRVLocked(s, t.get()) == kInvalidDescriptorIndex)
    return nullptr;
  return t;
}

void RetireScratchLocked(VideoState &s, std::unique_ptr<GuestTexture> &t) {
  if (!t)
    return;
  RetireTextureBindingsLocked(s, t.get());
  Video::ParkTextureUntilFenceLocked(std::move(t->textureHolder));
  Video::ParkTextureUntilFenceLocked(std::move(t->textureView));
  Video::ParkTextureUntilFenceLocked(std::move(t->attachmentView));
  t.reset();
}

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

void RetireBlurScratchLocked(VideoState &s) {
  auto &cache = blur_scratch();
  for (auto &t : cache.textures)
    RetireScratchLocked(s, t);
  cache.textures.clear();
}

GuestTexture *GetOrCreateBlurScratchLocked(VideoState &s, u32 width, u32 height,
                                           nri::Format format) {
  auto &cache = blur_scratch();
  const u32 generation = Output::Generation();
  if (generation != cache.generation) {
    RetireBlurScratchLocked(s);
    cache.generation = generation;
  }
  for (auto &t : cache.textures) {
    if (t->hostWidth == width && t->hostHeight == height && t->format == format)
      return t.get();
  }
  if (cache.textures.size() >= kMaxBlurScratch)
    RetireBlurScratchLocked(s);

  auto t = CreateScratchLocked(s, width, height, format, "blur-prefilter");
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
  if (ShaderHash(s.pixel_shader) != kMsWeightPSHash)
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

  GuestTexture *scratch = GetOrCreateBlurScratchLocked(s, width, height,
                                                       src->format);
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

namespace {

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

bool GetOrCreateAOScratchLocked(VideoState &s, u32 width, u32 height) {
  auto &cache = ao_scratch();
  const u32 generation = Output::Generation();
  if (generation != cache.generation || width != cache.width ||
      height != cache.height) {
    RetireScratchLocked(s, cache.occlusion);
    RetireScratchLocked(s, cache.blur);
    cache.width = width;
    cache.height = height;
    cache.generation = generation;
    cache.failed = false;
    cache.gtao_failed = false;
  }
  if (cache.failed)
    return false;
  if (!cache.occlusion)
    cache.occlusion =
        CreateScratchLocked(s, width, height, kAOFormat, "ao-occlusion");
  if (!cache.blur)
    cache.blur = CreateScratchLocked(s, width, height, kAOFormat, "ao-blur");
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
  GuestTexture *depth_src =
      depth->sourceSurface && depth->sourceSurface->texture
          ? depth->sourceSurface
          : depth;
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

  BeginCommandList(s);
  if (!s.command_list_open)
    return;
  EventScopeLocked event_scope(s, "Ambient occlusion");

  const bool full_res = settings.full_res.Get();
  const u32 width =
      full_res ? rt->hostWidth : std::max<u32>(1u, Video::OutputWidth() / 2u);
  const u32 height =
      full_res ? rt->hostHeight : std::max<u32>(1u, Video::OutputHeight() / 2u);
  if (!GetOrCreateAOScratchLocked(s, width, height)) {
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
  const nri::Pipeline *occlusion_pipeline =
      GetOrCreateAOOcclusionPipeline(s, gtao);
  if (gtao && !occlusion_pipeline) {
    ao_scratch().gtao_failed = true;
    REXBD_WARN_FIRST(1, "ambient occlusion: GTAO pipeline unavailable");
    return;
  }
  const nri::Pipeline *blur_pipeline = GetOrCreateAOBlurPipeline(s);
  const nri::Pipeline *composite_pipeline =
      GetOrCreateAOCompositePipeline(s, rt->format, rt->sampleCount, view);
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
