/**
 * @file    engine/graphics/beam_step.h
 * @brief   The jumps of a beam that are shown at once instead of blended.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <cmath>
#include <cstddef>

#include <rex/types.h>

#include "engine/graphics/camera_view.h"
#include "engine/graphics/tick_step.h"

namespace bd::engine {

// For a step that starts with the beam's start and end point, on the first draw
// of a tick. The limits are what the beam's normal movement stays within in one
// tick. A beam that turns moves its far end a long way at the same length, so
// the length tells when something cuts it or lets it through.
template <size_t N>
void SnapBeamJump(TickStep<N> &step, f32 maxMove, f32 maxStretch) {
  static_assert(N >= 6);
  constexpr f32 kMinTurnCos = 0.5f; // past 60 degrees the blend looks short
  using Values = typename TickStep<N>::Values;
  const auto length = [](const Values &v) {
    return std::hypot(v[3] - v[0], v[4] - v[1], v[5] - v[2]);
  };
  const Values &from = step.from;
  const Values &to = step.to;
  const f32 before = length(from);
  const f32 after = length(to);
  f32 dot = 0.0f;
  for (size_t i = 0; i < 3; ++i)
    dot += (from[i + 3] - from[i]) * (to[i + 3] - to[i]);
  const f32 move =
      std::hypot(to[0] - from[0], to[1] - from[1], to[2] - from[2]);
  if (CameraView::MainCut() || move > maxMove ||
      dot < before * after * kMinTurnCos) {
    step.Snap();
  } else if (std::fabs(after - before) > maxStretch) {
    for (size_t i = 3; i < 6; ++i)
      step.from[i] = to[i];
  }
}

} // namespace bd::engine
