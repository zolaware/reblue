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

inline constexpr u32 kCopyPushConstantBlockSize = 64;

bool BeginCommandList(VideoState &s);

// Call immediately before every End of an open list.
void EndOpenEventsLocked(VideoState &s);

// The caller holds s.mutex.
class EventScopeLocked : public rex::NonCopyable {
public:
  EventScopeLocked(VideoState &s, std::string_view name);
  ~EventScopeLocked();

private:
  VideoState &s_;
  bool pushed_ = false;
};

// Only while the GPU is idle.
void DrainAllSlots(VideoState &s);

// Releases the lock before it drains the slot.
void AdvanceFrame(VideoState &s, std::unique_lock<std::mutex> &lock);

bool SubmitOpenListLocked(VideoState &s, const SwapChainImage *image = nullptr);

void WaitSubmittedLists(VideoState &s);

void ResolveEffectiveTargets(VideoState &s, GuestTexture *&rt,
                             GuestTexture *&ds);

void BoundTargetScale(VideoState &s, float &kx, float &ky);

bool CopySurfaceToTextureLocked(VideoState &s, GuestTexture *src,
                                GuestTexture *dst, const char *reason,
                                bool area_filter = false);
GuestTexture *SampledTexture(const VideoState &s, GuestTexture *tex);
void MaterializeOutboundLocked(VideoState &s, GuestTexture *source,
                               bool aliasable_only = false);
void MaterializeInboundLocked(VideoState &s, GuestTexture *dst);
void DetachSourceSurfaceLocked(VideoState &s, GuestTexture *texture);
// Unbinds the draw targets when it clears.
void InitializeTargetLocked(VideoState &s, GuestTexture *t);
// Draws into the resolve level and face of a cube. Leaves nothing bound.
bool DrawFullscreenLocked(VideoState &s, GuestTexture &target,
                          const nri::Pipeline &pipeline, const void *constants,
                          u32 constants_size);

} // namespace bd::gpu
