/**
 * @file    engine/iss/lip_player.cpp
 * @brief   Lip sync smoothing for event scenes at an unlocked frame rate.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "engine/iss/lip_player.h"

#include <algorithm>
#include <cmath>

#include <rex/ppc/hook.h>
#include <rex/types.h>

#include "engine/graphics/frame_clock.h"
#include "engine/iss/iss_event.h"

namespace bd::engine {

namespace {

constexpr u32 kLipPlaying = 1;

f64 StaircaseGain(f64 db) {
  if (db >= -15.0)
    return 1.0;
  if (db < -40.0)
    return 0.4;
  return 1.0 + std::floor((db + 15.0) / 5.0) * 0.1;
}

f64 ContinuousGain(f64 db) {
  return std::clamp(0.4 + (db + 45.0) * (0.6 / 30.0), 0.4, 1.0);
}

} // namespace

void LipPlayer_t::SmoothAmp() {
  if (u32(state) != kLipPlaying)
    return;
  auto *lipClip = clip.GetHost();
  if (!lipClip)
    return;
  const f32 at = cursor;
  const u32 count = lipClip->recordCount;
  const u32 idx = u32(at) * 2;
  const auto *records = lipClip->records.GetHost();
  if (!records || idx >= count)
    return;
  const u32 next = idx + 2 < count ? idx + 2 : idx;
  const f64 db0 = i32(records[idx].level);
  const f64 db1 = i32(records[next].level);
  const f64 frac = at - std::floor(at);
  const f64 cont =
      ContinuousGain(db0) + (ContinuousGain(db1) - ContinuousGain(db0)) * frac;
  amp = f32(cont * (f32(amp) / StaircaseGain(db0)));
}

} // namespace bd::engine

REX_DETOUR(LipPlayerApply, void, (bd::engine::LipPlayer_t * lip, u32 outFlag)) {
  auto *owner = lip ? lip->owner.GetHost() : nullptr;
  const u32 prevVis = lip ? lip->prevViseme : 0;
  const f32 blendBefore = owner ? f32(owner->blend) : 0.0f;
  original(lip, outFlag);
  if (!owner || !bd::engine::InterpolationActive())
    return;
  const u32 vis = lip->viseme;
  if (vis != prevVis && vis != 0 && prevVis != 0)
    owner->blend = blendBefore;
}

REX_DETOUR(LipPlayerSample, void, (bd::engine::LipPlayer_t * lip)) {
  original(lip);
  if (!lip || !bd::engine::InterpolationActive() ||
      bd::engine::IssEvent::LiveCount() == 0)
    return;
  lip->SmoothAmp();
}
