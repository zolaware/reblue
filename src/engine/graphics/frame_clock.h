/**
 * @file    engine/graphics/frame_clock.h
 * @brief   Fixed 30Hz logic tick clock for the fps unlock.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <rex/types.h>

namespace bd::engine {

inline constexpr double kTickSeconds = 1.0 / 30.0;

void Advance();

// Latched once per frame by Advance, since the hooks ask on every draw.
bool InterpolationActive();

bool TickDue();

float Alpha();

u64 TickCount();

// Around the task updates of a tick, during which the render thread still draws
// the last frame. Game thread.
void BeginTickUpdate();
void EndTickUpdate();
bool InTickUpdate();

double FrameTime();

double FrameDelta();

void PublishRenderClock();
void BindRenderThread();
bool IsRenderThread();

// Counts the frames handed to the render thread.
u64 RenderFrame();

} // namespace bd::engine
