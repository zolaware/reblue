/**
 * @file    ui/update_prompt_dialog.h
 * @brief   Offers the newer build a startup check found: accept downloads,
 *          verifies and applies it, decline drops it for the session. Raises
 *          the offer and the readout of the startup checks from the overlay
 *          frames.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <atomic>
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
  void OnClose() override { closed_.store(true); }
  bool IsClosed() const { return closed_.load(); }

private:
  engine::HostPointerClaim pointer_;
  UpdatePromptContext ctx_;
  bool accepted_ = false;
  bool reboot_requested_ = false;
  std::atomic<bool> closed_{false};
};

class UpdateOffer {
public:
  // Raises the prompt the first time Updates::Newer() has an answer, then
  // raises the corner readout while either startup check is working and
  // removes it once neither has anything to report.
  void Show(rex::ui::IUISystem &ui);

  // Whether either startup check has something to put on screen. The overlay
  // check before a draw needs this because the calls that raise those dialogs
  // run behind it, so HasDialogs alone would never let the first one through.
  bool Pending() const;

  void Close();

private:
  void ShowPrompt(rex::ui::IUISystem &ui);
  void ShowStatus(rex::ui::IUISystem &ui);

  // The check the prompt last answered, so a re-run offers its build instead
  // of reading as the one the user declined.
  u32 prompt_generation_ = 0;
  std::unique_ptr<UpdateStatusOverlay> status_;
  rex::ScopeGuard status_guard_;
  std::unique_ptr<UpdatePromptDialog> prompt_;
  rex::ScopeGuard prompt_guard_;
};

} // namespace bd::ui
