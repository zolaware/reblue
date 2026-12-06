/**
 * @file    engine/input/pad_block.h
 * @brief   The pad state block the engine polls into and reads input from.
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

// Only the words the input layer reads or writes. The size is left open.
struct PadBlock_t {
  /* 0x00 */ u8 connected;
  /* 0x01 */ u8 connectEdge;
  /* 0x02 */ u8 disconnectEdge;
  /* 0x03 */ u8 _pad003[0x0C - 0x03];
  /* 0x0C */ be_u32 held;
  /* 0x10 */ be_u32 pressed;
  /* 0x14 */ be_u32 released;
  /* 0x18 */ be_u32 repeat;
  /* 0x1C */ be_f32 analog[4];
};
static_assert(offsetof(PadBlock_t, connected) == 0x00);
static_assert(offsetof(PadBlock_t, connectEdge) == 0x01);
static_assert(offsetof(PadBlock_t, disconnectEdge) == 0x02);
static_assert(offsetof(PadBlock_t, held) == 0x0C);
static_assert(offsetof(PadBlock_t, pressed) == 0x10);
static_assert(offsetof(PadBlock_t, released) == 0x14);
static_assert(offsetof(PadBlock_t, repeat) == 0x18);
static_assert(offsetof(PadBlock_t, analog) == 0x1C);

// The XINPUT_GAMEPAD copy bdPadInputPoll takes before it converts the sticks.
// One block per pad, 68 bytes apart.
struct PadRawBlock_t {
  /* 0x00 */ be_u16 buttons;
  /* 0x02 */ u8 leftTrigger;
  /* 0x03 */ u8 rightTrigger;
  /* 0x04 */ be_i16 thumbLX;
  /* 0x06 */ be_i16 thumbLY;
  /* 0x08 */ be_i16 thumbRX;
  /* 0x0A */ be_i16 thumbRY;
};
static_assert(offsetof(PadRawBlock_t, buttons) == 0x00);
static_assert(offsetof(PadRawBlock_t, leftTrigger) == 0x02);
static_assert(offsetof(PadRawBlock_t, rightTrigger) == 0x03);
static_assert(offsetof(PadRawBlock_t, thumbLX) == 0x04);
static_assert(offsetof(PadRawBlock_t, thumbLY) == 0x06);
static_assert(offsetof(PadRawBlock_t, thumbRX) == 0x08);
static_assert(offsetof(PadRawBlock_t, thumbRY) == 0x0A);

// The engine's attract-mode pad log stores each poll as the block's leading
// bytes, up to the end of the analog words.
constexpr size_t kPadLogRecordSize =
    offsetof(PadBlock_t, analog) + sizeof(PadBlock_t::analog);
static_assert(kPadLogRecordSize == 0x2C);

struct PadLogRecord_t {
  /* 0x00 */ u8 bytes[kPadLogRecordSize];
};
static_assert(sizeof(PadLogRecord_t) == kPadLogRecordSize);

} // namespace bd::engine
