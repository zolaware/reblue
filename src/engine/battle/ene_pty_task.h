/**
 * @file    engine/battle/ene_pty_task.h
 * @brief   The engine's EnePtyTask, one enemy group and its field encounter
 *          menu row.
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

struct EnePtyTask_t {
  /* 0x000 */ u8 _pad000[0xF0];
  /* 0x0F0 */ be_u32 next;
  /* 0x0F4 */ be_u32 rowNext;
  /* 0x0F8 */ be_u32 firstEnemy;
  /* 0x0FC */ be_u32 enemyHead;
  /* 0x100 */ u8 _pad100[0x10C - 0x100];
  /* 0x10C */ be_i32 rowState;
  /* 0x110 */ u8 _pad110[0x11C - 0x110];
  /* 0x11C */ be_i32 rowSelected;
  /* 0x120 */ u8 _pad120[0x128 - 0x120];
};
static_assert(offsetof(EnePtyTask_t, next) == 0x0F0);
static_assert(offsetof(EnePtyTask_t, rowNext) == 0x0F4);
static_assert(offsetof(EnePtyTask_t, firstEnemy) == 0x0F8);
static_assert(offsetof(EnePtyTask_t, enemyHead) == 0x0FC);
static_assert(offsetof(EnePtyTask_t, rowState) == 0x10C);
static_assert(offsetof(EnePtyTask_t, rowSelected) == 0x11C);
REX_STATIC_ASSERT_SIZE(EnePtyTask_t, 0x128);

} // namespace bd::engine
