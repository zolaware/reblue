/**
 * @file    engine/battle/battle_camera_task.h
 * @brief   The battle view task. Its liveness is the title's only answer to
 *          whether a battle is running.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#pragma once

#include <cstddef>

#include <rex/types.h>

#include "engine/task.h"

namespace bd::engine {

struct BattleCameraTask_t {
  /* 0x00 */ Task_t base;
  /* 0x68 */ u8 unk_0x68[0x30];
  // FreeDfsTask, the slanted window on the acting character.
  /* 0x98 */ be_u32 closeUp;
  /* 0x9C */ u8 unk_0x9C[0x44];
};
static_assert(offsetof(BattleCameraTask_t, closeUp) == 0x98);
REX_STATIC_ASSERT_SIZE(BattleCameraTask_t, 0xE0);

class BattleCameraTask : public Task {
public:
  BattleCameraTask() = default;
  explicit BattleCameraTask(u32 address) : Task(address) {}
};

} // namespace bd::engine
