/**
 * @file    ui/dev_panel/widgets.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "ui/dev_panel/widgets.h"

#include <algorithm>
#include <format>

#include <rex/string/text.h>

#include "ui/dev_panel/skill_form.h"

namespace bd::ui {

namespace {

using engine::EnumEntry;
using engine::LuaField;
using engine::PanelIssue;
using engine::PanelSnapshot;

} // namespace

void Label(std::string_view text) {
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted(text.data(), text.data() + text.size());
  ImGui::SameLine(kLabelWidth);
}

void Hint(const std::string &text) {
  ImGui::SameLine();
  ImGui::TextDisabled("%s", text.c_str());
}

void ShowIssues(const std::vector<PanelIssue> &issues, std::string_view field) {
  for (const PanelIssue &issue : issues)
    if (issue.field == field) {
      ImGui::SameLine();
      ImGui::TextColored(kIssueColor, "%s", issue.message.c_str());
    }
}

bool WholeInput(const char *id, i64 &value, float width) {
  ImGui::SetNextItemWidth(width);
  return ImGui::InputScalar(id, ImGuiDataType_S64, &value);
}

bool TextInput(const char *id, std::string &value, float width) {
  std::array<char, kTextCapacity> buffer{};
  std::copy_n(value.begin(), std::min(value.size(), buffer.size() - 1),
              buffer.begin());
  ImGui::SetNextItemWidth(width);
  if (!ImGui::InputText(id, buffer.data(), buffer.size()))
    return false;
  value = buffer.data();
  return true;
}

std::string RangeHint(const LuaField &field) {
  std::string text = std::format("{} to {}", field.low, field.high);
  if (!field.fallback.empty())
    text += std::format(", default {}", field.fallback);
  return text;
}

bool MemberCombo(const char *id, i64 &value, const LuaField &field,
                 float width) {
  std::string preview = MemberName(*field.set, value);
  if (preview.empty())
    preview = std::to_string(value);
  bool changed = false;
  ImGui::SetNextItemWidth(width);
  if (ImGui::BeginCombo(id, preview.c_str())) {
    for (const EnumEntry &entry : field.set->entries) {
      const std::string name(entry.name);
      if (ImGui::Selectable(name.c_str(), entry.value == value)) {
        value = entry.value;
        changed = true;
      }
    }
    for (const u32 number : field.numbers) {
      const std::string name = std::to_string(number);
      if (ImGui::Selectable(name.c_str(), number == value)) {
        value = number;
        changed = true;
      }
    }
    ImGui::EndCombo();
  }
  return changed;
}

bool MaskChecks(i64 &mask, const LuaField &field) {
  bool changed = false;
  const float right = ImGui::GetCursorScreenPos().x +
                      ImGui::GetContentRegionAvail().x;
  bool first = true;
  for (const EnumEntry &entry : field.set->entries) {
    const std::string name(entry.name);
    const float width = ImGui::CalcTextSize(name.c_str()).x +
                        ImGui::GetFrameHeight() +
                        ImGui::GetStyle().ItemInnerSpacing.x + 24.0f;
    if (!first &&
        ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + width <=
            right)
      ImGui::SameLine();
    first = false;
    bool on = (mask & entry.value) == entry.value;
    if (ImGui::Checkbox(name.c_str(), &on)) {
      mask = on ? (mask | entry.value)
                : (mask & ~static_cast<i64>(entry.value));
      changed = true;
    }
  }
  return changed;
}

const std::vector<u32> *Numbers(const PanelSnapshot &panel,
                                const std::string &key) {
  if (!panel.choices)
    return nullptr;
  const auto found = panel.choices->numbers.find(key);
  return found == panel.choices->numbers.end() ? nullptr : &found->second;
}

bool NumberPick(const char *id, std::optional<i64> &value,
                const std::vector<u32> *list, bool offerZero, float width) {
  bool changed = false;
  const std::string preview = value ? std::to_string(*value) : "-";
  ImGui::SetNextItemWidth(width);
  if (ImGui::BeginCombo(id, preview.c_str())) {
    if (ImGui::Selectable("-", !value.has_value())) {
      value.reset();
      changed = true;
    }
    if (offerZero && ImGui::Selectable("0", value == 0)) {
      value = 0;
      changed = true;
    }
    if (list)
      for (const u32 number : *list) {
        const std::string name = std::to_string(number);
        if (ImGui::Selectable(name.c_str(), value == static_cast<i64>(number))) {
          value = number;
          changed = true;
        }
      }
    ImGui::EndCombo();
  }
  return changed;
}

bool LetterPick(const char *id, std::string &letter) {
  bool changed = false;
  ImGui::SetNextItemWidth(kLetterWidth);
  if (ImGui::BeginCombo(id, letter.empty() ? "-" : letter.c_str())) {
    if (ImGui::Selectable("-", letter.empty())) {
      letter.clear();
      changed = true;
    }
    for (char c = 'a'; c <= 'z'; ++c) {
      const std::string name(1, c);
      if (ImGui::Selectable(name.c_str(), letter == name)) {
        letter = name;
        changed = true;
      }
    }
    ImGui::EndCombo();
  }
  return changed;
}

bool CuePick(const char *id, std::string &cue,
             const std::vector<std::string> &cues,
             std::array<char, kFilterCapacity> &filter) {
  bool changed = false;
  ImGui::SetNextItemWidth(kControlWidth);
  if (ImGui::BeginCombo(id, cue.empty() ? "-" : cue.c_str())) {
    ImGui::SetNextItemWidth(-1.0f);
    ImGui::InputTextWithHint("##cuefilter", "search", filter.data(),
                             filter.size());
    const std::string needle = rex::string::utf8_lower_ascii(filter.data());
    std::vector<size_t> shown;
    for (size_t i = 0; i < cues.size(); ++i)
      if (needle.empty() || cues[i].find(needle) != std::string::npos)
        shown.push_back(i);
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(shown.size()));
    while (clipper.Step())
      for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
        const std::string &name = cues[shown[static_cast<size_t>(row)]];
        if (ImGui::Selectable(name.c_str(), name == cue)) {
          cue = name;
          changed = true;
        }
      }
    clipper.End();
    ImGui::EndCombo();
  }
  return changed;
}

} // namespace bd::ui
