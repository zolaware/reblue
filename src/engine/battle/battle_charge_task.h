/**
 * @file    engine/battle/battle_charge_task.h
 * @brief   The battle's turn order window.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#pragma once

namespace bd::engine {

class BtlChargeTask {
public:
  // Once per bdMainGameStep iteration, before the engine's logic block. Hides
  // the window when its closing slide has been drawn to the end.
  static void OnGameStep();
};

} // namespace bd::engine
