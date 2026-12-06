/**
 * @file    engine/react_gim.h
 * @brief   Gmk::ReactGim, the gimmick a search point runs when the party
 *          leader checks it, and the party member picker it opens.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#pragma once

#include <rex/types.h>

#include "engine/d2anime/command_select_task.h"
#include "engine/object.h"
#include "engine/scene_file.h"

namespace bd::engine {

// Gmk__UpdateItemSelectState's step. Build creates the picker and its options
// and moves on to Open in the same call.
enum class ItemSelectState : u32 {
  Build = 0,
  Open = 1,
};

class ReactGim : public Object {
public:
  ReactGim() = default;
  explicit ReactGim(u32 address) : Object(address) {}

  // The search point record the gimmick was made from.
  SearchPoint Point() const;

  ItemSelectState SelectState() const;

  // Empty unless the point's target is SearchPointTarget::One.
  CommandSelectTask MemberSelect() const;
};

} // namespace bd::engine
