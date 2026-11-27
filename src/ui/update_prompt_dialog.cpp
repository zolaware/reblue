/**
 * @file    ui/update_prompt_dialog.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "ui/update_prompt_dialog.h"

#include <cfloat>

#include <imgui.h>

#include "core/i18n.h"
#include <rex/ui/style.h>
#include "ui/theme.h"
#include "platform/platform.h"

namespace bd::ui {

namespace {

using Updates = bd::platform::Updates;

const char *ErrorKey(Updates::ApplyResult result) {
  switch (result) {
  case Updates::ApplyResult::kDownloadFailed:
    return "update.error.download_failed";
  case Updates::ApplyResult::kHashMismatch:
    return "update.error.hash_mismatch";
  default:
    return "update.error.apply_failed";
  }
}

} // namespace

UpdatePromptDialog::UpdatePromptDialog(UpdatePromptContext ctx)
    : ctx_(std::move(ctx)) {}

bool UpdatePromptDialog::Draw(ImGuiIO &) {
  const ImGuiViewport *vp = ImGui::GetMainViewport();
  ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Always,
                          ImVec2(0.5f, 0.5f));
  // Auto height, pinned width: the download view is taller than the offer, and
  // a height fixed on the first frame gets a scrollbar instead of growing.
  ImGui::SetNextWindowSizeConstraints(ImVec2(520, 0), ImVec2(520, FLT_MAX));
  if (!ImGui::Begin(i18n::Text("update.title").c_str(), nullptr,
                    ImGuiWindowFlags_NoCollapse |
                        ImGuiWindowFlags_AlwaysAutoResize)) {
    ImGui::End();
    return true;
  }
  ImGui::SetWindowFontScale(1.35f);

  auto &updates = Updates::Get();
  const auto stage =
      accepted_ ? updates.ApplyState() : Updates::ApplyStage::kIdle;

  if (stage == Updates::ApplyStage::kWorking) {
    ImGui::TextUnformatted(i18n::Text("update.downloading").c_str());
    ImGui::Spacing();
    const u64 total = updates.ApplyBytesTotal();
    const u64 done = updates.ApplyBytesDone();
    const float fraction =
        total == 0 ? 0.0f
                   : static_cast<float>(done) / static_cast<float>(total);
    ImGui::ProgressBar(fraction, ImVec2(-FLT_MIN, 0), nullptr);
    ImGui::Text("%s / %s", i18n::Bytes(done).c_str(),
                i18n::Bytes(total).c_str());
    ImGui::End();
    return true;
  }

  if (stage == Updates::ApplyStage::kDone) {
    const auto result = updates.Applied();
    if (result == Updates::ApplyResult::kStaged) {
      ImGui::TextWrapped("%s",
                         i18n::Fmt("update.staged", ctx_.version).c_str());
      ImGui::End();
      // The swap runs at startup, so the restart is what applies it.
      if (!reboot_requested_) {
        reboot_requested_ = true;
        bd::platform::RequestWarmReboot();
      }
      return true;
    }
    ImGui::PushStyleColor(ImGuiCol_Text, rex::ui::ToImVec4(Theme::kError));
    ImGui::TextWrapped("%s", i18n::Text(ErrorKey(result)).c_str());
    ImGui::PopStyleColor();
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();
    if (ImGui::Button(i18n::Text("update.close").c_str(),
                      ImVec2(bd::platform::UI()->GetStyle().metrics.button_width,
                             0))) {
      ImGui::End();
      return false;
    }
    ImGui::End();
    return true;
  }

  ImGui::TextWrapped(
      "%s",
      i18n::Fmt("update.body", ctx_.version, i18n::Bytes(ctx_.size)).c_str());
  ImGui::Spacing();
  ImGui::Separator();
  ImGui::Spacing();
  if (ImGui::Button(i18n::Text("update.accept").c_str(), ImVec2(140, 0))) {
    accepted_ = true;
    updates.BeginApply();
  }
  ImGui::SameLine();
  if (ImGui::Button(i18n::Text("update.decline").c_str(), ImVec2(140, 0))) {
    ImGui::End();
    return false;
  }
  ImGui::End();
  return true;
}

} // namespace bd::ui
