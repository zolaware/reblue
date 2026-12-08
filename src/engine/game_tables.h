/**
 * @file    engine/game_tables.h
 * @brief   The item and skill tables DatabaseTask has already parsed, and
 *          lookups in them.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <string>

#include <rex/types.h>

namespace bd::engine {

// Both tables are flat arrays the engine searches linearly by an id field. The
// item table holds the records the equipment array and the item save data
// index, and ITEM__TABLE__FindById is fed one everywhere the camp screens
// call it. The skill table is a different array with its own record size.
//
// The name each record carries is already in the active language, so reading
// them beats parsing the shipped .u16 files ourselves.
//
// A lookup by id is a linear scan, so call it once per subject per frame
// rather than per draw.
class GameTables {
public:
  static GameTables &Get();

  // An engine wide string at an absolute address, for records that carry a name
  // pointer of their own. Empty when the pointer does not resolve.
  static std::string Name(u32 stringVA);

  // Empty when the table is not loaded or the id is not in it.
  std::string ItemName(u32 id) const;
  std::string SkillName(u32 id) const;

  // Engine address of the record, or zero.
  u32 ItemRecord(u32 id) const;
  u32 SkillRecord(u32 id) const;

private:
  GameTables() = default;
};

} // namespace bd::engine
