/**
 * @file    engine/field_camera.h
 * @brief   Raw mouse look on the field camera.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#pragma once

#include <chrono>

#include <rex/types.h>

namespace bd::engine {

// Motion taken after a longer gap than this is discarded, to prevent a jump
// when look resumes.
inline constexpr auto kStaleLook = std::chrono::milliseconds(250);

// Radians of turn per count of mouse motion, with the invert settings
// applied. Yaw follows dx and pitch follows dy.
struct LookGain {
  f32 yaw = 0.0f;
  f32 pitch = 0.0f;
};

LookGain MouseLookGain();

struct PendingLook {
  f32 yaw = 0.0f;
  f32 pitch = 0.0f;
  f32 pivot[3] = {};
};

bool PendingMouseLook(u64 tick, f32 alpha, PendingLook &out);

// After the title unloaded. Clears the published look and the pitch latches.
void ResetFieldCamera();

} // namespace bd::engine
