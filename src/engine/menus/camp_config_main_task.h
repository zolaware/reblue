/**
 * @file    engine/menus/camp_config_main_task.h
 * @brief   The stock camp Config screen task and the page layouts it loads.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#pragma once

#include <cstddef>

#include <rex/types.h>

#include "engine/d2anime/d2anime_task.h"
#include "engine/task.h"

namespace bd::engine {

enum class CampConfigState : u32 {
  Page1 = 2,
  Page2 = 3,
  Exit = 6,
  // A state the stock dispatcher has no case for. Parked here it still ticks
  // its children, and that tick drives reblue's menu task, while its own page
  // handlers never run and cannot fight the menu for input.
  Inert = 8,
};

class CampConfigMainTask : public Task {
public:
  // The CSVs bdCampConfigDataLoad loads, in the order it lists them.
  static constexpr size_t kPageCount = 11;

  CampConfigMainTask() = default;
  explicit CampConfigMainTask(u32 address) : Task(address) {}

  CampConfigState State() const;
  void SetState(CampConfigState state);

  D2AnimeTask Page(size_t i) const;
};

} // namespace bd::engine
