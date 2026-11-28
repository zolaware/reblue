/**
 * @file    platform/keyboard_bridge.h
 * @license BSD 3-Clause, see LICENSE
 */
#pragma once

#include <cstddef>
#include <span>

#include <rex/input_keys.h>
#include <rex/kernel/memory_view.h>
#include <rex/types.h>

namespace bd::platform {

struct GuestKeyEntry {
  be_u16 charCode; // +0x00
  u16 _pad02;      // +0x02
  be_u16 vkCode;   // +0x04
  u16 _pad06;      // +0x06
  u8 modifiers;    // +0x08
  u8 _pad09[9];    // +0x09
};
static_assert(offsetof(GuestKeyEntry, charCode) == 0x00);
static_assert(offsetof(GuestKeyEntry, vkCode) == 0x04);
static_assert(offsetof(GuestKeyEntry, modifiers) == 0x08);
static_assert(sizeof(GuestKeyEntry) == 0x12);

REX_GUEST_GLOBAL(GuestKeyEntry, kGuestKeyBuffer, 0x82DDA6F0);

// Per-frame keyboard bridge: polls host keyboard into the guest key buffer.
// Keys are only forwarded while SetMindowsVisible says the overlay is
// on-screen. 'publish' says whether this call may write the next queued key.
// Called from a midasm hook at the top of bdMainGameStep.
void PollKeyboardToGuest(bool publish);

void SetMindowsVisible(bool visible);

// The keys Mindows reads while it is on screen, empty while it is hidden. Key
// binds on these drive nothing but Mindows.
std::span<const rex::InputSource> MindowsKeys();

} // namespace bd::platform
