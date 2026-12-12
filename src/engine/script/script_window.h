/**
 * @file    engine/script/script_window.h
 * @brief   The engine's ScriptWindow, the message window a script opens.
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

enum class ScriptWindowState : u32 {
  Hidden = 0,
  Opening = 1,
  Closing = 2,
  Shown = 3,
  Confirmed = 4,
  ShownNoWait = 5,
};

struct ScriptWindow_t {
  /* 0x000 */ Task_t base;
  /* 0x068 */ u8 unk_0x068[0x3EC - 0x68];
  /* 0x3EC */ rex::BE<ScriptWindowState> state;
  /* 0x3F0 */ u8 unk_0x3F0[0x40C - 0x3F0];
  /* 0x40C */ be_f32 fade;
  /* 0x410 */ u8 unk_0x410[0x448 - 0x410];

  bool Fading() const;

  // The fade an opening or closing window shows alpha of a tick past its
  // tick value.
  f32 FadeAt(f32 alpha) const;
};
static_assert(offsetof(ScriptWindow_t, state) == 0x3EC);
static_assert(offsetof(ScriptWindow_t, fade) == 0x40C);
REX_STATIC_ASSERT_SIZE(ScriptWindow_t, 0x448);

} // namespace bd::engine
