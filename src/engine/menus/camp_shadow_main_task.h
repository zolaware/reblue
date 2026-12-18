/**
 * @file    engine/menus/camp_shadow_main_task.h
 * @brief   The camp Shadow and Skill screen task, and the character and class
 *          lists of its Shadow flow.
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

// The states of Camp__Shadow__MainTask__SetState that the Shadow entry opens
// on, the portrait column and the class list beside it.
enum class CampShadowState : u32 {
  Character = 1,
  Class = 2,
};

class CampShadowMainTask : public Task {
public:
  CampShadowMainTask() = default;
  explicit CampShadowMainTask(u32 address) : Task(address) {}

  CampShadowState State() const;

  // Camp__Shadow__MainTask__ctor's last argument, set when the camp top's
  // Skill entry built the task rather than its Shadow entry. Only the Shadow
  // flow backs out of the class list to the portraits.
  bool SkillEntry() const;

  // The list the state hands the pad to.
  AnimeMenu Menu(CampShadowState state) const;

  // Before the title launches.
  static void AttachTitle();

  // After the title unloaded. Clears a character switch under way.
  static void DetachTitle();
};

} // namespace bd::engine
