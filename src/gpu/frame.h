/**
 * @file    gpu/frame.h
 * @brief   Shared by the TUs that record one frame: the command list ring,
 *          the draw path, the EDRAM resolve emulation, and present.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <string_view>

#include <rex/types.h>
#include <rex/utility.h>

#include <plume_render_interface.h>

#include "gpu/device.h"

namespace bd::gpu {

struct CopyPushConstants {
  u32 resourceDescriptorIndex;
  u32 resourceDescriptorIndex2;
  float param0;
  float param1;
};

// Size of the helper push constant block both backends reserve. The copy
// passes write CopyPushConstants into its first 16 bytes.
inline constexpr u32 kCopyPushConstantBlockSize = 64;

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
inline constexpr u32 kAOFlagFullResolution = 1u << 0;
inline constexpr u32 kAOFlagSecondBlur = 1u << 1;

inline constexpr plume::RenderFormat kAOFormat = plume::RenderFormat::R8_UNORM;

// AOPushConstants::params indices. Linear view depth is m43 / (d + m33).
inline constexpr u32 kAOParamProjectionM11 = 0;
inline constexpr u32 kAOParamProjectionM22 = 1;
inline constexpr u32 kAOParamProjectionM33 = 2;
inline constexpr u32 kAOParamProjectionM43 = 3;
inline constexpr u32 kAOParamInverseDepthWidth = 4;
inline constexpr u32 kAOParamInverseDepthHeight = 5;
inline constexpr u32 kAOParamInverseOcclusionWidth = 6;
inline constexpr u32 kAOParamInverseOcclusionHeight = 7;
inline constexpr u32 kAOParamRadius = 8;
inline constexpr u32 kAOParamStrength = 9;
inline constexpr u32 kAOParamFadeStart = 10;
inline constexpr u32 kAOParamFadeEnd = 11;

void BeginCommandList(VideoState &s);

// Replay and close the group stack on a command list that is open. Every list
// calls the second one immediately before end().
void BeginOpenEventsLocked(VideoState &s);
void EndOpenEventsLocked(VideoState &s);

// A group for a host pass whose caller holds s.mutex.
class EventScopeLocked : public rex::NonCopyable {
public:
  EventScopeLocked(VideoState &s, std::string_view name);
  ~EventScopeLocked();

private:
  VideoState &s_;
  bool pushed_ = false;
};

void DrainSlot(VideoState &s, u32 slot);

// DrainSlot for every slot, then frees whatever that parked and the whole
// texture backlog. Only while the GPU is idle.
void DrainAllSlots(VideoState &s);

// Discards the queued destroys without running them, for after the title
// memory they name is gone.
void ResetPendingDestroys(VideoState &s);

void AdvanceAndWaitReused(VideoState &s);

void SubmitOpenListLocked(VideoState &s);

void WaitSubmittedLists(VideoState &s);

void ResolveEffectiveTargets(VideoState &s, GuestTexture *&rt,
                             GuestTexture *&ds);

// Host scale of the target a draw renders to, 1 when nothing is bound.
void BoundTargetScale(VideoState &s, float &kx, float &ky);

plume::RenderFramebuffer *GetOrCreateFramebuffer(VideoState &s,
                                                 GuestTexture *rt,
                                                 GuestTexture *ds);

// area_filter averages a downscale whose ratio is not a whole number over each
// destination pixel's footprint, where it would otherwise take one bilinear tap.
bool CopySurfaceToTextureLocked(VideoState &s, GuestTexture *src,
                                GuestTexture *dst, const char *reason,
                                bool area_filter = false);
// What a draw samples for a texture bound in a slot: its pending resolve source
// while that still holds the content, else the texture itself.
GuestTexture *SampledTexture(const VideoState &s, GuestTexture *tex);
bool MaterializeOutboundLocked(VideoState &s, GuestTexture *source,
                               bool aliasable_only = false);
void MaterializeInboundLocked(VideoState &s, GuestTexture *dst);
void DetachSourceSurfaceLocked(VideoState &s, GuestTexture *texture);
// Render and depth targets live in not-zeroed placed heaps, and D3D12 rejects
// any read of one before a discard, clear or copy. Initializes a target still
// in UNKNOWN layout so a sample, resolve source or partial upload is legal.
void InitializeTargetLocked(VideoState &s, GuestTexture *t);
bool FullscreenChainClassLocked(const VideoState &s, const GuestTexture *t);

} // namespace bd::gpu
