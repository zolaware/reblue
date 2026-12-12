/**
 * @file    installer/installer_wizard_options.cpp
 * @brief   The wizard's Options page. Display and graphics rows from the
 *          config menu, and the preferences.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "installer/installer_wizard.h"

#include <imgui.h>
#include <rex/platform.h>

#include <cstring>
#include <functional>
#include <string>

#include "core/cvar_table.h"
#include "core/i18n.h"
#include "core/logging.h"
#include "core/settings.h"
#include "engine/engine.h"

namespace bd::installer {
namespace {
// The label column on the Options page. Wide enough for the longest row label
// the catalog carries, so every value strip on the page starts at one x.
constexpr float kLabelColumn = 190.0f;

bool BeginRows(const char *id) {
  if (!ImGui::BeginTable(id, 2, ImGuiTableFlags_SizingFixedFit))
    return false;
  ImGui::TableSetupColumn("##label", ImGuiTableColumnFlags_WidthFixed,
                          kLabelColumn);
  ImGui::TableSetupColumn("##value", ImGuiTableColumnFlags_WidthStretch);
  return true;
}

// The width every row's dropdown gets, off the longest value any of them
// offers. Uniform, so the page reads as one column of controls.
constexpr float kValueWidth = 200.0f;

// One Options row: its label, then its values in a dropdown. Whether the
// config model drives the row or the wizard holds the value itself is the
// caller's business, so both line up.
void OptionRow(const char *label, int count, int selected,
               const std::function<std::string(int)> &text,
               const std::function<bool(int)> &disabled,
               const std::function<void(int)> &pick) {
  if (count <= 0)
    return;
  // Rows share value names ("Auto" is both a resolution and an aspect ratio),
  // so the row's own label is what keeps their widgets distinct.
  ImGui::PushID(label);
  ImGui::TableNextRow();
  ImGui::TableSetColumnIndex(0);
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted(label);
  ImGui::TableSetColumnIndex(1);

  const std::string current =
      selected >= 0 && selected < count ? text(selected) : std::string();
  ImGui::SetNextItemWidth(kValueWidth);
  if (ImGui::BeginCombo("##value", current.c_str())) {
    for (int i = 0; i < count; ++i) {
      ImGui::PushID(i);
      ImGui::BeginDisabled(disabled && disabled(i));
      if (ImGui::Selectable(text(i).c_str(), i == selected))
        pick(i);
      ImGui::EndDisabled();
      if (i == selected)
        ImGui::SetItemDefaultFocus();
      ImGui::PopID();
    }
    ImGui::EndCombo();
  }
  ImGui::PopID();
}
} // namespace

void InstallerWizard::DrawOptions() {
  DrawTitle(I18N::Get().Text("installer.title.options").c_str());
  ImGui::Spacing();

  SectionHeader(I18N::Get().Text("installer.section.display").c_str());
  if (BeginRows("##display_rows")) {
    DrawSettingRow(engine::SettingsPage::Video,
                   "settings.display.display_mode.label");
    DrawSettingRow(engine::SettingsPage::Video,
                   "settings.display.resolution.label");
    DrawSettingRow(engine::SettingsPage::Video,
                   "settings.display.window_size.label");
    DrawSettingRow(engine::SettingsPage::Video,
                   "settings.display.aspect_ratio.label");
    ImGui::EndTable();
  }

  ImGui::Dummy(ImVec2(0, 6));
  SectionHeader(I18N::Get().Text("installer.section.graphics").c_str());
  if (BeginRows("##graphics_rows")) {
    DrawSettingRow(engine::SettingsPage::Video,
                   "settings.graphics.quality_preset.label");
    DrawSettingRow(engine::SettingsPage::Video,
                   "settings.graphics.msaa.label");
    DrawSettingRow(engine::SettingsPage::Video,
                   "settings.graphics.supersampling.label");
    ImGui::EndTable();
  }

  ImGui::Dummy(ImVec2(0, 6));
  DrawPreferences();
  DrawFooter();
}

void InstallerWizard::DrawSettingRow(engine::SettingsPage page,
                                     const char *label) {
  engine::SettingsModel &model = engine::SettingsModel::Get();
  const int row = model.FindRow(page, label);
  if (row < 0)
    return;
  OptionRow(
      model.Label(page, row).c_str(), model.OptionCount(page, row),
      model.SelectedOption(page, row),
      [&model, page, row](int i) { return model.OptionText(page, row, i); },
      [&model, page, row](int i) {
        return model.OptionDisabled(page, row, i);
      },
      [this, &model, page, row, label](int i) {
        if (!model.SetSelectedOption(page, row, i))
          return;
        (void)model.Apply(page);
        RecordPick(page, label, i);
      });
}

void InstallerWizard::RecordPick(engine::SettingsPage page, const char *label,
                                 int option) {
  // One entry per row, appended where the newest pick is: a preset writes the
  // rows below it, so replaying in the order they were picked is what keeps a
  // later choice from being undone by an earlier one.
  std::erase_if(choices_.settings, [&](const SettingPick &p) {
    return p.page == page && std::strcmp(p.label, label) == 0;
  });
  choices_.settings.push_back({page, label, option});
}

// The URL sits under the checkbox so a person turning this on can see where
// the build is about to call.
void InstallerWizard::DrawPreferences() {
  SectionHeader(I18N::Get().Text("installer.section.preferences").c_str());

  if (ImGui::Checkbox(I18N::Get().Text("installer.update_check").c_str(),
                      &update_check_)) {
    choices_.update_check = update_check_;
    if (auto set = bd::cvars::Get().update_check.Set(rex::SettingLayer::kRuntime,
                                                     update_check_);
        !set)
      REXBD_WARN("update check choice not applied: {}", set.error().message);
  }

  // A build with no endpoint compiled in has nothing to show, and an empty
  // TextDisabled still takes a line and its spacing.
  if (const std::string &url = bd::GetUpdateURL(); !url.empty()) {
    PathLine(url, true);
  }

#if REX_PLATFORM_WIN32
  if (ImGui::Checkbox(I18N::Get().Text("installer.option.shortcut").c_str(),
                      &create_shortcut_))
    choices_.create_shortcut = create_shortcut_;
#endif
  if (repair_) {
    if (ImGui::Checkbox(
            I18N::Get().Text("installer.option.reset_config").c_str(),
            &reset_config_))
      choices_.reset_config = reset_config_;
  }
}

} // namespace bd::installer
