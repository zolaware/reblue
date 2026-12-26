/**
 * @file    engine/iss/iss_frame.cpp
 * @brief   The full-screen fades of the event scenes between logic ticks.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#include <algorithm>
#include <cmath>
#include <cstddef>

#include <rex/ppc/hook.h>
#include <rex/types.h>

#include "core/mem.h"
#include "engine/graphics/tick_step.h"
#include "engine/iss/iss_event.h"

namespace bd::engine {

// Update sets color to the point time has reached, then steps time.
struct IssFrameFade_t {
  /* 0x00 */ be_f32 time;
  /* 0x04 */ be_f32 duration; // zero when no fade runs
  /* 0x08 */ be_f32 from[4];
  /* 0x18 */ be_f32 to[4];
  /* 0x28 */ be_f32 color[4];
};
REX_STATIC_ASSERT_SIZE(IssFrameFade_t, 0x38);

struct IssFrame_t {
  /* 0x000 */ IssCommonTask_t base;
  /* 0x088 */ u8 unk_0x088[0x14C - 0x088];
  /* 0x14C */ IssFrameFade_t fade;
  /* 0x184 */ u8 unk_0x184[0xA60 - 0x184];
};
static_assert(offsetof(IssFrame_t, fade) == 0x14C);
REX_STATIC_ASSERT_SIZE(IssFrame_t, 0xA60);

namespace {

// The fade time of every issFrame, by address.
TickSteps<1> g_fadeTimes;

} // namespace

} // namespace bd::engine

REX_DETOUR(issFrame__Update, void, (u32 task)) {
  const auto *frame = bd::mem::at<bd::engine::IssFrame_t>(task);
  if (!frame) {
    original(task);
    return;
  }
  const f32 before = frame->fade.time;
  original(task);
  bd::engine::g_fadeTimes.At(task).Record({before}, {f32(frame->fade.time)});
}

// Time is already a step ahead of the color. A fade that covers the screen runs
// towards the next tick's color, to be done in time for a cut. One that uncovers
// it runs towards this tick's color, since the cut behind it can come a tick
// after its start. The fade stays where it is while the frame is suspended. A
// fade of a single step is a flash or a cut and shows as it is.
REX_DETOUR(issFrame__DrawFade, void, (u32 task)) {
  auto *frame = bd::engine::InterpolationActive()
                    ? bd::mem::at<bd::engine::IssFrame_t>(task)
                    : nullptr;
  const auto *step = bd::engine::g_fadeTimes.Find(task);
  if (!frame || !step || f32(frame->fade.time) != step->to[0] ||
      f32(frame->fade.duration) <=
          std::max(step->to[0] - step->from[0], 0.0f)) {
    original(task);
    return;
  }
  const bd::engine::IssFrameFade_t held = frame->fade;
  f32 time = step->Current() ? step->Now()[0] : step->to[0];
  if (held.to[3] < held.from[3])
    time -= step->to[0] - step->from[0];
  const f32 t = std::clamp(time / f32(held.duration), 0.0f, 1.0f);
  for (int i = 0; i < 4; ++i)
    frame->fade.color[i] = std::lerp(f32(held.from[i]), f32(held.to[i]), t);
  original(task);
  frame->fade = held;
}
