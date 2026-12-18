/**
 * @file    ui/screen_fade.h
 * @brief   Draws the full-screen fade veil over the output.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <rex/ui/ui_system.h>

struct ImGuiIO;

namespace bd::ui {

class FadeOverlay final : public rex::ui::DialogBase {
public:
  explicit FadeOverlay(rex::ui::IUISystem &ui);
  ~FadeOverlay();

  bool Draw(ImGuiIO &io) override;
};

} // namespace bd::ui
