/**
 * @file    platform/keyboard_bridge.h
 * @license BSD 3-Clause, see LICENSE
 */
#pragma once

#include <rex/types.h>

namespace bd::platform {

class Mindows {
public:
  static Mindows &Get();

  // Publish at most one queued debug key per eligible engine tick.
  void PollKeyboard(bool publish);

  void PressKey(u8 charCode, u8 modifiers);

  bool KeyboardEnabled() const;
  void SetKeyboardEnabled(bool enabled);
};

} // namespace bd::platform
