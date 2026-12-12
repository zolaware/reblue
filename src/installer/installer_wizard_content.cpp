/**
 * @file    installer/installer_wizard_content.cpp
 * @brief   The wizard's Content page. Discs, languages, the install folder
 *          and DLC.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "installer/installer_wizard.h"

#include <imgui.h>
#include <rex/string/text.h>
#include <rex/ui/style.h>
#include <rex/ui/ui_system.h>

#include <functional>
#include <string>
#include <vector>

#include "core/i18n.h"
#include "ui/ui.h"
#include "vfs/vfs.h"

namespace bd::installer {
namespace {
constexpr rex::ui::Color kDim = rex::ui::Color::FromRGBA(0.32f, 0.34f, 0.40f);

std::string UpperJoin(const std::vector<std::string> &codes) {
  std::string out;
  for (const auto &code : codes) {
    if (!out.empty())
      out += ", ";
    out += rex::string::utf8_upper_ascii(code);
  }
  return out;
}

float RemoveButtonWidth(const std::string &label) {
  return ImGui::CalcTextSize(label.c_str()).x +
         ImGui::GetStyle().FramePadding.x * 2.0f + 16.0f;
}

void Light(bool on) {
  const float h = ImGui::GetFrameHeight();
  const ImVec2 p = ImGui::GetCursorScreenPos();
  ImGui::GetWindowDrawList()->AddCircleFilled(
      ImVec2(p.x + h * 0.5f, p.y + h * 0.5f), h * 0.22f,
      rex::ui::ToImU32(on ? bd::ui::Theme::kSuccess : kDim));
  ImGui::Dummy(ImVec2(h, h));
}

void FilenameCell(const std::filesystem::path &path) {
  if (path.empty()) {
    ImGui::TextDisabled(
        "%s", I18N::Get().Text("installer.status.not_selected").c_str());
    return;
  }
  ImGui::TextUnformatted(path.filename().string().c_str());
  if (ImGui::IsItemHovered()) {
    ImGui::SetTooltip("%s", path.string().c_str());
  }
}
} // namespace

void InstallerWizard::DirectoryRow(const char *heading, const char *sublabel,
                                   const std::filesystem::path &path,
                                   const char *id,
                                   const std::function<void()> &on_change) {
  ImGui::PushID(id);
  // Align text baseline to the Change button so the row reads as one line.
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted(heading);
  ImGui::SameLine();
  ImGui::PushStyleColor(ImGuiCol_Text, rex::ui::ToImVec4(bd::ui::Theme::kHint));
  ImGui::TextUnformatted(sublabel);
  ImGui::PopStyleColor();
  ImGui::SameLine();
  if (ImGui::Button(I18N::Get().Text("installer.button.change").c_str()))
    on_change();

  PathLine(path.empty() ? I18N::Get().Text("installer.status.not_selected")
                        : path.string(),
           path.empty());
  ImGui::PopID();
}

void InstallerWizard::DrawContent() {
  DrawTitle(
      I18N::Get()
          .Text(repair_ ? "installer.title.repair" : "installer.title.main")
          .c_str());
  ImGui::Spacing();

  if (repair_) {
    ImGui::TextWrapped("%s",
                       I18N::Get().Text("installer.repair_notice").c_str());
    ImGui::Spacing();
  }

  DrawDiscs();

  if (!repair_) {
    ImGui::Dummy(ImVec2(0, 10));
    DrawLanguages();
  }

  ImGui::Dummy(ImVec2(0, 10));
  SectionHeader(I18N::Get().Text("installer.section.install_dir").c_str());
  if (!repair_)
    DrawInstallMode();
  if (connector_ == InstallConnector::kPortableFile) {
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(
        I18N::Get().Text("installer.install_location").c_str());
    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_Text, rex::ui::ToImVec4(bd::ui::Theme::kHint));
    ImGui::TextUnformatted(I18N::Get()
                               .Text(repair_ ? "installer.hint.existing"
                                             : "installer.hint.portable")
                               .c_str());
    ImGui::PopStyleColor();
    PathLine(install_dir_.string(), false);
  } else {
    DirectoryRow(
        I18N::Get().Text("installer.install_location").c_str(),
        I18N::Get()
            .Text(repair_ ? "installer.hint.existing" : "installer.hint.space")
            .c_str(),
        install_dir_, "install_dir", [this]() { PickInstallDir(); });
  }

  ImGui::Dummy(ImVec2(0, 10));
  DrawDLCSection();
  DrawFooter();
}

void InstallerWizard::DrawDiscs() {
  SectionHeader(I18N::Get().Text("installer.section.sources").c_str());

  const std::string remove_label = I18N::Get().Text("installer.dlc.remove");
  const float remove_width = RemoveButtonWidth(remove_label);

  const ImGuiTableFlags flags =
      ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_NoBordersInBody;
  if (ImGui::BeginTable("##sources", 4, flags)) {
    ImGui::TableSetupColumn("##light", ImGuiTableColumnFlags_WidthFixed,
                            ImGui::GetFrameHeight());
    ImGui::TableSetupColumn("##disc", ImGuiTableColumnFlags_WidthFixed, 70.0f);
    ImGui::TableSetupColumn("##file", ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableSetupColumn("##remove", ImGuiTableColumnFlags_WidthFixed,
                            remove_width);

    for (int i = 0; i < kDiscCount; ++i) {
      ImGui::PushID(i);
      ImGui::TableNextRow();

      ImGui::TableSetColumnIndex(0);
      Light(discs_[i].Filled());

      ImGui::TableSetColumnIndex(1);
      ImGui::AlignTextToFramePadding();
      ImGui::TextUnformatted(kDiscLabels[i]);

      ImGui::TableSetColumnIndex(2);
      ImGui::AlignTextToFramePadding();
      FilenameCell(discs_[i].source);

      ImGui::TableSetColumnIndex(3);
      if (discs_[i].Filled() &&
          ImGui::Button(remove_label.c_str(), ImVec2(remove_width, 0)))
        RemoveSource(i);

      ImGui::PopID();
    }
    ImGui::EndTable();
  }

  ImGui::Spacing();
  ImGui::BeginDisabled(AllDiscsFilled());
  if (ImGui::Button(I18N::Get().Text("installer.button.add_source").c_str(),
                    ImVec2(0, 0)))
    PickSource();
  ImGui::EndDisabled();
  if (!sources_status_.empty()) {
    ImGui::SameLine(0, 12);
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(rex::ui::ToImVec4(bd::ui::Theme::kWarning), "%s", sources_status_.c_str());
  }
}

void InstallerWizard::DrawLanguages() {
  SectionHeader(I18N::Get().Text("installer.section.languages").c_str());

  if (lang_picks_.empty()) {
    ImGui::TextDisabled("%s",
                        I18N::Get().Text("installer.language.none").c_str());
    return;
  }

  const std::string text_label = I18N::Get().Text("installer.language.text");
  const float text_width = ImGui::GetFrameHeight() +
                           ImGui::GetStyle().ItemInnerSpacing.x +
                           ImGui::CalcTextSize(text_label.c_str()).x + 16.0f;
  const std::string voice_label = I18N::Get().Text("installer.language.voice");
  const float voice_width = ImGui::GetFrameHeight() +
                            ImGui::GetStyle().ItemInnerSpacing.x +
                            ImGui::CalcTextSize(voice_label.c_str()).x + 16.0f;

  ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(0, 5));
  if (ImGui::BeginTable("##languages", 3,
                        ImGuiTableFlags_SizingFixedFit |
                            ImGuiTableFlags_NoBordersInBody)) {
    ImGui::TableSetupColumn("##name", ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableSetupColumn("##text", ImGuiTableColumnFlags_WidthFixed,
                            text_width);
    ImGui::TableSetupColumn("##voice", ImGuiTableColumnFlags_WidthFixed,
                            voice_width);

    for (size_t i = 0; i < lang_picks_.size(); ++i) {
      LanguageChoice &pick = lang_picks_[i];
      const bool locked = pick.code == vfs::BootLanguages::kRequired;
      ImGui::PushID(static_cast<int>(i));
      ImGui::TableNextRow();

      ImGui::TableSetColumnIndex(0);
      ImGui::AlignTextToFramePadding();
      ImGui::TextUnformatted(I18N::Get().LanguageName(pick.code).c_str());

      ImGui::BeginDisabled(locked);
      ImGui::TableSetColumnIndex(1);
      if (disc_langs_.HasText(pick.code))
        ImGui::Checkbox(text_label.c_str(),&pick.text);

      ImGui::TableSetColumnIndex(2);
      if (disc_langs_.HasVoice(pick.code))
        ImGui::Checkbox(voice_label.c_str(),&pick.voice);
      ImGui::EndDisabled();

      ImGui::PopID();
    }
    ImGui::EndTable();
  }
  ImGui::PopStyleVar();

  ImGui::Spacing();
  const std::string voices = UpperJoin(disc_langs_.Voice());
  const std::string movies_label =
      voices.empty() ? I18N::Get().Text("installer.language.movies")
                     : I18N::Get().Fmt("installer.language.movies_of", voices);
  ImGui::Checkbox(movies_label.c_str(), &movies_);
}

void InstallerWizard::DrawInstallMode() {
  const bool portable = connector_ == InstallConnector::kPortableFile;
  if (ImGui::RadioButton(I18N::Get().Text("installer.mode.installed").c_str(),
                         !portable))
    SetPortable(false);
  ImGui::SameLine(0, 24);
  ImGui::BeginDisabled(!portable_allowed_);
  if (ImGui::RadioButton(I18N::Get().Text("installer.mode.portable").c_str(),
                         portable))
    SetPortable(true);
  ImGui::EndDisabled();
  if (!portable_allowed_) {
    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_Text, rex::ui::ToImVec4(bd::ui::Theme::kHint));
    ImGui::TextUnformatted(I18N::Get()
                               .Text(!InstallConfig::PortableSupported()
                                         ? "installer.hint.portable_packaged"
                                         : "installer.hint.portable_readonly")
                               .c_str());
    ImGui::PopStyleColor();
  }
}

void InstallerWizard::DrawDLCSection() {
  SectionHeader(I18N::Get().Text("installer.section.dlc").c_str());

  auto &dlc = bd::vfs::VFS::Get().DLC();
  const size_t count = dlc.Count();
  if (count == 0) {
    ImGui::TextDisabled("%s", I18N::Get().Text("installer.dlc.none").c_str());
  } else {
    const std::string remove_label = I18N::Get().Text("installer.dlc.remove");
    const float remove_width = RemoveButtonWidth(remove_label);

    // A checkbox against a name says what the column headings used to, so the
    // rows carry nothing over them.
    ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(0, 5));
    if (ImGui::BeginTable("##dlc", 3,
                          ImGuiTableFlags_SizingFixedFit |
                              ImGuiTableFlags_NoBordersInBody)) {
      ImGui::TableSetupColumn("##on", ImGuiTableColumnFlags_WidthFixed,
                              ImGui::GetFrameHeight());
      ImGui::TableSetupColumn("##name", ImGuiTableColumnFlags_WidthStretch);
      ImGui::TableSetupColumn("##remove", ImGuiTableColumnFlags_WidthFixed,
                              remove_width);

      for (size_t i = 0; i < count; ++i) {
        ImGui::PushID(static_cast<int>(i));
        ImGui::TableNextRow();

        ImGui::TableSetColumnIndex(0);
        bool enabled = dlc.IsEnabled(i);
        if (ImGui::Checkbox("##enabled", &enabled))
          dlc.SetEnabled(i, enabled);

        ImGui::TableSetColumnIndex(1);
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(dlc.At(i).display_name.c_str());

        ImGui::TableSetColumnIndex(2);
        if (ImGui::Button(remove_label.c_str(), ImVec2(remove_width, 0))) {
          const std::string name = dlc.At(i).display_name;
          dlc.Remove(i);
          dlc.Reload();
          dlc_results_.push_back(
              {true, I18N::Get().Fmt("installer.dlc.removed", name)});
          ImGui::PopID();
          break;
        }

        ImGui::PopID();
      }
      ImGui::EndTable();
    }
    ImGui::PopStyleVar();
  }

  ImGui::Spacing();
  const rex::ui::Style &style = REX_UI()->GetStyle();
  if (ImGui::Button(I18N::Get().Text("installer.dlc.add_file").c_str(),
                    ImVec2(style.metrics.value_width, 0)))
    PickAndInstallDLC();

  if (!dlc_results_.empty()) {
    ImGui::Spacing();
    for (const auto &r : dlc_results_) {
      const ImVec4 col = rex::ui::ToImVec4(r.ok ? bd::ui::Theme::kSuccess
                                                : bd::ui::Theme::kError);
      ImGui::TextColored(col, "%s", r.message.c_str());
    }
  }
}

} // namespace bd::installer
