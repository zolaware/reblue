/**
 * @file    engine/item_categories.h
 * @brief   Which kind each inventory id is, taken from the category column of
 *          the shipped designer sheet bd_gamedat\\fix\\itm_drop.csv.
 *
 * The runtime record carries a category too, but in a field nobody has
 * decoded. The sheet ships with the game, its ITM numbers are the inventory
 * ids one for one, and it is the same data, so it is read at author time and
 * baked here rather than guessed at from names.
 *
 * Rows the sheet marks 廃止 (abolished) are left kNone: the id is real but the
 * content is dead, and those are the entries that read "Worthless Junk".
 */
#pragma once

#include <rex/types.h>

namespace bd::engine {

enum class CheatItemCategory : u8 {
  kNone = 0,
  kHeal,      // REC
  kUsable,    // USE
  kSpellbook, // SCR
  kArm,       // EQU:arm
  kFinger,    // EQU:finger
  kEar,       // EQU:ear
  kNeck,      // EQU:neck
  kChest,     // EQU:chest
  kValuable,  // EVT and GEM
};
inline constexpr u32 kCheatItemCategoryMaxId = 437;

// Indexed by inventory id; [0] is unused so an id indexes directly.
inline constexpr CheatItemCategory kCheatItemCategories[] = {
    CheatItemCategory::kNone, CheatItemCategory::kHeal, CheatItemCategory::kHeal, 
    CheatItemCategory::kHeal, CheatItemCategory::kHeal, CheatItemCategory::kValuable, 
    CheatItemCategory::kUsable, CheatItemCategory::kHeal, CheatItemCategory::kHeal, 
    CheatItemCategory::kHeal, CheatItemCategory::kHeal, CheatItemCategory::kHeal, 
    CheatItemCategory::kHeal, CheatItemCategory::kUsable, CheatItemCategory::kUsable, 
    CheatItemCategory::kUsable, CheatItemCategory::kUsable, CheatItemCategory::kHeal, 
    CheatItemCategory::kUsable, CheatItemCategory::kHeal, CheatItemCategory::kHeal, 
    CheatItemCategory::kUsable, CheatItemCategory::kHeal, CheatItemCategory::kHeal, 
    CheatItemCategory::kHeal, CheatItemCategory::kHeal, CheatItemCategory::kUsable, 
    CheatItemCategory::kUsable, CheatItemCategory::kHeal, CheatItemCategory::kUsable, 
    CheatItemCategory::kValuable, CheatItemCategory::kUsable, CheatItemCategory::kUsable, 
    CheatItemCategory::kUsable, CheatItemCategory::kUsable, CheatItemCategory::kEar, 
    CheatItemCategory::kEar, CheatItemCategory::kUsable, CheatItemCategory::kUsable, 
    CheatItemCategory::kUsable, CheatItemCategory::kUsable, CheatItemCategory::kUsable, 
    CheatItemCategory::kUsable, CheatItemCategory::kUsable, CheatItemCategory::kUsable, 
    CheatItemCategory::kUsable, CheatItemCategory::kUsable, CheatItemCategory::kValuable, 
    CheatItemCategory::kUsable, CheatItemCategory::kUsable, CheatItemCategory::kUsable, 
    CheatItemCategory::kUsable, CheatItemCategory::kEar, CheatItemCategory::kEar, 
    CheatItemCategory::kUsable, CheatItemCategory::kUsable, CheatItemCategory::kUsable, 
    CheatItemCategory::kUsable, CheatItemCategory::kUsable, CheatItemCategory::kUsable, 
    CheatItemCategory::kUsable, CheatItemCategory::kUsable, CheatItemCategory::kUsable, 
    CheatItemCategory::kHeal, CheatItemCategory::kUsable, CheatItemCategory::kValuable, 
    CheatItemCategory::kUsable, CheatItemCategory::kUsable, CheatItemCategory::kUsable, 
    CheatItemCategory::kHeal, CheatItemCategory::kValuable, CheatItemCategory::kUsable, 
    CheatItemCategory::kValuable, CheatItemCategory::kUsable, CheatItemCategory::kUsable, 
    CheatItemCategory::kUsable, CheatItemCategory::kValuable, CheatItemCategory::kHeal, 
    CheatItemCategory::kHeal, CheatItemCategory::kValuable, CheatItemCategory::kHeal, 
    CheatItemCategory::kHeal, CheatItemCategory::kValuable, CheatItemCategory::kHeal, 
    CheatItemCategory::kHeal, CheatItemCategory::kUsable, CheatItemCategory::kUsable, 
    CheatItemCategory::kChest, CheatItemCategory::kChest, CheatItemCategory::kValuable, 
    CheatItemCategory::kValuable, CheatItemCategory::kValuable, CheatItemCategory::kValuable, 
    CheatItemCategory::kValuable, CheatItemCategory::kUsable, CheatItemCategory::kArm, 
    CheatItemCategory::kArm, CheatItemCategory::kArm, CheatItemCategory::kChest, 
    CheatItemCategory::kChest, CheatItemCategory::kChest, CheatItemCategory::kUsable, 
    CheatItemCategory::kNone, CheatItemCategory::kNone, CheatItemCategory::kNone, 
    CheatItemCategory::kNone, CheatItemCategory::kNone, CheatItemCategory::kNone, 
    CheatItemCategory::kNone, CheatItemCategory::kSpellbook, CheatItemCategory::kSpellbook, 
    CheatItemCategory::kSpellbook, CheatItemCategory::kSpellbook, 
    CheatItemCategory::kSpellbook, CheatItemCategory::kSpellbook, 
    CheatItemCategory::kSpellbook, CheatItemCategory::kSpellbook, 
    CheatItemCategory::kSpellbook, CheatItemCategory::kSpellbook, 
    CheatItemCategory::kSpellbook, CheatItemCategory::kSpellbook, 
    CheatItemCategory::kSpellbook, CheatItemCategory::kSpellbook, 
    CheatItemCategory::kSpellbook, CheatItemCategory::kSpellbook, 
    CheatItemCategory::kSpellbook, CheatItemCategory::kSpellbook, 
    CheatItemCategory::kSpellbook, CheatItemCategory::kSpellbook, 
    CheatItemCategory::kSpellbook, CheatItemCategory::kSpellbook, 
    CheatItemCategory::kSpellbook, CheatItemCategory::kSpellbook, 
    CheatItemCategory::kSpellbook, CheatItemCategory::kSpellbook, 
    CheatItemCategory::kSpellbook, CheatItemCategory::kSpellbook, 
    CheatItemCategory::kSpellbook, CheatItemCategory::kSpellbook, 
    CheatItemCategory::kSpellbook, CheatItemCategory::kSpellbook, 
    CheatItemCategory::kSpellbook, CheatItemCategory::kSpellbook, 
    CheatItemCategory::kSpellbook, CheatItemCategory::kSpellbook, 
    CheatItemCategory::kSpellbook, CheatItemCategory::kSpellbook, 
    CheatItemCategory::kSpellbook, CheatItemCategory::kSpellbook, 
    CheatItemCategory::kSpellbook, CheatItemCategory::kSpellbook, 
    CheatItemCategory::kSpellbook, CheatItemCategory::kSpellbook, 
    CheatItemCategory::kSpellbook, CheatItemCategory::kSpellbook, 
    CheatItemCategory::kSpellbook, CheatItemCategory::kSpellbook, 
    CheatItemCategory::kSpellbook, CheatItemCategory::kSpellbook, 
    CheatItemCategory::kSpellbook, CheatItemCategory::kSpellbook, 
    CheatItemCategory::kSpellbook, CheatItemCategory::kSpellbook, 
    CheatItemCategory::kSpellbook, CheatItemCategory::kSpellbook, 
    CheatItemCategory::kSpellbook, CheatItemCategory::kSpellbook, 
    CheatItemCategory::kSpellbook, CheatItemCategory::kSpellbook, CheatItemCategory::kNone, 
    CheatItemCategory::kValuable, CheatItemCategory::kUsable, CheatItemCategory::kUsable, 
    CheatItemCategory::kNone, CheatItemCategory::kNone, CheatItemCategory::kNone, 
    CheatItemCategory::kNone, CheatItemCategory::kNone, CheatItemCategory::kNone, 
    CheatItemCategory::kNone, CheatItemCategory::kNone, CheatItemCategory::kNone, 
    CheatItemCategory::kNone, CheatItemCategory::kNone, CheatItemCategory::kNone, 
    CheatItemCategory::kNone, CheatItemCategory::kNone, CheatItemCategory::kNone, 
    CheatItemCategory::kNone, CheatItemCategory::kNone, CheatItemCategory::kNone, 
    CheatItemCategory::kNone, CheatItemCategory::kNone, CheatItemCategory::kChest, 
    CheatItemCategory::kChest, CheatItemCategory::kChest, CheatItemCategory::kValuable, 
    CheatItemCategory::kValuable, CheatItemCategory::kValuable, CheatItemCategory::kValuable, 
    CheatItemCategory::kNone, CheatItemCategory::kChest, CheatItemCategory::kChest, 
    CheatItemCategory::kChest, CheatItemCategory::kChest, CheatItemCategory::kValuable, 
    CheatItemCategory::kValuable, CheatItemCategory::kValuable, CheatItemCategory::kEar, 
    CheatItemCategory::kValuable, CheatItemCategory::kValuable, CheatItemCategory::kValuable, 
    CheatItemCategory::kValuable, CheatItemCategory::kValuable, CheatItemCategory::kValuable, 
    CheatItemCategory::kValuable, CheatItemCategory::kFinger, CheatItemCategory::kFinger, 
    CheatItemCategory::kFinger, CheatItemCategory::kValuable, CheatItemCategory::kChest, 
    CheatItemCategory::kNone, CheatItemCategory::kValuable, CheatItemCategory::kValuable, 
    CheatItemCategory::kValuable, CheatItemCategory::kValuable, CheatItemCategory::kValuable, 
    CheatItemCategory::kValuable, CheatItemCategory::kValuable, CheatItemCategory::kValuable, 
    CheatItemCategory::kValuable, CheatItemCategory::kArm, CheatItemCategory::kValuable, 
    CheatItemCategory::kValuable, CheatItemCategory::kValuable, CheatItemCategory::kChest, 
    CheatItemCategory::kChest, CheatItemCategory::kNeck, CheatItemCategory::kEar, 
    CheatItemCategory::kEar, CheatItemCategory::kEar, CheatItemCategory::kChest, 
    CheatItemCategory::kChest, CheatItemCategory::kChest, CheatItemCategory::kEar, 
    CheatItemCategory::kEar, CheatItemCategory::kEar, CheatItemCategory::kChest, 
    CheatItemCategory::kChest, CheatItemCategory::kChest, CheatItemCategory::kChest, 
    CheatItemCategory::kFinger, CheatItemCategory::kChest, CheatItemCategory::kChest, 
    CheatItemCategory::kChest, CheatItemCategory::kNeck, CheatItemCategory::kEar, 
    CheatItemCategory::kEar, CheatItemCategory::kEar, CheatItemCategory::kNeck, 
    CheatItemCategory::kNeck, CheatItemCategory::kNeck, CheatItemCategory::kNeck, 
    CheatItemCategory::kNeck, CheatItemCategory::kNeck, CheatItemCategory::kEar, 
    CheatItemCategory::kEar, CheatItemCategory::kEar, CheatItemCategory::kChest, 
    CheatItemCategory::kChest, CheatItemCategory::kChest, CheatItemCategory::kArm, 
    CheatItemCategory::kArm, CheatItemCategory::kArm, CheatItemCategory::kArm, 
    CheatItemCategory::kArm, CheatItemCategory::kFinger, CheatItemCategory::kFinger, 
    CheatItemCategory::kArm, CheatItemCategory::kArm, CheatItemCategory::kArm, 
    CheatItemCategory::kNeck, CheatItemCategory::kArm, CheatItemCategory::kArm, 
    CheatItemCategory::kArm, CheatItemCategory::kArm, CheatItemCategory::kArm, 
    CheatItemCategory::kNeck, CheatItemCategory::kFinger, CheatItemCategory::kFinger, 
    CheatItemCategory::kFinger, CheatItemCategory::kFinger, CheatItemCategory::kFinger, 
    CheatItemCategory::kArm, CheatItemCategory::kArm, CheatItemCategory::kArm, 
    CheatItemCategory::kNeck, CheatItemCategory::kNeck, CheatItemCategory::kNeck, 
    CheatItemCategory::kNeck, CheatItemCategory::kNeck, CheatItemCategory::kNeck, 
    CheatItemCategory::kNeck, CheatItemCategory::kNeck, CheatItemCategory::kNeck, 
    CheatItemCategory::kNeck, CheatItemCategory::kNeck, CheatItemCategory::kNeck, 
    CheatItemCategory::kNeck, CheatItemCategory::kNeck, CheatItemCategory::kNeck, 
    CheatItemCategory::kFinger, CheatItemCategory::kFinger, CheatItemCategory::kFinger, 
    CheatItemCategory::kFinger, CheatItemCategory::kFinger, CheatItemCategory::kFinger, 
    CheatItemCategory::kFinger, CheatItemCategory::kFinger, CheatItemCategory::kFinger, 
    CheatItemCategory::kFinger, CheatItemCategory::kNone, CheatItemCategory::kFinger, 
    CheatItemCategory::kArm, CheatItemCategory::kEar, CheatItemCategory::kNone, 
    CheatItemCategory::kNone, CheatItemCategory::kArm, CheatItemCategory::kArm, 
    CheatItemCategory::kChest, CheatItemCategory::kChest, CheatItemCategory::kEar, 
    CheatItemCategory::kEar, CheatItemCategory::kFinger, CheatItemCategory::kFinger, 
    CheatItemCategory::kArm, CheatItemCategory::kNeck, CheatItemCategory::kNeck, 
    CheatItemCategory::kArm, CheatItemCategory::kArm, CheatItemCategory::kArm, 
    CheatItemCategory::kArm, CheatItemCategory::kArm, CheatItemCategory::kNeck, 
    CheatItemCategory::kNeck, CheatItemCategory::kArm, CheatItemCategory::kArm, 
    CheatItemCategory::kArm, CheatItemCategory::kArm, CheatItemCategory::kArm, 
    CheatItemCategory::kEar, CheatItemCategory::kEar, CheatItemCategory::kEar, 
    CheatItemCategory::kEar, CheatItemCategory::kEar, CheatItemCategory::kEar, 
    CheatItemCategory::kEar, CheatItemCategory::kChest, CheatItemCategory::kChest, 
    CheatItemCategory::kChest, CheatItemCategory::kChest, CheatItemCategory::kChest, 
    CheatItemCategory::kChest, CheatItemCategory::kArm, CheatItemCategory::kFinger, 
    CheatItemCategory::kFinger, CheatItemCategory::kNeck, CheatItemCategory::kEar, 
    CheatItemCategory::kSpellbook, CheatItemCategory::kSpellbook, 
    CheatItemCategory::kSpellbook, CheatItemCategory::kSpellbook, 
    CheatItemCategory::kSpellbook, CheatItemCategory::kSpellbook, 
    CheatItemCategory::kSpellbook, CheatItemCategory::kSpellbook, 
    CheatItemCategory::kValuable, CheatItemCategory::kValuable, CheatItemCategory::kValuable, 
    CheatItemCategory::kNone, CheatItemCategory::kNone, CheatItemCategory::kNone, 
    CheatItemCategory::kNone, CheatItemCategory::kNone, CheatItemCategory::kNone, 
    CheatItemCategory::kNone, CheatItemCategory::kNone, CheatItemCategory::kNone, 
    CheatItemCategory::kNone, CheatItemCategory::kNone, CheatItemCategory::kNone, 
    CheatItemCategory::kNone, CheatItemCategory::kNone, CheatItemCategory::kNone, 
    CheatItemCategory::kNone, CheatItemCategory::kNone, CheatItemCategory::kNone, 
    CheatItemCategory::kNone, CheatItemCategory::kNone, CheatItemCategory::kNone, 
    CheatItemCategory::kNone, CheatItemCategory::kNone, CheatItemCategory::kNone, 
    CheatItemCategory::kNone, CheatItemCategory::kNone, CheatItemCategory::kNone, 
    CheatItemCategory::kNone, CheatItemCategory::kNone, CheatItemCategory::kHeal, 
    CheatItemCategory::kEar, CheatItemCategory::kFinger, CheatItemCategory::kFinger, 
    CheatItemCategory::kFinger, CheatItemCategory::kFinger, CheatItemCategory::kSpellbook, 
    CheatItemCategory::kSpellbook, CheatItemCategory::kSpellbook, 
    CheatItemCategory::kSpellbook, CheatItemCategory::kValuable, 
    CheatItemCategory::kValuable, CheatItemCategory::kValuable, CheatItemCategory::kValuable, 
    CheatItemCategory::kValuable, CheatItemCategory::kValuable, CheatItemCategory::kValuable, 
    CheatItemCategory::kValuable, CheatItemCategory::kValuable, CheatItemCategory::kValuable, 
    CheatItemCategory::kNone, CheatItemCategory::kNone, CheatItemCategory::kNone, 
    CheatItemCategory::kValuable, CheatItemCategory::kValuable, CheatItemCategory::kValuable, 
    CheatItemCategory::kValuable, CheatItemCategory::kValuable, CheatItemCategory::kValuable, 
    CheatItemCategory::kValuable,
};

inline CheatItemCategory CheatCategoryOf(u32 id) {
  return id <= kCheatItemCategoryMaxId ? kCheatItemCategories[id]
                                       : CheatItemCategory::kNone;
}

} // namespace bd::engine
