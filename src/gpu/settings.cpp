/**
 * @file    gpu/settings.cpp
 * @license BSD 3-Clause, see LICENSE
 */
#include "gpu/settings.h"

#include "platform/platform.h"

namespace bd::gpu {

bool IsVsyncEnabled() {
  rex::gpu::IGraphicsSystem *graphics = platform::Graphics();
  return !graphics || graphics->GetSettings().vsync.Get();
}

bool SetVsync(bool on) {
  rex::gpu::IGraphicsSystem *graphics = platform::Graphics();
  return graphics && graphics->GetSettings()
                         .vsync.Set(rex::SettingLayer::kRuntime, on)
                         .has_value();
}

} // namespace bd::gpu
