/**
 * @file    engine/script/script_window.cpp
 * @brief   The script window fade at an unlocked frame rate.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "engine/script/script_window.h"

#include <algorithm>

#include <rex/ppc/hook.h>
#include <rex/types.h>

#include "engine/graphics/frame_clock.h"

namespace bd::engine {

namespace {

constexpr f32 kFadeStep = 0.1f;

} // namespace

bool ScriptWindow_t::Fading() const {
  const ScriptWindowState s = state;
  return s == ScriptWindowState::Opening || s == ScriptWindowState::Closing;
}

f32 ScriptWindow_t::FadeAt(f32 alpha) const {
  const f32 held = fade;
  const f32 step = kFadeStep * alpha;
  return ScriptWindowState(state) == ScriptWindowState::Opening
             ? std::min(held + step, 1.0f)
             : std::max(held - step, 0.0f);
}

} // namespace bd::engine

REX_DETOUR(ScriptWindow__Draw, void, (bd::engine::ScriptWindow_t * window)) {
  bd::engine::ScriptWindow_t *wnd =
      bd::engine::InterpolationActive() ? window : nullptr;
  if (!wnd || !wnd->Fading()) {
    original(window);
    return;
  }
  const f32 held = wnd->fade;
  wnd->fade = wnd->FadeAt(bd::engine::Alpha());
  original(window);
  wnd->fade = held;
}
