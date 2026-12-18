/**
 * @file    ui/dev_panel/widgets.h
 * @brief   The dev panel's form controls: a labeled row, a hint, the issues of
 *          a field, and the inputs and pickers of the skill tab.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <imgui.h>
#include <rex/types.h>

#include "engine/engine.h"

namespace bd::ui {

inline constexpr float kLabelWidth = 190.0f;
inline constexpr float kControlWidth = 280.0f;
inline constexpr float kNumberWidth = 150.0f;
inline constexpr float kLetterWidth = 70.0f;
inline constexpr size_t kTextCapacity = 512;
inline constexpr size_t kFilterCapacity = 64;

inline const ImVec4 kIssueColor(1.0f, 0.45f, 0.40f, 1.0f);

void Label(std::string_view text);
void Hint(const std::string &text);
void ShowIssues(const std::vector<engine::PanelIssue> &issues,
                std::string_view field);
bool WholeInput(const char *id, i64 &value, float width = kNumberWidth);
bool TextInput(const char *id, std::string &value, float width);
std::string RangeHint(const engine::LuaField &field);
bool MemberCombo(const char *id, i64 &value, const engine::LuaField &field,
                 float width = kControlWidth);
bool MaskChecks(i64 &mask, const engine::LuaField &field);
bool NumberPick(const char *id, std::optional<i64> &value,
                const std::vector<u32> *list, bool offerZero, float width);
bool LetterPick(const char *id, std::string &letter);
bool CuePick(const char *id, std::string &cue,
             const std::vector<std::string> &cues,
             std::array<char, kFilterCapacity> &filter);
const std::vector<u32> *Numbers(const engine::PanelSnapshot &panel,
                                const std::string &key);

} // namespace bd::ui
