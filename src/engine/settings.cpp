/**
 * @file    engine/settings.cpp
 * @license BSD 3-Clause, see LICENSE
 */
#include "engine/settings.h"

#include <string>
#include <string_view>

#include <rex/module.h>
#include <rex/gpu/graphics_system.h>
#include <rex/hid/input_system.h>
#include <rex/ui/ui_system.h>

#include "core/cvar_table.h"
#include "platform/platform.h"

namespace bd::engine {

HudMode GetHudMode() {
  return static_cast<HudMode>(bd::cvars::Get().hud_mode.Get());
}

i32 GetFPSLimit() {
  auto *graphics = REX_INTERFACE(rex::gpu::IGraphicsSystem);
  return graphics ? static_cast<i32>(graphics->GetSettings().frame_limit.Get()) : 0;
}

bool SetFPSLimit(i32 limit) {
  auto *graphics = REX_INTERFACE(rex::gpu::IGraphicsSystem);
  return graphics && graphics->GetSettings()
                         .frame_limit.Set(rex::SettingLayer::kRuntime, static_cast<f64>(limit))
                         .has_value();
}

bool IsVibrationEnabled() {
  return REX_INTERFACE(rex::hid::IInputSystem)->GetSettings().vibration.Get();
}

bool SetVibration(bool on) {
  return REX_INTERFACE(rex::hid::IInputSystem)
      ->GetSettings()
      .vibration.Set(rex::SettingLayer::kRuntime, on)
      .has_value();
}

} // namespace bd::engine
