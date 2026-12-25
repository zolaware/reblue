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

#include <mutex>
#include <string_view>

#include <rex/types.h>
#include <rex/utility.h>

#include "gpu/nri_interface.h"

#include "gpu/device.h"

namespace bd::gpu {

struct CopyPushConstants {
  u32 resourceDescriptorIndex;
  float param0;
  float param1;
};

// Size of the helper push constant block both backends reserve. The copy
// passes write CopyPushConstants into its first 12 bytes.
inline constexpr u32 kCopyPushConstantBlockSize = 64;

bool BeginCommandList(VideoState &s);

// Every open list calls this immediately before End().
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

// Drains every slot, then frees whatever that parked and the whole texture
// backlog. Only while the GPU is idle.
void DrainAllSlots(VideoState &s);

// Moves on to the next slot, waits for its fence, releases the lock and drains
// the slot.
void AdvanceFrame(VideoState &s, std::unique_lock<std::mutex> &lock);

bool SubmitOpenListLocked(VideoState &s, const SwapChainImage *image = nullptr);

void WaitSubmittedLists(VideoState &s);

void ResolveEffectiveTargets(VideoState &s, GuestTexture *&rt,
                             GuestTexture *&ds);

// Host scale of the target a draw renders to, 1 when nothing is bound.
void BoundTargetScale(VideoState &s, float &kx, float &ky);

// area_filter averages a downscale whose ratio is not a whole number over each
// destination pixel's footprint, where it would otherwise take one bilinear tap.
bool CopySurfaceToTextureLocked(VideoState &s, GuestTexture *src,
                                GuestTexture *dst, const char *reason,
                                bool area_filter = false);
// What a draw samples for a texture bound in a slot: its pending resolve source
// while that still holds the content, else the texture itself.
GuestTexture *SampledTexture(const VideoState &s, GuestTexture *tex);
void MaterializeOutboundLocked(VideoState &s, GuestTexture *source,
                               bool aliasable_only = false);
void MaterializeInboundLocked(VideoState &s, GuestTexture *dst);
void DetachSourceSurfaceLocked(VideoState &s, GuestTexture *texture);
// Clears a target whose content is undefined, so a sample, resolve source or
// partial upload is legal. Unbinds the draw targets when it does.
void InitializeTargetLocked(VideoState &s, GuestTexture *t);
// Draws one triangle over the whole of target, or over the resolve level and
// face of a cube, and leaves nothing bound.
bool DrawFullscreenLocked(VideoState &s, GuestTexture &target,
                          const nri::Pipeline &pipeline, const void *constants,
                          u32 constants_size);

} // namespace bd::gpu
