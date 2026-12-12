/**
 * @file    engine/input/virtual_buttons.cpp
 * @license BSD 3-Clause, see LICENSE
 */
#include "engine/input/virtual_buttons.h"

#include <atomic>

#include <rex/ppc/hook.h>
#include <rex/types.h>

#include "engine/d2anime/anime_input.h"
#include "engine/d2anime/anime_mouse.h"
#include "engine/game/game.h"
#include "engine/input/action_state.h"
#include "engine/input/input_sources.h"
#include "engine/menus/camp_main_task.h"
#include "core/cvar_table.h"
#include "engine/settings/settings.h"
#include "platform/platform.h"
#include "reblue_init.h"

namespace bd::engine {

namespace {

std::atomic<int> g_hostPointerClaims{0};
std::atomic<int> g_hostKeyboardClaims{0};
std::atomic<bool> g_hostTyping{false};

} // namespace

bool HostPointerClaim::Held() {
  return g_hostPointerClaims.load(std::memory_order_relaxed) > 0;
}

HostPointerClaim::HostPointerClaim() {
  g_hostPointerClaims.fetch_add(1, std::memory_order_relaxed);
}

HostPointerClaim::~HostPointerClaim() {
  g_hostPointerClaims.fetch_sub(1, std::memory_order_relaxed);
}

bool HostKeyboardClaim::Held() {
  return g_hostKeyboardClaims.load(std::memory_order_relaxed) > 0;
}

bool HostKeyboardClaim::Typing() {
  return g_hostTyping.load(std::memory_order_relaxed);
}

void HostKeyboardClaim::SetTyping(bool typing) {
  g_hostTyping.store(typing, std::memory_order_relaxed);
}

HostKeyboardClaim::HostKeyboardClaim() {
  g_hostKeyboardClaims.fetch_add(1, std::memory_order_relaxed);
}

HostKeyboardClaim::~HostKeyboardClaim() {
  g_hostKeyboardClaims.fetch_sub(1, std::memory_order_relaxed);
}

} // namespace bd::engine

REX_DETOUR(bdInputCheckButton, u32, (u32 inputMgr, u32 padIndex, u32 button)) {
  const u32 pressed = original(inputMgr, padIndex, button);
  // A click that holds a scrollbar or that a screen spent on its own surface
  // is not a confirm. Without this the screen behind it reads the same press
  // as one and acts on whichever row the cursor happens to hold.
  const bd::engine::MenuMouse &mouse = bd::engine::MenuMouse::Get();
  if (button == u32(bd::engine::Button::A) &&
      (mouse.DraggingScrollbar() || mouse.ClickSpent())) {
    return 0;
  }
  if (pressed != 0 && !bd::engine::InputActions::Get().Forced())
    bd::engine::InputSources::Get().MarkPadInputSeen();
  return pressed;
}
