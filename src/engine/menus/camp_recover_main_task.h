/**
 * @file    engine/menus/camp_recover_main_task.h
 * @brief   The camp Heal screen task, and the two lists it switches between.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#pragma once

#include <rex/types.h>

#include "engine/d2anime/anime_menu.h"
#include "engine/task.h"

namespace bd::engine {

// The two states of Camp__Recover__MainTask__SetState the screen opens
// between. Both draw L_rvr_top.csv, the item list on the left and the caster
// list on the right, and hand the pad to one of them.
enum class CampRecoverState : u32 {
  UseItem = 1,
  CastSpell = 3,
};

class CampRecoverMainTask : public Task {
public:
  CampRecoverMainTask() = default;
  explicit CampRecoverMainTask(u32 address) : Task(address) {}

  CampRecoverState State() const;

  // The list the state hands the pad to.
  AnimeMenu Menu(CampRecoverState state) const;

  // Before the title launches.
  static void AttachTitle();

  // After the title unloaded. Clears a side switch under way.
  static void DetachTitle();
};

} // namespace bd::engine
