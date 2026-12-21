/**
 * @file    engine/gmk/react_gim.h
 * @brief   Gmk::ReactGim, the gimmick a search point runs when the party
 *          leader checks it, and the party member picker it opens.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#pragma once

#include <cstddef>

#include <rex/types.h>

#include "engine/d2anime/command_select_task.h"
#include "engine/gmk/gimmick_task.h"
#include "engine/object.h"
#include "engine/script/scene_file.h"

namespace bd::engine {

class ScriptVars;

struct ReactGim_t {
  /* 0x000 */ Gimmick_t base;
  /* 0x788 */ u8 unk_0x788[0x1C];
  /* 0x7A4 */ be_u32 state; // 0 until vf12 copies the point in
  /* 0x7A8 */ u8 unk_0x7A8[0x40];
  /* 0x7E8 */ be_u32 localFlag; // stands in for a script flag of -1
  /* 0x7EC */ u8 unk_0x7EC[0x38];
  /* 0x824 */ SearchPoint_t point;
  /* 0x938 */ u8 unk_0x938[0x04];
  /* 0x93C */ be_u32 selectState;
  /* 0x940 */ be_i32 selectTimer;
  /* 0x944 */ be_i32 selectedMember; // a slot id, or -1 for the whole party
  /* 0x948 */ be_u32 memberSelect;   // CommandSelectTask*
  /* 0x94C */ be_u32 statusPanel;    // SimpleStatusTask*
};
static_assert(offsetof(ReactGim_t, state) == 0x7A4);
static_assert(offsetof(ReactGim_t, localFlag) == 0x7E8);
static_assert(offsetof(ReactGim_t, point) == 0x824);
static_assert(offsetof(ReactGim_t, point) + offsetof(SearchPoint_t, flag) ==
              0x8CC);
static_assert(offsetof(ReactGim_t, point) + offsetof(SearchPoint_t, kind) ==
              0x8D0);
static_assert(offsetof(ReactGim_t, point) + offsetof(SearchPoint_t, param) ==
              0x8D4);
static_assert(offsetof(ReactGim_t, point) +
                  offsetof(SearchPoint_t, paramNum) ==
              0x8D8);
static_assert(offsetof(ReactGim_t, selectState) == 0x93C);
static_assert(offsetof(ReactGim_t, selectTimer) == 0x940);
static_assert(offsetof(ReactGim_t, selectedMember) == 0x944);
static_assert(offsetof(ReactGim_t, memberSelect) == 0x948);
static_assert(offsetof(ReactGim_t, statusPanel) == 0x94C);
REX_STATIC_ASSERT_SIZE(ReactGim_t, 0x950);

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

  // Empty unless the task runs a ReactGim that holds its point.
  static ReactGim From(const GimmickTask &task);

  // The search point record the gimmick was made from.
  SearchPoint Point() const;

  // The two-bit flag, 1 once the point is used up.
  u32 Taken(const ScriptVars &vars) const;
  bool ClearTaken(ScriptVars vars);

  // Gmk__ReactGim__Update's distance and height tests against the leader.
  bool InRange(const Vec3 &leader) const;
  bool InHeight(const Vec3 &leader) const;

  ItemSelectState SelectState() const;

  // Empty unless the point's target is SearchPointTarget::One.
  CommandSelectTask MemberSelect() const;
};

} // namespace bd::engine
