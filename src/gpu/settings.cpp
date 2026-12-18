/**
 * @file    gpu/settings.cpp
 * @license BSD 3-Clause, see LICENSE
 */
#include <rex/module.h>
#include <rex/gpu/graphics_system.h>
#include <rex/ui/ui_system.h>

#include "gpu/settings.h"

#include "platform/platform.h"

namespace bd::gpu {

bool IsVsyncEnabled() {
  auto *graphics = REX_GRAPHICS();
  return !graphics || graphics->GetSettings().vsync.Get();
}

bool SetVsync(bool on) {
  auto *graphics = REX_GRAPHICS();
  return graphics && graphics->GetSettings()
                         .vsync.Set(rex::SettingLayer::kRuntime, on)
                         .has_value();
}

i32 GetFPSLimit() {
  auto *graphics = REX_GRAPHICS();
  return graphics ? static_cast<i32>(graphics->GetSettings().frame_limit.Get())
                  : 0;
}

bool SetFPSLimit(i32 limit) {
  auto *graphics = REX_GRAPHICS();
  return graphics && graphics->GetSettings()
                         .frame_limit
                         .Set(rex::SettingLayer::kRuntime,
                              static_cast<f64>(limit))
                         .has_value();
}

} // namespace bd::gpu
