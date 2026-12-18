#include "core/cvar_table.h"
#include "engine/input/dispatch.h"

#include "engine/cutscene/cutscene_pause.h"
#include "engine/debug/mindows.h"
#include "engine/game/game.h"
#include "engine/input/action_state.h"
#include "engine/input/input_sources.h"
#include "platform/platform.h"

namespace bd::engine {

namespace {

bool DevmodeOn() { return bd::cvars::Get().devmode.Get(); }

void ToggleDebugOverlay() { Game::Get().ToggleMindows(); }

void ToggleDebugKeyboard() {
  InputSources::Get().ConsumeShortcut(Action::DebugKeyboard);
  auto &bridge = Mindows::Get();
  bridge.SetKeyboardEnabled(Game::Get().IsReady() && !bridge.KeyboardEnabled());
}

void ToggleOverlay() {
  auto &overlay = bd::cvars::Get().perf_overlay;
  (void)overlay.Set(!overlay.Get());
}

void TogglePause() { CutscenePause::Get().Toggle(); }

bool PauseAvailable() { return CutscenePause::Get().Available(); }

} // namespace

ActionDispatch &ActionDispatch::Get() {
  static ActionDispatch instance;
  return instance;
}

void ActionDispatch::SetDefault(Action action, ActionHandler handler,
                                ActionAvailable available) {
  if (!InRange(action) || entries_[static_cast<int>(action)].handler)
    return;
  SetHandler(action, handler, available);
}

void ActionDispatch::PrepareDefaults() {
  static const bool once = [this] {
    SetDefault(Action::Pause, TogglePause, PauseAvailable);
    SetDefault(Action::Overlay, ToggleOverlay, nullptr);
    SetDefault(Action::Mindows, ToggleDebugOverlay, DevmodeOn);
    SetDefault(Action::DebugKeyboard, ToggleDebugKeyboard, DevmodeOn);
    return true;
  }();
  (void)once;
}

void ActionDispatch::SetHandler(Action action, ActionHandler handler,
                                ActionAvailable available) {
  if (!InRange(action))
    return;
  entries_[static_cast<int>(action)] = {handler, available, false};
}

bool ActionDispatch::WillDispatch(Action action) {
  PrepareDefaults();
  if (!InRange(action))
    return false;
  const Entry &entry = entries_[static_cast<int>(action)];
  return entry.handler != nullptr &&
         (entry.available == nullptr || entry.available());
}

void ActionDispatch::Run() {
  PrepareDefaults();
  const InputActions &actions = InputActions::Get();
  for (int i = 0; i < kActionCount; ++i) {
    const auto action = static_cast<Action>(i);
    if (Describe(action).kind != ActionKind::Dispatched)
      continue;
    Entry &entry = entries_[i];
    if (!WillDispatch(action) || !actions.Pressed(action)) {
      entry.fired = false;
      continue;
    }
    if (entry.fired)
      continue;
    entry.fired = true;
    entry.handler();
  }
}

} // namespace bd::engine
