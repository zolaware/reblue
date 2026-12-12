/**
 * @file    engine/settings/settings.cpp
 * @license BSD 3-Clause, see LICENSE
 */
#include "engine/settings/settings.h"

#include <string>
#include <string_view>

#include <rex/module.h>
#include <rex/gpu/graphics_system.h>
#include <rex/hid/input_system.h>
#include <rex/ui/ui_system.h>

#include "core/cvar_table.h"
#include "platform/platform.h"

namespace bd::engine {

i32 GetFPSLimit() {
  auto *graphics = REX_GRAPHICS();
  return graphics ? static_cast<i32>(graphics->GetSettings().frame_limit.Get()) : 0;
}

bool SetFPSLimit(i32 limit) {
  auto *graphics = REX_GRAPHICS();
  return graphics && graphics->GetSettings()
                         .frame_limit.Set(rex::SettingLayer::kRuntime, static_cast<f64>(limit))
                         .has_value();
}

bool IsVibrationEnabled() {
  return REX_INPUT()->GetSettings().vibration.Get();
}

bool SetVibration(bool on) {
  return REX_INPUT()
      ->GetSettings()
      .vibration.Set(rex::SettingLayer::kRuntime, on)
      .has_value();
}

} // namespace bd::engine
