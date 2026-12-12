/**
 * @file    engine/settings/settings.cpp
 * @license BSD 3-Clause, see LICENSE
 */
#include "engine/settings/settings.h"

#include <string>
#include <string_view>

#include <rex/module.h>
#include <rex/hid/input_system.h>
#include <rex/ui/ui_system.h>

#include "core/cvar_table.h"
#include "platform/platform.h"

namespace bd::engine {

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
