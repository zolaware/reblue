/**
 * @file    engine/settings.cpp
 * @license BSD 3-Clause, see LICENSE
 */
#include "engine/settings.h"

#include <string>
#include <string_view>

#include "core/cvar_table.h"
#include "platform/platform.h"

namespace bd::engine {

HudMode GetHudMode() {
  return static_cast<HudMode>(bd::cvars::Get().hud_mode.Get());
}

i32 GetFPSLimit() {
  rex::gpu::IGraphicsSystem *graphics = platform::Graphics();
  return graphics ? static_cast<i32>(graphics->GetSettings().frame_limit.Get()) : 0;
}

bool SetFPSLimit(i32 limit) {
  rex::gpu::IGraphicsSystem *graphics = platform::Graphics();
  return graphics && graphics->GetSettings()
                         .frame_limit.Set(rex::SettingLayer::kRuntime, static_cast<f64>(limit))
                         .has_value();
}

bool IsVibrationEnabled() {
  return platform::HID().GetSettings().vibration.Get();
}

bool SetVibration(bool on) {
  return platform::HID()
      .GetSettings()
      .vibration.Set(rex::SettingLayer::kRuntime, on)
      .has_value();
}

} // namespace bd::engine
