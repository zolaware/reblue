/**
 * @file    engine/script/imp_item_skill.h
 * @brief   The engine's ImpItemSkill, the ScriptManTask child that builds the
 *          item table, the skill table and the effect pool from their files,
 *          and the reload that builds them again.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <string>

#include <rex/types.h>

#include "engine/task.h"

namespace bd::engine {

class ImpItemSkill : public Task {
public:
  ImpItemSkill() = default;
  explicit ImpItemSkill(u32 address) : Task(address) {}

  // Any thread. Posts a request to the engine thread to destroy the task and
  // build it again, so the tables are read from their files once more.
  // Refused, with the reason logged, unless the field is idle. Returns the
  // number TablesReload reports the outcome under.
  static u64 ReloadTables();

  // How a reload ended. Idle for a number that was never asked for, and
  // Running from the moment the task is marked dead until the check of the
  // rebuilt tables is done.
  struct TablesReloadOutcome {
    enum class State : u8 { Idle, Running, Applied, Refused, Failed };
    State state = State::Idle;
    std::string text;
  };

  // Any thread. The outcome of a request ReloadTables returned. The last 16
  // are kept.
  static TablesReloadOutcome TablesReload(u64 request);

  // Any thread. The reason a reload would be refused now, empty when none
  // would. It is read each step while watching is on, and is empty before the
  // first reading.
  static std::string TablesReloadBlocker();
  static void WatchTablesReload(bool on);

  // Engine thread only, from the bdMainGameStep detour after the step. Takes
  // the reload ReloadTables began and drives it one logic tick at a time.
  static void PollTablesReload();

  // Before the title launches.
  static void AttachTitle();

  // After the title unloaded. Clears a tables reload under way without
  // touching game memory.
  static void DetachTitle();
};

} // namespace bd::engine
