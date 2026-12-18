/**
 * @file    ui/screen_fade.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "ui/screen_fade.h"

#include <imgui.h>
#include <rex/ui/style.h>

#include "engine/engine.h"

namespace bd::ui {

FadeOverlay::FadeOverlay(rex::ui::IUISystem &) {}

FadeOverlay::~FadeOverlay() = default;

bool FadeOverlay::Draw(ImGuiIO &io) {
  const f32 level = engine::ScreenFade::Get().Step(io.DeltaTime);
  if (level <= 0.0f)
    return true;
  ImGui::GetForegroundDrawList()->AddRectFilled(
      ImVec2(0.0f, 0.0f), io.DisplaySize,
      rex::ui::ToImU32(rex::ui::colors::kBlack.WithAlpha(level)));
  return true;
}

} // namespace bd::ui
