/**
 * @file    engine/virtual_buttons.h
 * @license BSD 3-Clause, see LICENSE
 */
#pragma once

#include "engine/input/actions.h"

namespace bd::engine {

// Held for as long as a dialog needs the system pointer. An overlay that only
// draws must not take one, or the game cursor never comes back.
class HostPointerClaim {
public:
  // True while one of reblue's own ImGui surfaces is up. Those need the system
  // pointer, and the SDK's input-active callback only knows about the overlays
  // reblue replaced, so reblue has to speak for its own. Everything the pointer
  // layer does stands down for it: mouse look lets the cursor go, the drawn
  // cursor is not drawn, the arrow is not hidden, and hover stops following the
  // mouse onto whatever engine list happens to be behind the window.
  static bool Held();

  HostPointerClaim();
  ~HostPointerClaim();
  HostPointerClaim(const HostPointerClaim &) = delete;
  HostPointerClaim &operator=(const HostPointerClaim &) = delete;
};

// Held for as long as a dialog needs the keyboard.
class HostKeyboardClaim {
public:
  // True while a host dialog needs the keyboard, so the key binds drive
  // nothing but the actions that close it.
  static bool Held();

  // True while a host dialog has a text box focused, so the bind that closes
  // the dialog does not fire on a key the box is typing.
  static bool Typing();
  static void SetTyping(bool typing);

  HostKeyboardClaim();
  ~HostKeyboardClaim();
  HostKeyboardClaim(const HostKeyboardClaim &) = delete;
  HostKeyboardClaim &operator=(const HostKeyboardClaim &) = delete;
};

} // namespace bd::engine
