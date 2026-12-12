/**
 * @file    engine/gmk/item_set.cpp
 * @brief   Lookup in the item set table bdItemSetTableLoad holds resident.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "engine/gmk/item_set.h"

#include "core/memory_helpers.h"
#include "engine/state_layout.h"

namespace bd::engine {

ItemSet ItemSet::Find(u32 placement) {
  const auto *table = mem::try_at<const ItemSetTable_t>(addr::kItemSetTable);
  if (!table)
    return {};
  const i32 count = static_cast<i32>(table->count);
  const u32 records = static_cast<u32>(table->records);
  for (i32 i = 0; i < count && records; ++i) {
    const u32 address =
        records + static_cast<u32>(i) * sizeof(ItemSetRecord_t);
    const auto *record = mem::try_at<const ItemSetRecord_t>(address);
    if (!record)
      return {};
    if (static_cast<u32>(record->placement) == placement)
      return ItemSet(address);
  }
  return {};
}

ItemSet::operator bool() const {
  return address_ &&
         mem::try_at<const ItemSetRecord_t>(address_) != nullptr;
}

u32 ItemSet::Item() const {
  const auto *record = mem::try_at<const ItemSetRecord_t>(address_);
  return record ? static_cast<u32>(record->item) : 0;
}

u32 ItemSet::Count() const {
  const auto *record = mem::try_at<const ItemSetRecord_t>(address_);
  return record ? static_cast<u32>(record->count) : 0;
}

} // namespace bd::engine
