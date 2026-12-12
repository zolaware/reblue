/**
 * @file    engine/gmk/item_set.h
 * @brief   One row of item_set_table.csv, the item and count a quest_patch
 *          puts in place of a scripted add.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <cstddef>

#include <rex/types.h>

namespace bd::engine {

// The table bdItemSetTableLoad fills.
struct ItemSetTable_t {
  /* 0x00 */ be_u32 count;
  /* 0x04 */ be_u32 records;
};
static_assert(offsetof(ItemSetTable_t, count) == 0x00);
static_assert(offsetof(ItemSetTable_t, records) == 0x04);

struct ItemSetRecord_t {
  /* 0x00 */ be_u32 placement;
  /* 0x04 */ be_u32 item;
  /* 0x08 */ be_u32 count;
};
static_assert(offsetof(ItemSetRecord_t, item) == 0x04);
static_assert(offsetof(ItemSetRecord_t, count) == 0x08);
REX_STATIC_ASSERT_SIZE(ItemSetRecord_t, 0x0C);

class ItemSet {
public:
  // The item values that stand for gold and for medals.
  static constexpr u32 kGold = 1000;
  static constexpr u32 kMedals = 2000;

  ItemSet() = default;
  explicit ItemSet(u32 address) : address_(address) {}

  // The row a quest_patch names by its placement.
  static ItemSet Find(u32 placement);

  explicit operator bool() const;

  u32 Item() const;
  u32 Count() const;

private:
  u32 address_ = 0;
};

} // namespace bd::engine
