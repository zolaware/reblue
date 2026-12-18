/**
 * @file    ui/dev_panel/presentation_section.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "ui/dev_panel/presentation_section.h"

#include <format>
#include <string>

#include <imgui.h>

namespace bd::ui {

void PresentationSection::Draw(SkillForm &cur,
                               const engine::PanelSnapshot &panel,
                               const std::vector<engine::PanelIssue> &issues) {
  ImGui::Separator();
  ImGui::TextUnformatted("presentation");
  const std::string path = "presentation.";

  if (cur.scriptOf) {
    Label("script_of");
    ImGui::TextUnformatted(std::to_string(*cur.scriptOf).c_str());
    Hint("plays the script of this stock skill");
    ShowIssues(issues, path + "script_of");
  } else if (cur.lines) {
    Label("script");
    const size_t count = cur.ScriptLineCount();
    ImGui::TextUnformatted(std::format("{} {} written in Lua", count,
                                       count == 1 ? "line" : "lines")
                               .c_str());
    Hint("read only, edit them in the skill file");
    ShowIssues(issues, path + "script");
  } else {
    Label("script");
    ImGui::SetNextItemWidth(kNumberWidth);
    const char *preview = cur.script.empty() ? "-" : cur.script.c_str();
    if (ImGui::BeginCombo("##script", preview)) {
      for (const engine::EnumEntry &label :
           engine::kScriptLabelSet.entries) {
        const std::string name(label.name);
        if (ImGui::Selectable(name.c_str(), cur.script == name))
          cur.script = name;
      }
      ImGui::EndCombo();
    }
    if (cur.HasSwingScript())
      Hint("a sword swing pose, the damage numbers show 50 to 125 ticks "
           "after the start");
    else if (cur.script == "gs01c" || cur.script == "pl01c")
      Hint("a pose on the owner alone");
    ShowIssues(issues, path + "script");
  }

  Label("eff_id");
  const std::string listKey = cur.EffectListKey();
  NumberPick("##eff_id", cur.effId,
             listKey.empty() ? nullptr : Numbers(panel, listKey), true,
             kNumberWidth);
  if (!cur.scriptOf && cur.HasSwingScript())
    Hint("files bef_N.efp and bef_Nc.efp");
  else if (!listKey.empty())
    Hint("the numbers every effect line of the script has files for");
  ShowIssues(issues, path + "eff_id");

  Label("charge_sub");
  LetterPick("##charge_sub", cur.chargeSub);
  ShowIssues(issues, path + "charge_sub");
  Label("charge_id");
  const std::string chargeSub = cur.chargeSub.empty() ? "a" : cur.chargeSub;
  NumberPick("##charge_id", cur.chargeId, Numbers(panel, "sub:" + chargeSub),
             false, kNumberWidth);
  ShowIssues(issues, path + "charge_id");

  Label("reflect_sub");
  LetterPick("##reflect_sub", cur.reflectSub);
  ShowIssues(issues, path + "reflect_sub");
  Label("reflect_id");
  NumberPick("##reflect_id", cur.reflectId,
             cur.reflectSub.empty() ? nullptr
                                    : Numbers(panel, "sub:" + cur.reflectSub),
             true, kNumberWidth);
  ShowIssues(issues, path + "reflect_id");

  const std::vector<std::string> noCues;
  const std::vector<std::string> &cues =
      panel.choices ? panel.choices->cues : noCues;
  Label("se");
  ImGui::TextUnformatted(std::format("{} of {}", cur.cues.size(),
                                     engine::kPresentationCueMax)
                             .c_str());
  ImGui::SameLine();
  ImGui::BeginDisabled(cur.cues.size() >= engine::kPresentationCueMax);
  if (ImGui::Button("add##cue"))
    cur.cues.emplace_back();
  ImGui::EndDisabled();
  ShowIssues(issues, path + "se");
  int removeCue = -1;
  for (size_t i = 0; i < cur.cues.size(); ++i) {
    ImGui::PushID(static_cast<int>(i));
    ImGui::Indent(24.0f);
    CuePick("##cue", cur.cues[i], cues, cueFilter_);
    ImGui::SameLine();
    ImGui::BeginDisabled(cur.cues[i].empty());
    if (ImGui::Button("Play"))
      engine::LuaMods::Get().RequestScratchExec(
          std::format("sound.Play(\"{}\")", cur.cues[i]));
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("remove"))
      removeCue = static_cast<int>(i);
    ImGui::Unindent(24.0f);
    ImGui::PopID();
  }
  if (removeCue >= 0)
    cur.cues.erase(cur.cues.begin() + removeCue);
  if (cues.empty())
    ImGui::TextDisabled("the sound list is not read yet");
}

} // namespace bd::ui
