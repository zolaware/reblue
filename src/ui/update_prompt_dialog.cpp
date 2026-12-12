/**
 * @file    ui/update_prompt_dialog.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "ui/update_prompt_dialog.h"

#include <cfloat>
#include <memory>
#include <utility>

#include <imgui.h>

#include "core/i18n.h"
#include <rex/app/app.h>
#include <rex/ui/style.h>
#include <rex/module.h>
#include <rex/ui/ui_system.h>
#include "ui/theme.h"
#include "platform/platform.h"
#include "vfs/vfs.h"

namespace bd::ui {

namespace {

using ContentSync = bd::vfs::ContentSync;
using Updates = bd::platform::Updates;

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
  if (!ImGui::Begin(I18N::Get().Text("update.title").c_str(), nullptr,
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
    ImGui::TextUnformatted(I18N::Get().Text("update.downloading").c_str());
    ImGui::Spacing();
    const u64 total = updates.ApplyBytesTotal();
    const u64 done = updates.ApplyBytesDone();
    const float fraction =
        total == 0 ? 0.0f
                   : static_cast<float>(done) / static_cast<float>(total);
    ImGui::ProgressBar(fraction, ImVec2(-FLT_MIN, 0), nullptr);
    ImGui::Text("%s / %s", I18N::Bytes(done).c_str(),
                I18N::Bytes(total).c_str());
    ImGui::End();
    return true;
  }

  if (stage == Updates::ApplyStage::kDone) {
    const auto result = updates.Applied();
    if (result == Updates::ApplyResult::kStaged) {
      ImGui::TextWrapped(
          "%s", I18N::Get().Fmt("update.staged", ctx_.version).c_str());
      ImGui::End();
      // The swap runs at startup, so the restart is what applies it.
      if (!reboot_requested_) {
        reboot_requested_ = true;
        bd::platform::WarmReboot::Get().Request();
      }
      return true;
    }
    ImGui::PushStyleColor(ImGuiCol_Text, rex::ui::ToImVec4(Theme::kError));
    ImGui::TextWrapped("%s",
                       I18N::Get().Text(Updates::ErrorKey(result)).c_str());
    ImGui::PopStyleColor();
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();
    const float closeWidth = REX_UI()->GetStyle().metrics.button_width;
    if (ImGui::Button(I18N::Get().Text("update.close").c_str(),
                      ImVec2(closeWidth, 0))) {
      ImGui::End();
      return false;
    }
    ImGui::End();
    return true;
  }

  ImGui::TextWrapped(
      "%s", I18N::Get()
                .Fmt("update.body", ctx_.version, I18N::Bytes(ctx_.size))
                .c_str());
  ImGui::Spacing();
  ImGui::Separator();
  ImGui::Spacing();
  if (ImGui::Button(I18N::Get().Text("update.accept").c_str(),
                    ImVec2(140, 0))) {
    accepted_ = true;
    updates.BeginApply();
  }
  ImGui::SameLine();
  if (ImGui::Button(I18N::Get().Text("update.decline").c_str(),
                    ImVec2(140, 0))) {
    ImGui::End();
    return false;
  }
  ImGui::End();
  return true;
}

void UpdateOffer::Init(rex::ui::IUISystem &ui) {
  ui_ = &ui;
  const auto post = [this, &ui] { ui.PostTask([this] { Show(); }); };
  updates_watch_ = Updates::Get().OnChange(post);
  content_watch_ = ContentSync::Get().OnChange(post);
}

void UpdateOffer::Show() {
  if (!ui_ || rex::app::IsShutdownRequested())
    return;
  ShowPrompt();
  ShowStatus();
}

void UpdateOffer::Close() {
  updates_watch_.Reset();
  content_watch_.Reset();
  ui_ = nullptr;
  status_guard_.Reset();
  status_.reset();
}

void UpdateOffer::ShowStatus() {
  const bool finished = UpdateStatusOverlay::Finished();
  if (!status_ && !finished) {
    status_ = std::make_unique<UpdateStatusOverlay>();
    status_guard_ = ui_->AddDialog(*status_);
  } else if (status_ && finished) {
    status_guard_.Reset();
    status_.reset();
  }
}

void UpdateOffer::ShowPrompt() {
  if (!Updates::Get().CanApply())
    return;
  const u32 generation = Updates::Get().Generation();
  if (generation == prompt_generation_)
    return;
  // The title puts this answer to the player in the engine's own windows.
  if (bd::engine::UpdatePrompt::Get().Active()) {
    prompt_generation_ = generation;
    return;
  }
  const auto newer = Updates::Get().Newer();
  if (!newer)
    return;
  prompt_generation_ = generation;

  UpdatePromptContext ctx;
  ctx.version = newer->version;
  if (const auto manifest = Updates::Get().Current()) {
    if (const auto *artifact = manifest->ArtifactForThisPlatform())
      ctx.size = artifact->size;
  }

  // The host owns the prompt and retires it when it closes, which releases its
  // pointer claim.
  ui_->AddDialog(std::make_unique<UpdatePromptDialog>(std::move(ctx)));
}

} // namespace bd::ui
