/**
 * @file    ui/dev_panel/effects_section.h
 * @brief   The effects section of the skill tab: the effect rows of the
 *          technique, each inline or a reference to an effect row, in order.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <array>
#include <cstddef>
#include <string_view>
#include <vector>

#include "engine/engine.h"
#include "ui/dev_panel/skill_edit.h"
#include "ui/dev_panel/widgets.h"

namespace bd::ui {

inline constexpr std::string_view kEffectTab = "effect";

class EffectsSection {
public:
  void Draw(std::vector<EffectEdit> &effects,
            const std::vector<engine::PanelIssue> &issues);

private:
  void DrawPick(bool &open, std::vector<EffectEdit> &effects);
  void DrawEffect(size_t index, EffectEdit &e,
                  const std::vector<engine::PanelIssue> &issues);

  std::array<char, kFilterCapacity> filter_{};
};

} // namespace bd::ui
