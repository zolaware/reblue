/**
 * @file    engine/gmk/item_drop.h
 * @brief   The engine's Gmk::ItemDrop, the item name a gimmick shows when it
 *          drops its item.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <rex/types.h>

#include "engine/task.h"

namespace bd::engine {

class ItemDrop : public Task {
public:
  ItemDrop() = default;
  explicit ItemDrop(u32 address) : Task(address) {}

  // The item name text of the last tick, defined in item_drop.cpp.
  struct HostState;

  // Before the title launches.
  static void AttachTitle();

  // After the title unloaded. Clears the captured text without freeing its
  // scratch block.
  static void DetachTitle();
};

} // namespace bd::engine
