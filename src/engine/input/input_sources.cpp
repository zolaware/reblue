#include "engine/input/input_sources.h"

#include <algorithm>
#include <cmath>

#include <rex/hid/pad.h>
#include <rex/input_keys.h>
#include <rex/math.h>
#include <rex/module.h>
#include <rex/hid/input_system.h>

#include "core/cvar_table.h"
#include "core/guest_global.h"
#include "core/memory_helpers.h"
#include "engine/frame_clock.h"
#include "engine/input/actions.h"
#include "engine/input/pad_block.h"
#include "engine/virtual_buttons.h"
#include "platform/platform.h"

namespace bd::engine {

namespace addr {
REX_GUEST_GLOBAL(PadRawBlock_t, kPadRawBlock, 0x82DDA750);
} // namespace addr

namespace {

constexpr size_t kMaxPendingTaps = 32;

constexpr u32 kPadButtonBits[24] = {
    1u << 0,   1u << 1,   1u << 2,   1u << 3,  1u << 4,  1u << 5,
    1u << 6,   1u << 7,   1u << 8,   1u << 9,  1u << 10, 1u << 11,
    0x4000u,   0x8000u,   0x2000u,   0x1000u,
    0x10000u,  0x20000u,  0x40000u,  0x80000u,
    0x100000u, 0x200000u, 0x400000u, 0x800000u,
};

u32 PadButtonBit(u16 id) {
  constexpr u16 kCount = rex::CountOf(kPadButtonBits);
  return id < kCount ? kPadButtonBits[id] : 0u;
}

constexpr u32 kPadUser = 0;

struct PadPress {
  u16 button;
  rex::PadInput input;
};

constexpr PadPress kPadPresses[] = {
    {rex::hid::kPadDPadUp, rex::PadInput::kDpadUp},
    {rex::hid::kPadDPadDown, rex::PadInput::kDpadDown},
    {rex::hid::kPadDPadLeft, rex::PadInput::kDpadLeft},
    {rex::hid::kPadDPadRight, rex::PadInput::kDpadRight},
    {rex::hid::kPadStart, rex::PadInput::kStart},
    {rex::hid::kPadBack, rex::PadInput::kBack},
    {rex::hid::kPadLeftThumb, rex::PadInput::kLeftStickPress},
    {rex::hid::kPadRightThumb, rex::PadInput::kRightStickPress},
    {rex::hid::kPadLeftShoulder, rex::PadInput::kLeftShoulder},
    {rex::hid::kPadRightShoulder, rex::PadInput::kRightShoulder},
    {rex::hid::kPadA, rex::PadInput::kA},
    {rex::hid::kPadB, rex::PadInput::kB},
    {rex::hid::kPadX, rex::PadInput::kX},
    {rex::hid::kPadY, rex::PadInput::kY},
};

struct MouseKey {
  rex::VirtualKey key;
  rex::MouseButton button;
};

constexpr MouseKey kMouseKeys[] = {
    {rex::VirtualKey::kLButton, rex::MouseButton::kLeft},
    {rex::VirtualKey::kRButton, rex::MouseButton::kRight},
    {rex::VirtualKey::kMButton, rex::MouseButton::kMiddle},
};

rex::MouseButton MouseKeyButton(u16 code) {
  const auto key = static_cast<rex::VirtualKey>(code);
  for (const MouseKey &entry : kMouseKeys)
    if (entry.key == key)
      return entry.button;
  return rex::MouseButton::kNone;
}

rex::VirtualKey MouseButtonKey(rex::MouseButton button) {
  for (const MouseKey &entry : kMouseKeys)
    if (entry.button == button)
      return entry.key;
  return rex::VirtualKey::kNone;
}

u32 PadPressBits(u16 pressed) {
  u32 bits = 0;
  for (const PadPress &press : kPadPresses)
    if (pressed & press.button)
      bits |= PadButtonBit(static_cast<u16>(press.input));
  return bits;
}

bool IsMouse(const Source &source) {
  switch (source.type) {
  case SourceKind::kMouseWheel:
    return true;
  case SourceKind::kKey:
    return MouseKeyButton(source.code) != rex::MouseButton::kNone;
  default:
    return false;
  }
}

// bdPadStickAxisNormalize: the engine's per axis deadzone and range.
constexpr f32 kStickDeadzone = 9830.1006f;
constexpr f32 kStickRange = 22937.0f;

void LeftStickRadial(const PadRawBlock_t &raw, f32 &outX, f32 &outY) {
  const f32 x = static_cast<i16>(raw.thumbLX);
  const f32 y = static_cast<i16>(raw.thumbLY);
  const f32 len = std::sqrt(x * x + y * y);
  if (len <= kStickDeadzone) {
    outX = 0.0f;
    outY = 0.0f;
    return;
  }
  const f32 magnitude = std::min((len - kStickDeadzone) / kStickRange, 1.0f);
  outX = x / len * magnitude;
  outY = y / len * magnitude;
}

bool MouseTaken(const Source &source) {
  return IsMouse(source) && HostPointerClaim::Held();
}

int PadAxisBase(const Source &source) {
  return static_cast<rex::PadAxes>(source.code) == rex::PadAxes::kRight
             ? 2
             : 0;
}

} // namespace

InputSources &InputSources::Get() {
  static InputSources instance;
  return instance;
}

void InputSources::MarkPadInputSeen() {
  padInputSeen_.store(true, std::memory_order_relaxed);
}

bool InputSources::TakePadInputSeen() {
  return padInputSeen_.exchange(false, std::memory_order_relaxed);
}

void InputSources::Sample(u32 padBlock) {
  auto &hid = *REX_INTERFACE(rex::hid::IInputSystem);
  if (const auto *pad = mem::try_at<const PadBlock_t>(padBlock)) {
    padHeld_ = pad->held;
    for (int i = 0; i < 4; ++i)
      padAnalog_[i] = pad->analog[i];
    if (pad->connected) {
      if (const auto *raw =
              mem::try_at<const PadRawBlock_t>(addr::kPadRawBlock.GetAddress()))
        LeftStickRadial(*raw, padAnalog_[0], padAnalog_[1]);
    }
  }

  if (consumedKey_ != rex::VirtualKey::kNone && !hid.IsKeyDown(consumedKey_))
    consumedKey_ = rex::VirtualKey::kNone;
  wheel_ = hid.GetWheel();

  const u64 tick = TickCount();
  const bool unbroken = tick == sampledTick_ || tick == sampledTick_ + 1;
  sampledTick_ = tick;

  const u16 pressed = hid.TakePadPresses(kPadUser).value_or(0);
  if (unbroken)
    padHeld_ |= PadPressBits(pressed);

  std::lock_guard lock(tapMutex_);
  taps_.clear();
  if (unbroken)
    taps_.swap(pendingTaps_);
  pendingTaps_.clear();
}

void InputSources::OnInputEvent(const rex::InputEvent &event) {
  using Type = rex::InputEvent::Type;
  rex::VirtualKey key = rex::VirtualKey::kNone;
  if (event.type == Type::kKeyDown && !event.repeat && !event.handled)
    key = event.key;
  else if (event.type == Type::kButtonDown)
    key = MouseButtonKey(event.button);
  if (key == rex::VirtualKey::kNone)
    return;

  Source tap;
  tap.type = SourceKind::kKey;
  tap.code = static_cast<u16>(key);
  tap.modifiers = event.modifiers;
  std::lock_guard lock(tapMutex_);
  if (pendingTaps_.size() < kMaxPendingTaps &&
      std::ranges::find(pendingTaps_, tap) == pendingTaps_.end())
    pendingTaps_.push_back(tap);
}

bool InputSources::Tapped(const Source &source) const {
  const bool mouse = MouseKeyButton(source.code) != rex::MouseButton::kNone;
  const u8 mods = static_cast<u8>(source.modifiers);
  for (const Source &tap : taps_) {
    const bool match =
        mouse ? tap.code == source.code &&
                    (static_cast<u8>(tap.modifiers) & mods) == mods
              : rex::IsSameInput(tap, source);
    if (match)
      return true;
  }
  return false;
}

// Keep the main key consumed when a modifier is released first.
void InputSources::ConsumeShortcut(Action action) {
  for (const Source &s : Bindings::Get().FrameSources(action)) {
    if (s.type == SourceKind::kKey && Active(s)) {
      consumedKey_ = static_cast<rex::VirtualKey>(s.code);
      break;
    }
  }
}

bool InputSources::Active(const Source &source) const {
  auto &hid = *REX_INTERFACE(rex::hid::IInputSystem);
  if (MouseTaken(source))
    return false;
  switch (source.type) {
  case SourceKind::kKey: {
    if (Tapped(source))
      return true;
    if (static_cast<rex::VirtualKey>(source.code) == consumedKey_)
      return false;
    const u8 held = static_cast<u8>(hid.GetModifiers());
    const u8 mods = static_cast<u8>(source.modifiers);
    const rex::MouseButton button = MouseKeyButton(source.code);
    if (button != rex::MouseButton::kNone)
      return (held & mods) == mods &&
             hid.IsButtonDown(button);
    if (held != mods)
      return false;
    return hid.IsKeyDown(
        static_cast<rex::VirtualKey>(source.code));
  }
  case SourceKind::kMouseWheel:
    return source.sign != 0 &&
           ((wheel_ > 0 && source.sign > 0) || (wheel_ < 0 && source.sign < 0));
  case SourceKind::kPadAxes: {
    const int base = PadAxisBase(source);
    return padAnalog_[base] != 0.0f || padAnalog_[base + 1] != 0.0f;
  }
  case SourceKind::kPadButton:
    return (padHeld_ & PadButtonBit(source.code)) != 0;
  }
  return false;
}

f32 InputSources::Axis(const Source &source, int component) const {
  if (MouseTaken(source))
    return 0.0f;
  switch (source.type) {
  case SourceKind::kPadAxes:
    return component == 0 || component == 1
               ? padAnalog_[PadAxisBase(source) + component]
               : 0.0f;
  default:
    break;
  }

  if (source.axis_slot == 0)
    return 0.0f;
  const int direction = rex::hid::GetAxisDirection(source.axis_slot);
  const bool isY = direction == 0 || direction == 1;
  if ((component == 1) != isY)
    return 0.0f;
  if (!Active(source))
    return 0.0f;
  const bool positive = direction == 0 || direction == 3;
  return positive ? 1.0f : -1.0f;
}

bool InputSources::IsKeyboard(const Source &source) {
  return source.type == SourceKind::kKey && !IsMouse(source);
}

bool InputSources::KeyboardEnabled() const {
  return bd::cvars::Get().keyboard_input.Get() &&
         !platform::Mindows::Get().KeyboardEnabled();
}

bool InputSources::MouseEnabled() const {
  return bd::cvars::Get().mouse_input.Get();
}

bool InputSources::DeviceEnabled(const Source &source) const {
  if (IsMouse(source))
    return MouseEnabled();
  if (source.type == SourceKind::kKey)
    return KeyboardEnabled();
  return true;
}

f32 InputSources::PadAnalog(int slot) const {
  return slot >= 0 && slot < 4 ? padAnalog_[slot] : 0.0f;
}

} // namespace bd::engine
