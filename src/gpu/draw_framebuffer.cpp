/**
 * @file    gpu/draw_framebuffer.cpp
 * @brief   The per-draw target bind: the effective target pair, the sampled
 *          texture transitions and the composite tile seed.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "gpu/frame.h"

#include "core/cvar_table.h"
#include "core/logging.h"
#include "gpu/gpu_profiling.h"

namespace bd::gpu {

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
    GuestTexture *src = t ? t->sourceSurface : nullptr;
    if (!src || src == t || !src->texture)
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
  if (seed_src && seed_src->sourceSurface &&
      seed_src->sourceSurface != seed_src && seed_src->sourceSurface != rt &&
      seed_src->sourceSurface->texture) {
    seed_src = seed_src->sourceSurface;
  }
  if (seed_src &&
      CopySurfaceToTextureLocked(s, seed_src, rt, "CompositeChainSeed"))
    return;
  if (full_screen) {
    u32 n;
    if (DiagShouldLog(6, rt, &n)) {
      if (::bd::cvars::Get().devmode.Get()) {
        REXBD_WARN("composite-seed #{} fullscreen {}x{} composite DISCARDED "
                    "({})",
                    n, rt->width, rt->height,
                    starved ? starved : "seed copy failed");
      }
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
    if (DiagShouldLog(5, s.render_target, &n)) {
      if (::bd::cvars::Get().devmode.Get()) {
        REXBD_WARN("draw-diag #{} draw dropped: no effective RT/DS "
                    "(s.render_target={} s.depth_stencil={})",
                    n, static_cast<void *>(s.render_target),
                    static_cast<void *>(s.depth_stencil));
      }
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
