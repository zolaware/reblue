/**
 * @file    engine/menus/camp_main_task.h
 * @brief   The camp screen's root task and the footer task hanging off it,
 *          which between them own every band the camp screens draw into.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#pragma once

#include <cstddef>
#include <optional>
#include <vector>

#include <rex/types.h>

#include "engine/d2anime/d2anime_task.h"
#include "engine/chara/ply_task.h"
#include "engine/task.h"

namespace bd::engine {

class CampFtrTask : public Task {
public:
  CampFtrTask() = default;
  explicit CampFtrTask(u32 address) : Task(address) {}

  // d2anime\L_ftr.csv, the prompt band along the bottom.
  D2AnimeTask Layout() const;

  // The band's Confirm and Cancel prompts, shown at the CSV's own alpha.
  void SetConfirmCancelShown(bool on) const;
};

class CampDataTask : public Task {
public:
  CampDataTask() = default;
  explicit CampDataTask(u32 address) : Task(address) {}

  std::optional<u32> CategoryOf(u32 itemId) const;

  // The enemy ids of the bestiary entries in file order. Empty when the task
  // or an entry is unreadable.
  std::optional<std::vector<u32>> EnemyDictionaryIds() const;
};

// Camp__MainTask__Update's state while the top menu holds the pad. The
// leader cycle runs only in it.
enum class CampMainState : u32 {
  TopMenu = 1,
};

class CampMainTask : public Task {
public:
  // The layouts bdCampMainTaskConstruct lists, in its order.
  static constexpr size_t kLayoutCount = 16;

  CampMainTask() = default;
  explicit CampMainTask(u32 address) : Task(address) {}

  static CampMainTask Get();

  CampMainState State() const;

  // The member whose row of the top menu's party list is under x, y, in menu
  // space.
  PlyTask PartyMemberAt(f32 x, f32 y) const;

  D2AnimeTask Layout(size_t i) const;

  D2AnimeTask TopMenu() const;

  CampFtrTask Ftr() const;

  CampDataTask Data() const;

  // Before the title launches.
  static void AttachTitle();

  // After the title unloaded. Clears a pending leader click and releases the
  // version footnote without touching game memory.
  static void DetachTitle();
};

} // namespace bd::engine
