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
#include "platform/platform.h"

namespace bd::engine {

namespace {

using Sync = bd::platform::ContentSync;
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

struct UpdatePrompt::State {
  std::string appVersion;
  u64 appBytes = 0;
  std::chrono::steady_clock::time_point deadline{};
  D2AnimeTask host;
  SysMesNotice notice;
  SysMesConfirm confirm;
};

UpdatePrompt::UpdatePrompt() : state_(std::make_unique<State>()) {}

UpdatePrompt::~UpdatePrompt() = default;

UpdatePrompt &UpdatePrompt::Get() {
  static UpdatePrompt s;
  return s;
}

bool UpdatePrompt::Active() const {
  const Phase phase = phase_.load();
  return phase != Phase::kIdle && phase != Phase::kDone;
}

// Dropped, not killed: the engine frees them with the host task they hang off.
bool UpdatePrompt::Release() {
  state_->notice.Drop();
  state_->confirm.Drop();
  if (state_->host)
    state_->host.Kill();
  state_->host = D2AnimeTask();
  LayoutMount::Remove(kMount);
  phase_.store(Phase::kDone);
  return false;
}

void UpdatePrompt::ShowCheckLine() {
  state_->notice.Show(state_->host, Updates::StatusLine());
}

bool UpdatePrompt::EnterOffers() {
  auto &updates = Updates::Get();
  if (updates.CanApply() && updates.HasNewer()) {
    if (const auto newer = updates.Newer()) {
      state_->appVersion = newer->version;
      state_->appBytes = 0;
      if (const auto manifest = updates.Current())
        if (const auto *artifact = manifest->ArtifactForThisPlatform())
          state_->appBytes = artifact->size;

      REXBD_INFO("update offering v{} at the title", state_->appVersion);
      state_->notice.Kill();
      if (state_->confirm.Create(state_->host,
                          i18n::Fmt("update.prompt.app", state_->appVersion,
                                    i18n::Bytes(state_->appBytes))
                              .c_str(),
                          i18n::Text("update.prompt.app_ask").c_str())) {
        phase_.store(Phase::kAppOffer);
        return true;
      }
      REXBD_WARN("update the offer window would not open, skipping the offer");
    }
  }
  return EnterContentOffer();
}

bool UpdatePrompt::EnterContentOffer() {
  auto &sync = Sync::Get();
  if (sync.State() != Sync::Stage::kPending) {
    REXBD_INFO("update nothing left to offer, letting the engine through");
    return Release();
  }

  REXBD_INFO("update offering {} content pack(s)", sync.PendingCount());
  state_->notice.Kill();
  if (!state_->confirm.Create(state_->host,
                       i18n::Fmt("update.prompt.content", sync.PendingCount(),
                                 i18n::Bytes(sync.PendingBytes()))
                           .c_str(),
                       i18n::Text("update.prompt.content_ask").c_str())) {
    REXBD_WARN("update the offer window would not open, skipping the offer");
    sync.Decline();
    return Release();
  }
  phase_.store(Phase::kContentOffer);
  return true;
}

void UpdatePrompt::Reset() {
  state_->host = D2AnimeTask();
  state_->notice.Drop();
  state_->confirm.Drop();
  // The check runs once per process, so the next launch is not held for it.
  if (phase_.load() != Phase::kIdle)
    phase_.store(Phase::kDone);
}

bool UpdatePrompt::Hold(const Task &parent) {
  auto &updates = Updates::Get();
  auto &sync = Sync::Get();
  const auto now = std::chrono::steady_clock::now();

  switch (phase_.load()) {
  case Phase::kIdle: {
    // The title's own draw syncs the locale at its menu, which is behind this.
    bd::i18n::SyncLocale();
    updates.BeginCheck();
    if (updates.State() == Updates::Stage::kIdle) {
      REXBD_INFO("update no check to run at the title, letting the engine "
              "through (bd_update_check={}, endpoint '{}')",
              bd::cvars::Get().update_check.Get(),
              bd::GetUpdateURL());
      phase_.store(Phase::kDone);
      return false;
    }

    // The provider runs per read and the layout outlives it, so the mount
    // object has nothing to keep.
    LayoutMount(kCsvDir).Add(kCsvName, &s_layout).Publish(kMount);
    const std::string csv = std::string(kCsvDir) + kCsvName;
    state_->host = D2AnimeTask::Load(parent, csv.c_str(), D2AnimeTask::Reveal::Held);
    if (!state_->host) {
      REXBD_WARN("update the prompt's own screen would not load, skipping it");
      return Release();
    }
    REXBD_INFO("update holding the title for the check");
    state_->deadline = now + kLoadTimeout;
    phase_.store(Phase::kLoading);
    return true;
  }

  case Phase::kLoading:
    if (!state_->host)
      return Release();
    if (!state_->host.IsReady()) {
      if (now < state_->deadline)
        return true;
      REXBD_WARN("update the prompt's own screen did not parse, skipping it");
      return Release();
    }
    // Draws nothing itself, but a hidden parent takes its windows with it.
    state_->host.SetVisibleAndPlay(true);
    ShowCheckLine();
    state_->deadline = now + kCheckTimeout;
    phase_.store(Phase::kChecking);
    return true;

  case Phase::kChecking: {
    const bool waiting = updates.State() != Updates::Stage::kDone ||
                         sync.State() == Sync::Stage::kChecking;
    if (!waiting)
      return EnterOffers();
    ShowCheckLine();
    if (now < state_->deadline)
      return true;
    REXBD_WARN("update the startup check did not answer in time, carrying on");
    return Release();
  }

  case Phase::kAppOffer:
    if (!state_->confirm.Poll())
      return true;
    if (!state_->confirm.Confirmed()) {
      state_->confirm.Kill();
      return EnterContentOffer();
    }
    state_->confirm.Kill();
    updates.BeginApply();
    phase_.store(Phase::kAppWorking);
    return true;

  case Phase::kAppWorking: {
    if (updates.ApplyState() != Updates::ApplyStage::kDone) {
      const u64 total = updates.ApplyBytesTotal();
      const u64 done = updates.ApplyBytesDone();
      const u64 percent = total == 0 ? 0 : done * 100 / total;
      state_->notice.Show(state_->host, i18n::Fmt("update.prompt.downloading", state_->appVersion,
                                    percent));
      return true;
    }
    if (updates.Applied() == Updates::ApplyResult::kStaged) {
      state_->notice.Show(state_->host, i18n::Text("update.prompt.staged"));
      phase_.store(Phase::kAppStaged);
      // The swap runs at startup, so the restart is what applies it.
      bd::platform::WarmReboot::Get().Request();
      return true;
    }
    const auto lines = AnimeData::WrapText(
        i18n::Text(Updates::ErrorKey(updates.Applied())),
        SysMesVars::kNoticeFontW, SysMesVars::kNoticeTextW, 2);
    state_->notice.Show(state_->host, lines.empty() ? std::string() : lines[0],
                 lines.size() > 1 ? lines[1] : std::string());
    state_->deadline = now + kErrorHold;
    phase_.store(Phase::kAppFailed);
    return true;
  }

  case Phase::kAppFailed:
    if (now < state_->deadline && !CheckAction(Action::Confirm) &&
        !CheckAction(Action::Cancel))
      return true;
    state_->notice.Kill();
    return EnterContentOffer();

  case Phase::kAppStaged:
    return true;

  case Phase::kContentOffer:
    if (!state_->confirm.Poll())
      return true;
    if (!state_->confirm.Confirmed()) {
      state_->confirm.Kill();
      sync.Decline();
      return Release();
    }
    state_->confirm.Kill();
    sync.BeginFetch();
    phase_.store(Phase::kContentWorking);
    return true;

  case Phase::kContentWorking: {
    if (sync.State() == Sync::Stage::kDone)
      return Release();
    state_->notice.Show(state_->host, Updates::StatusLine());
    return true;
  }

  case Phase::kDone:
    return false;
  }
  return false;
}

} // namespace bd::engine
