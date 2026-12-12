/**
 * @file    ui/dev_panel/presentation_section.h
 * @brief   The presentation section of the skill tab: the script, the effect
 *          files and the sound cues the technique plays.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <array>
#include <vector>

#include "engine/engine.h"
#include "ui/dev_panel/skill_edit.h"
#include "ui/dev_panel/widgets.h"

namespace bd::ui {

class PresentationSection {
public:
  void Draw(SkillEdit &cur, const engine::PanelSnapshot &panel,
            const std::vector<engine::PanelIssue> &issues);

private:
  std::array<char, kFilterCapacity> cueFilter_{};
};

} // namespace bd::ui
