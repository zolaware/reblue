/**
 * @file    audio/mix.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause - see LICENSE
 */
#include "core/memory_helpers.h"

#include <cstddef>

#include <rex/ppc/hook.h>
#include <rex/types.h>

namespace bd::audio {
namespace {

constexpr u32 kX3DVolReverbManaged = 1;

// The game's X3DVOL wrapper around the X3DAudio emitter and listener. The
// matrix is the per-channel reverb send row X3DVOL::SetX3DVol fills when the
// flag says the send is managed.
struct X3DVol_t {
  /* 0x000 */ u8 _pad000[0x188];
  /* 0x188 */ be_f32 reverbMatrix[6];
  /* 0x1A0 */ u8 _pad1A0[0x1A4 - 0x1A0];
  /* 0x1A4 */ be_u32 reverbFlag;
};
static_assert(offsetof(X3DVol_t, reverbMatrix) == 0x188);
static_assert(offsetof(X3DVol_t, reverbFlag) == 0x1A4);

void ClearUnmanagedReverbSend(u32 x3dVol) {
  auto *vol = mem::try_at<X3DVol_t>(x3dVol);
  if (!vol || u32(vol->reverbFlag) == kX3DVolReverbManaged)
    return;
  for (be_f32 &send : vol->reverbMatrix)
    send = 0.0f;
}

} // namespace
} // namespace bd::audio

REX_DETOUR(X3DVOL_SetX3DVol, u32, (u32 x3dVol)) {
  const u32 result = original(x3dVol);
  bd::audio::ClearUnmanagedReverbSend(x3dVol);
  return result;
}
