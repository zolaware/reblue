/**
 * @file    platform/platform.h
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <atomic>
#include <string_view>

#include <rex/apu/audio_system.h>
#include <rex/gpu/graphics_system.h>
#include <rex/hid/input_system.h>
#include <rex/ppc/recompiled_code.h>
#include <rex/kernel/title_runtime.h>
#include <rex/ui/ui_system.h>

#include "platform/content_sync.h"
#include "platform/desktop_shortcut.h"
#include "platform/host_devices.h"
#include "platform/hid.h"
#include "platform/http.h"
#include "platform/key_capture.h"
#include "platform/keyboard_bridge.h"
#include "platform/manifest.h"
#include "platform/native_window.h"
#include "platform/os_language.h"
#include "platform/reboot.h"
#include "platform/updates.h"

namespace bd::platform {

// The SDK UI, graphics, input and audio systems, each looked up once by Init,
// since REX_INTERFACE searches the modules on every call.
class Systems {
public:
  static Systems &Get();

  void Init();
  void Shutdown();

  rex::ui::IUISystem *UI() const { return ui_.load(std::memory_order_acquire); }
  rex::gpu::IGraphicsSystem *Graphics() const {
    return graphics_.load(std::memory_order_acquire);
  }
  rex::hid::IInputSystem *Input() const {
    return input_.load(std::memory_order_acquire);
  }
  rex::apu::IAudioSystem *Audio() const {
    return audio_.load(std::memory_order_acquire);
  }

private:
  std::atomic<rex::ui::IUISystem *> ui_{nullptr};
  std::atomic<rex::gpu::IGraphicsSystem *> graphics_{nullptr};
  std::atomic<rex::hid::IInputSystem *> input_{nullptr};
  std::atomic<rex::apu::IAudioSystem *> audio_{nullptr};
};

rex::ui::IUISystem *UI();

// The recompiled function at a title address, null when there is none.
PPCFunc *FindTitleFunction(u32 address);

rex::gpu::IGraphicsSystem *Graphics();
void ShowFatal(std::string_view title, std::string_view body);

} // namespace bd::platform
