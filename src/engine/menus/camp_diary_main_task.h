/**
 * @file    engine/menus/camp_diary_main_task.h
 * @brief   The camp Encyclopedia screen task, owner of the record screens and
 *          of the top strip that selects between them.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#pragma once

#include <cstddef>

#include <rex/types.h>

#include "engine/d2anime/anime_menu.h"
#include "engine/d2anime/d2anime_task.h"
#include "engine/task.h"

namespace bd::engine {

// The Encyclopedia screen's state. The stock entries map to 2, 3, 4, 7 and
// 0xB. Achievements is past the last case of all three switches that read this
// field, so the engine leaves the frame to us while still running its own
// Exit(1) on the way in and Enter(1) on the way out.
enum class CampDiaryState : u32 {
  Top = 1,
  Mgc = 0xB,
  // Every stock screen change passes through this one in either direction, and
  // the state stays here until the transition anime reports itself finished.
  Transition = 0x13,
  Achievements = 0x14,
};

class CampDiaryMainTask : public Task {
public:
  CampDiaryMainTask() = default;
  explicit CampDiaryMainTask(u32 address) : Task(address) {}

  CampDiaryState State() const;

  // The screen a running transition is playing. Reset past the last slot once
  // that transition ends, so a stale index addresses nothing.
  u32 TransScreen() const;

  D2AnimeTask Screen(size_t i) const;

  AnimeMenu TopMenu() const;

  // After the title unloaded. Releases the achievement entry's screens and
  // its rows without touching game memory.
  static void ResetHostState();
};

} // namespace bd::engine
