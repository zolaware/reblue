/**
 * @file    engine/hud/hud_fade.h
 * @brief   Idle fade for the field HUD: the compass, the dungeon minimap and
 *          the party cards.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <atomic>

#include <rex/types.h>
#include <rex/utility.h>

namespace bd::engine {

class HudFade : public rex::NonCopyable {
public:
  static HudFade &Get();

  // Once per engine logic step.
  void Poll();

  // After the title unloaded. Shows the HUD again and clears the idle time.
  void Reset();

  // What each field HUD element multiplies its own authored alpha by. At 1 no
  // hook touches a register.
  float Alpha() const { return alpha_; }

  // Called by each draw hook of a HUD element that is on screen.
  void MarkDrawn();

  // Whether the party cards and their ailment icons are currently faded.
  bool PartyCardsFaded() const {
    return partyCardsFaded_.load(std::memory_order_relaxed);
  }
  void SetPartyCardsFaded(bool faded) {
    partyCardsFaded_.store(faded, std::memory_order_relaxed);
  }

private:
  HudFade() = default;

  float alpha_ = 1.0f;
  double idle_ = 0.0;
  double lastPoll_ = 0.0;
  std::atomic<double> lastDrawnAt_{0.0};
  std::atomic<bool> partyCardsFaded_{false};
};

} // namespace bd::engine
