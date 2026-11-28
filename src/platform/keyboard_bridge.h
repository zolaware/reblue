/**
 * @file    platform/keyboard_bridge.h
 * @license BSD 3-Clause, see LICENSE
 */
#pragma once

#include <span>

#include <rex/input_keys.h>
#include <rex/types.h>

namespace bd::platform {

class Mindows {
public:
  static Mindows &Get();

  // Polls the host keyboard into the engine key buffer. Keys are only
  // forwarded while SetVisible says the overlay is on-screen. publish says
  // whether this call may write the next queued key. Called from a midasm hook
  // at the top of bdMainGameStep.
  void PollKeyboard(bool publish);

  void PressKey(u8 charCode, u8 modifiers);

  void SetVisible(bool visible);

  // The keys Mindows reads while it is on screen, empty while it is hidden. Key
  // binds on these drive nothing but Mindows.
  std::span<const rex::InputSource> Keys() const;
};

} // namespace bd::platform
