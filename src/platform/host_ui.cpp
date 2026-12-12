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
#include <rex/ui/ui_system.h>

namespace bd::platform {

PPCFunc *FindTitleFunction(u32 address) {
  rex::kernel::TitleRuntime *title = REX_RUNTIME();
  if (!title)
    return nullptr;
  auto found = title->FindFunction(address);
  return found ? *found : nullptr;
}

void ShowFatal(std::string_view title, std::string_view body) {
  if (auto *ui = REX_INTERFACE(rex::ui::IUISystem)) {
    ui->ShowMessage(rex::MessageType::kError, title, body);
    return;
  }
  rex::ShowMessageBox(rex::MessageType::kError,
                      std::string(title) + "\n\n" + std::string(body));
}

} // namespace bd::platform
