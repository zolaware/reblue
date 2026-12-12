/**
 * @file    engine/menus/update_prompt.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "core/cvar_table.h"
#include "engine/menus/update_prompt.h"

#include <chrono>
#include <string>

#include "core/i18n.h"
#include "core/logging.h"
#include "core/settings.h"
#include "engine/d2anime/d2anime.h"
#include "engine/text/game_text.h"
#include "platform/platform.h"
#include "vfs/vfs.h"

namespace bd::engine {

namespace {

using Sync = bd::vfs::ContentSync;
using Updates = bd::platform::Updates;

// Nothing that hangs may hold the boot: past these the title carries on.
constexpr auto kCheckTimeout = std::chrono::seconds(25);
constexpr auto kLoadTimeout = std::chrono::seconds(3);
// The notice window takes no input, so an error stands for this long instead.
constexpr auto kErrorHold = std::chrono::seconds(8);

constexpr const char *kMount = "ui:update-prompt";
constexpr const char *kCsvDir = "d2anime\\reblue\\";
constexpr const char *kCsvName = "l_update.csv";

// The windows read their text and their look out of their parent's var bag,
// so this screen is nothing but the block declaring it.
class PromptLayout final : public AnimeLayout {
public:
  void build(CsvBuilder &b) override { sysmes.Emit(b); }

private:
  SysMesVars sysmes;
};

PromptLayout s_layout;

} // namespace

UpdatePrompt::UpdatePrompt() = default;

UpdatePrompt::~UpdatePrompt() = default;

UpdatePrompt &UpdatePrompt::Get() {
  static UpdatePrompt s;
  return s;
}

bool UpdatePrompt::Active() const {
  const Phase phase = Current();
  return phase != Phase::kIdle && phase != Phase::kDone;
}

void UpdatePrompt::Release() {
  Close();
  LayoutMount::Remove(kMount);
  SetState(Phase::kDone);
}

void UpdatePrompt::ShowCheckLine() {
  NoticePopup().Show(Layout(0), Sync::Get().StatusLine());
}

void UpdatePrompt::EnterOffers() {
  auto &updates = Updates::Get();
  if (updates.CanApply() && updates.HasNewer()) {
    if (const auto newer = updates.Newer()) {
      appVersion_ = newer->version;
      appBytes_ = 0;
      if (const auto manifest = updates.Current())
        if (const auto *artifact = manifest->ArtifactForThisPlatform())
          appBytes_ = artifact->size;

      REXBD_INFO("update offering v{} at the title", appVersion_);
      NoticePopup().Kill();
      if (ConfirmPopup().Create(
              Layout(0),
              I18N::Get()
                  .Fmt("update.prompt.app", appVersion_, I18N::Bytes(appBytes_))
                  .c_str(),
              I18N::Get().Text("update.prompt.app_ask").c_str())) {
        SetState(Phase::kAppOffer);
        return;
      }
      REXBD_WARN("update the offer window would not open, skipping the offer");
    }
  }
  EnterContentOffer();
}

void UpdatePrompt::EnterContentOffer() {
  auto &sync = Sync::Get();
  if (sync.State() != Sync::Stage::kPending) {
    REXBD_INFO("update nothing left to offer, letting the engine through");
    Release();
    return;
  }

  REXBD_INFO("update offering {} content pack(s)", sync.PendingCount());
  NoticePopup().Kill();
  if (!ConfirmPopup().Create(
          Layout(0),
          I18N::Get()
              .Fmt("update.prompt.content", sync.PendingCount(),
                   I18N::Bytes(sync.PendingBytes()))
              .c_str(),
          I18N::Get().Text("update.prompt.content_ask").c_str())) {
    REXBD_WARN("update the offer window would not open, skipping the offer");
    sync.Decline();
    Release();
    return;
  }
  SetState(Phase::kContentOffer);
}

void UpdatePrompt::Reset() {
  const Phase phase = Current();
  HostMainTask::Reset();
  // The check runs once per process, so the next launch is not held for it.
  if (phase != Phase::kIdle)
    SetState(Phase::kDone);
}

void UpdatePrompt::Open(const Task &parent) {
  auto &updates = Updates::Get();
  // The title's own draw syncs the locale at its menu, which is behind this.
  GameText::Get().SyncLocale();
  updates.BeginCheck();
  if (updates.State() == Updates::Stage::kIdle) {
    REXBD_INFO("update no check to run at the title, letting the engine "
               "through (bd_update_check={}, endpoint '{}')",
               bd::cvars::Get().update_check.Get(), bd::GetUpdateURL());
    SetState(Phase::kDone);
    return;
  }

  // The provider runs per read and the layout outlives it, so the mount
  // object has nothing to keep.
  LayoutMount(kCsvDir).Add(kCsvName, &s_layout).Publish(kMount);
  const std::string csv = std::string(kCsvDir) + kCsvName;
  if (!Load(parent, {csv.c_str()}, {}, kNoFrameLimit, kLoadTimeout)) {
    REXBD_WARN("update the prompt's own screen would not load, skipping it");
    Release();
    return;
  }
  REXBD_INFO("update holding the title for the check");
  SetState(Phase::kLoading);
}

bool UpdatePrompt::Hold(const Task &parent) {
  switch (Current()) {
  case Phase::kIdle:
    Open(parent);
    break;
  case Phase::kDone:
    return false;
  default:
    HostMainTask::Update();
    break;
  }
  return Current() != Phase::kDone;
}

void UpdatePrompt::Step() {
  auto &updates = Updates::Get();
  auto &sync = Sync::Get();
  const auto now = std::chrono::steady_clock::now();

  switch (Current()) {
  case Phase::kIdle:
  case Phase::kDone:
  case Phase::kAppStaged:
    return;

  case Phase::kLoading:
    switch (Init()) {
    case InitStatus::Waiting:
      return;
    case InitStatus::Failed:
      REXBD_WARN("update the prompt's own screen did not parse, skipping it");
      Release();
      return;
    case InitStatus::Ready:
      break;
    }
    // Draws nothing itself, but a hidden parent takes its windows with it.
    Reveal();
    ShowCheckLine();
    deadline_ = now + kCheckTimeout;
    SetState(Phase::kChecking);
    return;

  case Phase::kChecking: {
    const bool waiting = updates.State() != Updates::Stage::kDone ||
                         sync.State() == Sync::Stage::kChecking;
    if (!waiting) {
      EnterOffers();
      return;
    }
    ShowCheckLine();
    if (now < deadline_)
      return;
    REXBD_WARN("update the startup check did not answer in time, carrying on");
    Release();
    return;
  }

  case Phase::kAppOffer:
    if (!ConfirmPopup().Poll())
      return;
    if (!ConfirmPopup().Confirmed()) {
      ConfirmPopup().Kill();
      EnterContentOffer();
      return;
    }
    ConfirmPopup().Kill();
    updates.BeginApply();
    SetState(Phase::kAppWorking);
    return;

  case Phase::kAppWorking: {
    if (updates.ApplyState() != Updates::ApplyStage::kDone) {
      const u64 total = updates.ApplyBytesTotal();
      const u64 done = updates.ApplyBytesDone();
      const u64 percent = total == 0 ? 0 : done * 100 / total;
      NoticePopup().Show(Layout(0), I18N::Get().Fmt("update.prompt.downloading",
                                                    appVersion_, percent));
      return;
    }
    if (updates.Applied() == Updates::ApplyResult::kStaged) {
      NoticePopup().Show(Layout(0), I18N::Get().Text("update.prompt.staged"));
      SetState(Phase::kAppStaged);
      // The swap runs at startup, so the restart is what applies it.
      bd::platform::WarmReboot::Get().Request();
      return;
    }
    const auto lines = AnimeData::WrapText(
        I18N::Get().Text(Updates::ErrorKey(updates.Applied())),
        SysMesVars::kNoticeFontW, SysMesVars::kNoticeTextW, 2);
    NoticePopup().Show(Layout(0), lines.empty() ? std::string() : lines[0],
                       lines.size() > 1 ? lines[1] : std::string());
    deadline_ = now + kErrorHold;
    SetState(Phase::kAppFailed);
    return;
  }

  case Phase::kAppFailed:
    if (now < deadline_ && !CheckAction(Action::Confirm) &&
        !CheckAction(Action::Cancel))
      return;
    NoticePopup().Kill();
    EnterContentOffer();
    return;

  case Phase::kContentOffer:
    if (!ConfirmPopup().Poll())
      return;
    if (!ConfirmPopup().Confirmed()) {
      ConfirmPopup().Kill();
      sync.Decline();
      Release();
      return;
    }
    ConfirmPopup().Kill();
    sync.BeginFetch();
    SetState(Phase::kContentWorking);
    return;

  case Phase::kContentWorking:
    if (sync.State() == Sync::Stage::kDone) {
      Release();
      return;
    }
    NoticePopup().Show(Layout(0), Sync::Get().StatusLine());
    return;
  }
}

} // namespace bd::engine
