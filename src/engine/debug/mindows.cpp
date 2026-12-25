/**
 * @file    engine/debug/mindows.cpp
 * @license BSD 3-Clause, see LICENSE
 */
#include "engine/debug/mindows.h"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <mutex>

#include <SDL3/SDL_keyboard.h>

#include <rex/kernel/memory_view.h>
#include <rex/kernel/title_runtime.h>
#include <rex/input_keys.h>

#include "engine/input/actions.h"
#include "engine/input/binding_registry.h"
#include "engine/input/virtual_buttons.h"
#include "engine/settings/config.h"

namespace bd::engine {

using VK = rex::VirtualKey;

namespace {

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
REX_STATIC_ASSERT_SIZE(GuestKeyEntry, 0x12);

namespace addr {
REX_GUEST_GLOBAL(GuestKeyEntry, kGuestKeyBuffer, 0x82DDA6F0);
} // namespace addr

// The SDK exposes SDL physical keys as virtual keys. Translate printable
// positions on the UI thread, where SDL owns the current keyboard layout.
SDL_Scancode TextScancode(VK key) {
  if (key >= VK::kA && key <= VK::kZ)
    return static_cast<SDL_Scancode>(SDL_SCANCODE_A + int(key) - int(VK::kA));
  if (key >= VK::k1 && key <= VK::k9)
    return static_cast<SDL_Scancode>(SDL_SCANCODE_1 + int(key) - int(VK::k1));
  switch (key) {
  case VK::k0: return SDL_SCANCODE_0;
  case VK::kOem1: return SDL_SCANCODE_SEMICOLON;
  case VK::kOemPlus: return SDL_SCANCODE_EQUALS;
  case VK::kOemComma: return SDL_SCANCODE_COMMA;
  case VK::kOemMinus: return SDL_SCANCODE_MINUS;
  case VK::kOemPeriod: return SDL_SCANCODE_PERIOD;
  case VK::kOem2: return SDL_SCANCODE_SLASH;
  case VK::kOem3: return SDL_SCANCODE_GRAVE;
  case VK::kOem4: return SDL_SCANCODE_LEFTBRACKET;
  case VK::kOem5: return SDL_SCANCODE_BACKSLASH;
  case VK::kOem6: return SDL_SCANCODE_RIGHTBRACKET;
  case VK::kOem7: return SDL_SCANCODE_APOSTROPHE;
  default: return SDL_SCANCODE_UNKNOWN;
  }
}

u8 EditorCharacter(const rex::InputEvent &event) {
  const auto scan = TextScancode(event.key);
  if (scan == SDL_SCANCODE_UNKNOWN)
    return 0;
  // SDL may already have pumped the Shift release for this key press.
  SDL_Keymod mods = SDL_GetModState() & ~SDL_KMOD_SHIFT;
  if (rex::HasFlags(event.modifiers, rex::KeyModifiers::kShift))
    mods |= SDL_KMOD_SHIFT;
  const auto ch = SDL_GetKeyFromScancode(scan, mods, false);
  if (ch >= 'a' && ch <= 'z')
    return static_cast<u8>(ch - 'a' + 'A');
  return ch >= ' ' && ch <= '~' ? static_cast<u8>(ch) : 0;
}

std::atomic<bool> g_keyboardEnabled{false};

struct QueuedKey {
  VK vk;
  rex::KeyModifiers modifiers;
  u8 character;
};

constexpr size_t kKeyQueueSize = 8;

struct KeyQueue {
  QueuedKey keys[kKeyQueueSize] = {};
  size_t head = 0;
  size_t count = 0;

  void Push(const QueuedKey &key) {
    if (count == kKeyQueueSize)
      return;
    keys[(head + count) % kKeyQueueSize] = key;
    ++count;
  }

  QueuedKey Pop() {
    const QueuedKey key = keys[head];
    head = (head + 1) % kKeyQueueSize;
    --count;
    return key;
  }

