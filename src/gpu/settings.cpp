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
  auto *graphics = REX_INTERFACE(rex::gpu::IGraphicsSystem);
  return !graphics || graphics->GetSettings().vsync.Get();
}

bool SetVsync(bool on) {
  auto *graphics = REX_INTERFACE(rex::gpu::IGraphicsSystem);
  return graphics && graphics->GetSettings()
                         .vsync.Set(rex::SettingLayer::kRuntime, on)
                         .has_value();
}

} // namespace bd::gpu
