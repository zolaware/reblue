/**
 * @file    installer/installer_wizard_progress.cpp
 * @brief   The wizard's Installing, RebuildingIndex and Done pages.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "installer/installer_wizard.h"

#include <imgui.h>
#include <rex/module.h>
#include <rex/ui/style.h>

#include "core/i18n.h"

namespace bd::installer {
namespace {
void DrawSpinner() {
  constexpr float kRadius = 9.0f;
  const ImVec2 pos = ImGui::GetCursorScreenPos();
  const ImVec2 center(pos.x + kRadius, pos.y + kRadius);
  const float t = static_cast<float>(ImGui::GetTime());
  auto *draw_list = ImGui::GetWindowDrawList();
  draw_list->PathArcTo(center, kRadius, t * 6.0f, t * 6.0f + 4.0f, 20);
  const rex::ui::Style &style = REX_INTERFACE(rex::ui::IUISystem)->GetStyle();
  draw_list->PathStroke(rex::ui::ToImU32(style.palette.highlight), 0, 3.0f);
  ImGui::Dummy(ImVec2(kRadius * 2.0f, kRadius * 2.0f));
}
} // namespace

void InstallerWizard::DrawInstalling() {
  DrawTitle(i18n::Text(repair_ ? "installer.progress.repairing"
                               : "installer.progress.installing")
                .c_str());
  ImGui::Spacing();

  size_t total_bytes = progress_.bytes_total.load();
  size_t done_bytes = progress_.bytes_done.load();
  float fraction = total_bytes == 0 ? 0.0f
                                    : static_cast<float>(done_bytes) /
                                          static_cast<float>(total_bytes);
  ImGui::ProgressBar(fraction, ImVec2(-FLT_MIN, 0), nullptr);

  ImGui::Text("%s / %s", i18n::Bytes(done_bytes).c_str(),
              i18n::Bytes(total_bytes).c_str());

  auto current = progress_.GetCurrentFile();
  if (!current.empty())
    ImGui::Text("%s", i18n::Fmt("installer.progress.current", current).c_str());

  ImGui::Spacing();
  const rex::ui::Style &style = REX_INTERFACE(rex::ui::IUISystem)->GetStyle();
  if (ImGui::Button(i18n::Text("installer.button.cancel").c_str(),
                    ImVec2(style.metrics.button_width, 0))) {
    progress_.canceled.store(true);
  }

  if (progress_.complete.load()) {
    if (install_thread_.joinable())
      install_thread_.join();
    if (progress_.canceled.load()) {
      install_status_ = i18n::Text("installer.canceled_notice");
      // Back to the page the Install button is on, not to the first one.
      page_ = Page::Options;
    } else if (progress_.failed.load()) {
      done_success_ = false;
      done_message_ = i18n::Fmt("installer.done.failed", progress_.GetError());
      page_ = Page::Done;
    } else {
      done_success_ = true;
      done_message_ = i18n::Text(repair_ ? "installer.done.repair_complete"
                                         : "installer.done.complete");
      page_ = Page::Done;
    }
  }
}

void InstallerWizard::DrawRebuildingIndex() {
  DrawTitle(i18n::Text("installer.progress.rebuilding_index").c_str());
  ImGui::Spacing();
  DrawSpinner();

  if (index_rebuild_done_.load()) {
    if (index_rebuild_thread_.joinable())
      index_rebuild_thread_.join();
    Finish(true);
  }
}

void InstallerWizard::DrawDone() {
  DrawTitle(i18n::Text(done_success_ ? "installer.done.title"
                                     : "installer.done.stopped")
                .c_str());
  ImGui::Spacing();
  ImGui::TextWrapped("%s", done_message_.c_str());
  ImGui::Spacing();
  const rex::ui::Style &style = REX_INTERFACE(rex::ui::IUISystem)->GetStyle();
  if (done_success_) {
    if (ImGui::Button(i18n::Text("installer.button.continue").c_str(),
                      ImVec2(style.metrics.button_width, 0)))
      Finish(true);
  } else {
    if (ImGui::Button(i18n::Text("installer.button.quit").c_str(),
                      ImVec2(style.metrics.button_width, 0)))
      Finish(false);
  }
}

} // namespace bd::installer
