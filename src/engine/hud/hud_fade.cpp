/**
 * @file    engine/hud/hud_fade.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "engine/hud/hud_fade.h"

#include <algorithm>
#include <chrono>

#include <rex/ppc/context.h>
#include <rex/types.h>
#include <rex/ppc/midasm.h>

#include "engine/d2anime/anime_data.h"
#include "engine/d2anime/anime_input.h"
#include "core/cvar_table.h"
#include "engine/hud/simple_status_task.h"
#include "engine/settings/settings.h"

namespace {

using Clock = std::chrono::steady_clock;

constexpr double kFadeOutSeconds = 0.6;
constexpr double kFadeInSeconds = 0.15;

// Face and shoulder only, so walking does not count as attention.
constexpr bd::engine::Button kWakeButtons[] = {
    bd::engine::Button::A,  bd::engine::Button::B,  bd::engine::Button::X,
    bd::engine::Button::Y,  bd::engine::Button::LT, bd::engine::Button::RT,
    bd::engine::Button::LB, bd::engine::Button::RB};

// The compass, the minimap and the party cards each report themselves while
// they are up, so between them they say whether the HUD is on screen. A window
// rather than a count of steps: the compass reports per rendered frame and the
// cards on the 30Hz logic tick, so above 30fps a count reaches any threshold
// the cards alone can never clear.
constexpr double kOffScreenSeconds = 0.25;

// SimpleStatusTask mode 0 is field, 1 battle.
constexpr u32 kModeField = 0;
constexpr int kPartyRowCount = 5;

double NowSeconds() {
  static const Clock::time_point kEpoch = Clock::now();
  return std::chrono::duration<double>(Clock::now() - kEpoch).count();
}

bool AnyWakeButtonHeld() {
  for (bd::engine::Button b : kWakeButtons)
    if (bd::engine::ButtonHeld(b))
      return true;
  return false;
}

void ScaleHudColor(PPCRegister &color) {
  bd::engine::HudFade::Get().MarkDrawn();
  const float a = bd::engine::HudFade::Get().Alpha();
  if (a >= 1.0f)
    return;
  const u32 argb = color.u32;
  const u32 alpha = static_cast<u32>(((argb >> 24) & 0xFF) * a + 0.5f);
  color.u64 = (alpha << 24) | (argb & 0x00FFFFFF);
}

} // namespace

namespace bd::engine {

HudFade &HudFade::Get() {
  static HudFade s;
  return s;
}

void HudFade::MarkDrawn() {
  lastDrawnAt_.store(NowSeconds(), std::memory_order_relaxed);
}

void HudFade::Reset() {
  alpha_ = 1.0f;
  idle_ = 0.0;
  lastPoll_ = 0.0;
  lastDrawnAt_.store(0.0, std::memory_order_relaxed);
  partyCardsFaded_.store(false, std::memory_order_relaxed);
}

void HudFade::Poll() {
  const double now = NowSeconds();
  const double dt =
      lastPoll_ > 0.0 ? std::clamp(now - lastPoll_, 0.0, 0.25) : 0.0;
  lastPoll_ = now;

  const auto mode = static_cast<HudMode>(bd::cvars::Get().hud_mode.Get());
  if (mode == HudMode::Hidden) {
    idle_ = 0.0;
    alpha_ = 0.0f;
    return;
  }
  if (mode == HudMode::Always) {
    idle_ = 0.0;
    alpha_ = 1.0f;
    return;
  }

  // Gated on the draws, not on engine state: EngineMode reads Loading while BD
  // streams, which is the whole time you walk.
  const double drawnAt = lastDrawnAt_.load(std::memory_order_relaxed);
  if (now - drawnAt >= kOffScreenSeconds) {
    idle_ = 0.0;
    alpha_ = 1.0f;
    return;
  }

  idle_ = AnyWakeButtonHeld() ? 0.0 : idle_ + dt;

  const double target = idle_ > bd::cvars::Get().hud_fade_delay.Get() ? 0.0 : 1.0;
  const double step = dt / (target > alpha_ ? kFadeInSeconds : kFadeOutSeconds);
  alpha_ = static_cast<float>(
      std::clamp(alpha_ + std::clamp(target - alpha_, -step, step), 0.0, 1.0));
}

} // namespace bd::engine

// The ailment icons ride the party cards but blink through their own color, so
// they follow the cards' fade rather than the idle clock. The flag keeps the
// battle result screen's icons out of it.
REX_MIDASM_HOOK(bdStatusAilmentIconFadeHook, (PPCRegister &r8)) {
  if (!bd::engine::HudFade::Get().PartyCardsFaded())
    return;
  const float a = bd::engine::HudFade::Get().Alpha();
  const u32 argb = r8.u32;
  const u32 alpha = static_cast<u32>(((argb >> 24) & 0xFF) * a + 0.5f);
  r8.u64 = (alpha << 24) | (argb & 0x00FFFFFF);
}
REX_MIDASM_AT(bdStatusAilmentIconFadeHook, kbdStatusAilmentIconFadeHook, after,
              r8);

REX_MIDASM_HOOK(bdCompassFadeHook, (PPCRegister &r30)) { ScaleHudColor(r30); }
REX_MIDASM_AT(bdCompassFadeHook, kbdCompassFadeHook, after, r30);

REX_MIDASM_HOOK(bdMiniMapWidgetFadeHook, (PPCRegister &r27)) { ScaleHudColor(r27); }
REX_MIDASM_AT(bdMiniMapWidgetFadeHook, kbdMiniMapWidgetFadeHook, after, r27);

REX_MIDASM_HOOK(bdMiniMapMarkerFadeHook, (PPCRegister &r30)) { ScaleHudColor(r30); }
REX_MIDASM_AT(bdMiniMapMarkerFadeHook, kbdMiniMapMarkerFadeHook, after, r30);

REX_MIDASM_HOOK(bdMiniMapLayerFadeHook, (PPCRegister &r31)) { ScaleHudColor(r31); }
REX_MIDASM_AT(bdMiniMapLayerFadeHook, kbdMiniMapLayerFadeHook, after, r31);

// A CSV transition drives the same 'alpha', so the write repeats every frame to
// run last. 'SpAlpha' and 'SpColor' are the battle-only tension bar.
REX_MIDASM_HOOK(bdPartyCardFadeHook, (u32 statusTask)) {
  const bd::engine::SimpleStatusTask task(statusTask);

  const bool shown = task.Anime().IsVisible() && task.Mode() == kModeField;
  auto &hud = bd::engine::HudFade::Get();
  if (shown)
    hud.MarkDrawn();

  const float a = hud.Alpha();
  const bool fade = a < 1.0f && shown;
  if (!fade && !hud.PartyCardsFaded())
    return;
  hud.SetPartyCardsFaded(fade);

  const double alpha = (fade ? a : 1.0f) * 255.0;
  for (int row = 0; row < kPartyRowCount; ++row) {
    bd::engine::AnimeData bag = task.RowVarBag(static_cast<size_t>(row));
    if (bag)
      bag.SetFloat("alpha", alpha);
  }
}
REX_MIDASM_AT(bdPartyCardFadeHook, kbdPartyCardFadeHook, before, r29);
