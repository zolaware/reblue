/**
 * @file    ui/dev_panel/effects_section.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "ui/dev_panel/effects_section.h"

#include <format>
#include <memory>
#include <string>
#include <utility>

#include <imgui.h>
#include <rex/string/text.h>

namespace bd::ui {

namespace {

using engine::EnumEntry;
using engine::LuaField;
using engine::LuaMods;
using engine::PanelIssue;

} // namespace

void EffectsSection::DrawPick(bool &open, std::vector<EffectForm> &effects) {
  if (open) {
    ImGui::OpenPopup("effect_pick");
    open = false;
  }
  if (!ImGui::BeginPopup("effect_pick"))
    return;
  const std::shared_ptr<const engine::BrowseSnapshot> rows =
      LuaMods::Get().Browse(kEffectTab);
  ImGui::SetNextItemWidth(320.0f);
  ImGui::InputTextWithHint("##effectfilter", "search", filter_.data(),
                           filter_.size());
  const std::string needle = rex::string::utf8_lower_ascii(filter_.data());
  if (rows) {
    std::vector<size_t> shown;
    std::vector<std::string> labels(rows->rows.size());
    for (size_t i = 0; i < rows->rows.size(); ++i) {
      const engine::MirrorRow &row = rows->rows[i];
      std::string type;
      for (const engine::MirrorEntry &field : row.fields)
        if (field.name == "engine_type")
          type = field.value;
      labels[i] = std::format("{}  {}", row.id, type);
      if (needle.empty() ||
          rex::string::utf8_lower_ascii(labels[i]).find(needle) != std::string::npos)
        shown.push_back(i);
    }
    ImGui::BeginChild("##effectrows", ImVec2(320.0f, 260.0f));
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(shown.size()));
    while (clipper.Step())
      for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
        const size_t i = shown[static_cast<size_t>(row)];
        if (ImGui::Selectable(labels[i].c_str()) &&
            effects.size() < engine::kSkillEffectMax) {
          EffectForm ref;
          ref.inlineRow = false;
          ref.ref = rows->rows[i].id;
          effects.push_back(ref);
          ImGui::CloseCurrentPopup();
        }
      }
    clipper.End();
    ImGui::EndChild();
  } else {
    ImGui::TextDisabled("the effect rows are not loaded");
  }
  ImGui::EndPopup();
}

void EffectsSection::DrawEffect(size_t index, EffectForm &e,
                                const std::vector<PanelIssue> &issues) {
  const std::string at = std::format("effects.{}", index + 1);
  ImGui::PushID(static_cast<int>(index));
  Label(std::format("{}", index + 1));
  if (!e.inlineRow) {
    ImGui::TextUnformatted("effect");
    ImGui::SameLine();
    WholeInput("##ref", e.ref, kNumberWidth);
    ImGui::PopID();
    return;
  }

  LuaField typeField = EffectForm::Field("type");
  const std::string typeName = e.TypeName();
  ImGui::TextUnformatted("type");
  ImGui::SameLine();
  {
    std::string preview = typeName.empty() ? std::to_string(e.type) : typeName;
    ImGui::SetNextItemWidth(kControlWidth);
    if (ImGui::BeginCombo("##type", preview.c_str())) {
      for (const EnumEntry &entry : typeField.set->entries) {
        if (entry.name == EffectForm::Field("ability").withType)
          continue;
        const std::string name(entry.name);
        if (ImGui::Selectable(name.c_str(), entry.value == e.type))
          e.type = entry.value;
      }
      ImGui::EndCombo();
    }
  }
  ShowIssues(issues, at + ".type");
  if (typeName == EffectForm::Field("ability").withType)
    ImGui::TextColored(kIssueColor, "the panel does not edit this type");

  const auto row = [](std::string_view name) {
    ImGui::Indent(24.0f);
    Label(name);
  };
  const auto end = [] { ImGui::Unindent(24.0f); };

  row("id");
  ImGui::Checkbox("##hasid", &e.hasId);
  if (e.hasId) {
    ImGui::SameLine();
    WholeInput("##id", e.id, kNumberWidth);
  }
  ShowIssues(issues, at + ".id");
  end();

  const LuaField *paramField = e.ParamField();
  if (typeName == EffectForm::Field("status").withType) {
    row("status");
    MemberCombo("##status", e.status, EffectForm::Field("status"));
    end();
  } else if (typeName == EffectForm::Field("state").withType) {
    row("state");
    MemberCombo("##state", e.state, EffectForm::Field("state"));
    end();
    if (e.TakesAttackKind()) {
      row("attack_kind");
      MemberCombo("##attack_kind", e.attackKind,
                  EffectForm::Field("attack_kind"));
      ShowIssues(issues, at + ".attack_kind");
      end();
    }
  } else if (paramField && paramField->name == "timed") {
    row("timed");
    bool timed = e.param == 1;
    if (ImGui::Checkbox("##timed", &timed))
      e.param = timed ? 1 : 0;
    end();
  } else if (paramField && paramField->set &&
             !paramField->set->entries.empty()) {
    row(paramField->name);
    MemberCombo("##param", e.param, *paramField);
    ShowIssues(issues, std::format("{}.{}", at, paramField->name));
    end();
  } else if (e.TakesFamily()) {
    row("family");
    WholeInput("##family", e.value);
    ShowIssues(issues, at + ".family");
    end();
  } else if (paramField && !paramField->set) {
    row("param");
    WholeInput("##param", e.param);
    ShowIssues(issues, at + ".param");
    end();
  }

  if (!e.TakesFamily()) {
    row("value");
    WholeInput("##value", e.value);
    ShowIssues(issues, at + ".value");
    end();
  }
  if (!e.TakesAttackKind()) {
    row("duration");
    WholeInput("##duration", e.duration);
    ShowIssues(issues, at + ".duration");
    end();
  }
  row("rate");
  WholeInput("##rate", e.rate);
  Hint(RangeHint(EffectForm::Field("rate")));
  ShowIssues(issues, at + ".rate");
  end();
  row("mode");
  MemberCombo("##mode", e.mode, EffectForm::Field("mode"));
  ShowIssues(issues, at + ".mode");
  end();
  if (e.IsHPOrMP()) {
    row("attributes");
    MaskChecks(e.attributes, EffectForm::Field("attributes"));
    ShowIssues(issues, at + ".attributes");
    end();
  }
  ImGui::PopID();
}

void EffectsSection::Draw(std::vector<EffectForm> &effects,
                          const std::vector<PanelIssue> &issues) {
  Label("effects");
  ImGui::TextUnformatted(
      std::format("{} of {}", effects.size(), engine::kSkillEffectMax)
          .c_str());
  ImGui::SameLine();
  const bool room = effects.size() < engine::kSkillEffectMax;
  ImGui::BeginDisabled(!room);
  if (ImGui::Button("add")) {
    EffectForm effect = EffectForm::New();
    effects.push_back(effect);
  }
  ImGui::SameLine();
  bool pick = false;
  if (ImGui::Button("from effect"))
    pick = true;
  ImGui::EndDisabled();
  DrawPick(pick, effects);
  ShowIssues(issues, "effects");

  int move = -1;
  int direction = 0;
  int remove = -1;
  for (size_t i = 0; i < effects.size(); ++i) {
    ImGui::Separator();
    DrawEffect(i, effects[i], issues);
    ImGui::PushID(static_cast<int>(i));
    ImGui::Indent(24.0f);
    ImGui::BeginDisabled(i == 0);
    if (ImGui::Button("up")) {
      move = static_cast<int>(i);
      direction = -1;
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(i + 1 == effects.size());
    if (ImGui::Button("down")) {
      move = static_cast<int>(i);
      direction = 1;
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("remove"))
      remove = static_cast<int>(i);
    ImGui::Unindent(24.0f);
    ImGui::PopID();
  }
  if (move >= 0)
    std::swap(effects[static_cast<size_t>(move)],
              effects[static_cast<size_t>(move + direction)]);
  if (remove >= 0)
    effects.erase(effects.begin() + remove);

  for (size_t i = 0; i < effects.size(); ++i) {
    const EffectForm &first = effects[i];
    const std::string firstType = first.TypeName();
    if (!first.inlineRow || (firstType != "status_ailment" &&
                             firstType != "buff_or_debuff"))
      continue;
    for (size_t j = i + 1; j < effects.size(); ++j)
      if (effects[j].inlineRow && effects[j].TypeName() == "hp_change") {
        ImGui::TextColored(kIssueColor,
                           "effect %zu comes before an hp_change effect, "
                           "and a miss of an earlier hp row stops a later "
                           "one only",
                           i + 1);
        break;
      }
  }
}

} // namespace bd::ui
