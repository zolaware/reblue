/**
 * @file    platform/host_ui.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "platform/platform.h"

#include <string>

#include <rex/module.h>
#include <rex/platform/process.h>

namespace bd::platform {

Systems &Systems::Get() {
  static Systems instance;
  return instance;
}

void Systems::Init() {
  ui_.store(REX_INTERFACE(rex::ui::IUISystem), std::memory_order_release);
  graphics_.store(REX_INTERFACE(rex::gpu::IGraphicsSystem),
                  std::memory_order_release);
  input_.store(REX_INTERFACE(rex::hid::IInputSystem), std::memory_order_release);
  audio_.store(REX_INTERFACE(rex::apu::IAudioSystem), std::memory_order_release);
}

void Systems::Shutdown() {
  ui_.store(nullptr, std::memory_order_release);
  graphics_.store(nullptr, std::memory_order_release);
  input_.store(nullptr, std::memory_order_release);
  audio_.store(nullptr, std::memory_order_release);
}

rex::ui::IUISystem *UI() { return Systems::Get().UI(); }

PPCFunc *FindTitleFunction(u32 address) {
  rex::kernel::TitleRuntime *title = REX_RUNTIME();
  if (!title)
    return nullptr;
  auto found = title->FindFunction(address);
  return found ? *found : nullptr;
}

rex::gpu::IGraphicsSystem *Graphics() { return Systems::Get().Graphics(); }

void ShowFatal(std::string_view title, std::string_view body) {
  if (rex::ui::IUISystem *ui = UI()) {
    ui->ShowMessage(rex::MessageType::kError, title, body);
    return;
  }
  rex::ShowMessageBox(rex::MessageType::kError,
                      std::string(title) + "\n\n" + std::string(body));
}

} // namespace bd::platform
