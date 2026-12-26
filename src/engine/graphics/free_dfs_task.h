/**
 * @file    engine/graphics/free_dfs_task.h
 * @brief   The close-up window task, FreeDfsTask, and the 2D vertices it draws.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <cstddef>

#include <rex/types.h>

#include "engine/task.h"

namespace bd::engine {

struct BdPrim2DVertex {
  be_f32 x;
  be_f32 y;
  be_f32 u;
  be_f32 v;
  be_u32 color;
};
REX_STATIC_ASSERT_SIZE(BdPrim2DVertex, 0x14);
static_assert(offsetof(BdPrim2DVertex, u) == 0x08);
static_assert(offsetof(BdPrim2DVertex, color) == 0x10);

// The window as four points, read by the loop that copies them into the camera
// view and by the one that miters the frame.
struct CloseUpOutline {
  BdPrim2DVertex points[4];
};

struct CloseUpRect {
  be_f32 x;
  be_f32 y;
  be_f32 width;
  be_f32 height;
};
REX_STATIC_ASSERT_SIZE(CloseUpRect, 0x10);

struct CloseUpQuad {
  be_u32 color;
  CloseUpRect rect;
};
static_assert(offsetof(CloseUpQuad, rect) == 0x04);
REX_STATIC_ASSERT_SIZE(CloseUpQuad, 0x14);

// The part of a FreeDfsTask that holds the window and its camera. The view
// projection takes its aspect from quad.rect.
struct BaseDfs_t {
  /* 0x000 */ u8 unk_0x000[0x0C];
  /* 0x00C */ CloseUpRect fullRect;
  /* 0x01C */ u8 unk_0x01C[0x164];
  /* 0x180 */ be_u32 viewId;
  /* 0x184 */ be_f32 viewWidth; // the size its picture is rendered at
  /* 0x188 */ be_f32 viewHeight;
  /* 0x18C */ u8 unk_0x18C[0x30];
  /* 0x1BC */ be_u32 hidden;
  /* 0x1C0 */ u8 unk_0x1C0[0x04];
  /* 0x1C4 */ CloseUpQuad quad;
  /* 0x1D8 */ u8 unk_0x1D8[0x10];
  /* 0x1E8 */ CloseUpOutline outline;
  /* 0x238 */ u8 unk_0x238[0x20];
};
static_assert(offsetof(BaseDfs_t, fullRect) == 0x00C);
static_assert(offsetof(BaseDfs_t, viewId) == 0x180);
static_assert(offsetof(BaseDfs_t, viewWidth) == 0x184);
static_assert(offsetof(BaseDfs_t, viewHeight) == 0x188);
static_assert(offsetof(BaseDfs_t, hidden) == 0x1BC);
static_assert(offsetof(BaseDfs_t, quad) == 0x1C4);
static_assert(offsetof(BaseDfs_t, outline) == 0x1E8);
REX_STATIC_ASSERT_SIZE(BaseDfs_t, 0x258);

class FreeDfsTask : public Task {
public:
  FreeDfsTask() = default;
  explicit FreeDfsTask(u32 address) : Task(address) {}

  // The face frost, the talk window's fade and the steps of the other windows,
  // defined in free_dfs_task.cpp.
  struct HostState;

  // Before the title launches.
  static void AttachTitle();

  // After the title unloaded. Clears all three.
  static void DetachTitle();
};

} // namespace bd::engine
