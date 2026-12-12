/**
 * @file    ui/update_prompt_dialog.h
 * @brief   Offers the newer build a startup check found: accept downloads,
 *          verifies and applies it, decline drops it for the session. Raises
 *          the offer and the readout of the startup checks when either check
 *          changes state.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <memory>
#include <string>

#include <rex/types.h>

#include <rex/ui/ui_system.h>

#include "engine/engine.h"
#include "ui/update_status.h"

struct ImGuiIO;

namespace bd::ui {

struct UpdatePromptContext {
  std::string version;
  u64 size = 0; // artifact size in bytes, for the offer text
};

// The download runs in Updates, not here, so closing this mid-download costs
// nothing and the dialog owns no thread.
class UpdatePromptDialog final : public rex::ui::DialogBase {
public:
  explicit UpdatePromptDialog(UpdatePromptContext ctx);

  bool Draw(ImGuiIO &io) override;

private:
  engine::HostPointerClaim pointer_;
  UpdatePromptContext ctx_;
  bool accepted_ = false;
  bool reboot_requested_ = false;
};

class UpdateOffer {
public:
  // Watches both startup checks. Each change posts a UI thread task that
  // raises the prompt the first time Updates::Newer() has an answer, and
  // raises the corner readout while either check is working and removes it
  // once neither has anything to report.
  void Init(rex::ui::IUISystem &ui);

  // UI thread only. A task posted before this does nothing.
  void Close();

private:
  void Show();
  void ShowPrompt();
  void ShowStatus();

  rex::ui::IUISystem *ui_ = nullptr;
  // The check the prompt last answered, so a re-run offers its build instead
  // of reading as the one the user declined.
  u32 prompt_generation_ = 0;
  std::unique_ptr<UpdateStatusOverlay> status_;
  rex::ScopeGuard status_guard_;
  rex::ScopeGuard updates_watch_;
  rex::ScopeGuard content_watch_;
};

} // namespace bd::ui