  void Clear() { head = count = 0; }
};

KeyQueue g_keyQueue;
std::mutex g_queueMutex;
u8 g_editorCharacter = 0; // Engine thread, valid for the published key.

void ClearGuestEntry(GuestKeyEntry *entry) {
  entry->vkCode = 0;
  entry->charCode = 0;
  entry->modifiers = 0;
}

} // namespace

Mindows &Mindows::Get() {
  static Mindows instance;
  return instance;
}

void Mindows::ResetKeys() {
  std::lock_guard lock(g_queueMutex);
  g_keyQueue.Clear();
  g_editorCharacter = 0;
}

void Mindows::OnInputEvent(const rex::InputEvent &event) {
  using Type = rex::InputEvent::Type;
  if (event.type == Type::kFocusLost) {
    std::lock_guard lock(g_queueMutex);
    g_keyQueue.Clear();
    return;
  }
  if (event.type != Type::kKeyDown || event.handled || event.repeat ||
      event.key == VK::kNone || !KeyboardEnabled() ||
      HostKeyboardClaim::Held())
    return;

  const auto character = EditorCharacter(event);
  std::lock_guard lock(g_queueMutex);
  if (KeyboardEnabled())
    g_keyQueue.Push({event.key, event.modifiers, character});
}

void Mindows::PollKeyboard(bool publish) {
  auto *entry = addr::kGuestKeyBuffer.TryGetHost();
  if (!entry)
    return;

  const bool forward = KeyboardEnabled() && !HostKeyboardClaim::Held();
  const auto toggle =
      Bindings::Get().FrameSources(Action::DebugKeyboard);

  std::lock_guard lock(g_queueMutex);
  g_editorCharacter = 0;
  ClearGuestEntry(entry);
  if (!forward)
    g_keyQueue.Clear();
  while (publish && g_keyQueue.count != 0) {
    const QueuedKey key = g_keyQueue.Pop();
    const rex::InputSource source{.type = rex::InputSourceType::kKey,
                                  .code = static_cast<u16>(key.vk),
                                  .modifiers = key.modifiers};
    if (std::ranges::any_of(toggle, [&](const auto &s) {
          return rex::IsSameInput(s, source);
        }))
      continue;
    // The engine knows one key for each modifier, not the left and right ones.
    VK vk = key.vk;
    const rex::KeyModifiers modifier = rex::GetKeyModifier(vk);
    if (modifier != rex::KeyModifiers::kNone)
      vk = modifier == rex::KeyModifiers::kShift  ? VK::kShift
           : modifier == rex::KeyModifiers::kCtrl ? VK::kControl
                                                  : VK::kMenu;
    entry->vkCode = static_cast<u16>(vk);
    // Modifier presses have a physical key, but must not insert a control byte.
    entry->charCode =
        modifier != rex::KeyModifiers::kNone ? 0 : static_cast<u16>(vk);
    entry->modifiers = static_cast<u8>(key.modifiers);
    g_editorCharacter = key.character;
    break;
  }
}

void Mindows::PressKey(u8 charCode, u8 modifiers) {
  auto *entry = addr::kGuestKeyBuffer.TryGetHost();
  if (!entry)
    return;
  g_editorCharacter = 0;
  entry->charCode = charCode;
  entry->vkCode = 0;
  entry->modifiers = modifiers;
}

u8 Mindows::EditCharacter(u8 fallback) const {
  return g_editorCharacter ? g_editorCharacter : fallback;
}

bool Mindows::KeyboardEnabled() const {
  return g_keyboardEnabled.load(std::memory_order_relaxed);
}

void Mindows::SetKeyboardEnabled(bool enabled) {
  if (enabled == KeyboardEnabled())
    return;
  std::lock_guard lock(g_queueMutex);
  g_keyQueue.Clear();
  Config::Get().SetDebugInputKey(enabled ? 1u : 0u);
  g_keyboardEnabled.store(enabled, std::memory_order_relaxed);
}

} // namespace bd::engine
