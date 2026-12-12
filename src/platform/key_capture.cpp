/**
 * @file    platform/key_capture.cpp
 * @license BSD 3-Clause, see LICENSE
 */
#include "platform/key_capture.h"

#include <memory>

#include <rex/input_keys.h>
#include <rex/hid/binding.h>
#include <rex/hid/input_system.h>
#include <rex/module.h>

#include "platform/hid.h"

namespace bd::platform {

KeyCapture &KeyCapture::Get() {
  static KeyCapture instance;
  return instance;
}

rex::hid::IKeyCapture &KeyCapture::Capture() {
  if (!capture_)
    capture_ = REX_INTERFACE(rex::hid::IInputSystem)->CreateKeyCapture({});
  return *capture_;
}

void KeyCapture::Shutdown() { capture_.reset(); }

void KeyCapture::SetPadButtons(rex::EnumSet<rex::PadInput> buttons) {
  Capture().SetPadButtons(buttons);
}

void KeyCapture::Begin() { Capture().Begin(); }

std::string KeyCapture::Poll() {
  const auto source = Capture().Poll();
  if (!source)
    return std::string();
  return REX_INTERFACE(rex::hid::IInputSystem)->InputSourceToString(*source);
}

bool KeyCapture::WasCanceled() { return Capture().WasCanceled(); }

} // namespace bd::platform
