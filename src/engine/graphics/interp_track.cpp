/**
 * @file    engine/graphics/interp_track.cpp
 * @brief   Cut detection of the view tracks.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "engine/graphics/interp_track.h"

#include <cmath>

#include "engine/iss/iss_event.h"

namespace bd::engine {

void MatrixTrack::DetectCut() {
  float pe[3], ce[3];
  EyeFromView(prev, pe);
  EyeFromView(curr, ce);
  const float step = std::sqrt(DistSq(pe, ce));
  FrameInterp &interp = FrameInterp::Get();
  const bool steered = !derived && interp.SteeredThisTick();
  if (steered) {
    gauge.avgStep = StepGauge::Blend(gauge.avgStep, step);
    gauge.cutRun = 0;
    cut = false;
    return;
  }
  const bool turned = MinRowDot(curr, prev) < kViewCutRotDot;
  const bool discontinuous = IssEvent::SceneEngaged() &&
                             step > kEventViewCutStep &&
                             spacing > kEventCutSpacing;
  cut = gauge.Roll(step, spacing, discontinuous, turned);
  if (cut && !derived)
    interp.MarkCut();
}

} // namespace bd::engine
