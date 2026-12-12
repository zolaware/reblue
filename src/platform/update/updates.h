/**
 * @file    platform/update/updates.h
 * @brief   Startup check for a newer re:Blue release.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <atomic>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <rex/settings_registry.h>
#include <rex/types.h>
#include <rex/utility.h>

#include "platform/update/http.h"
#include "platform/update/manifest.h"

namespace bd::platform {

struct Release {
  std::string version; // the app version the manifest names
  std::string url;     // its notes_url
};

// Fetches the channel's manifest and compares the app version it names against
// this build. Runs on its own thread: nothing on the boot path waits on it, and
// a channel change runs it again.
class Updates : public rex::NonCopyable {
public:
  static Updates &Get();

  enum class Stage {
    kIdle,     // disabled, or no endpoint to ask
    kChecking, // waiting on the manifest
    kDone,     // answered, whatever the answer was
  };

  enum class ApplyStage {
    kIdle,    // nothing asked for
    kWorking, // downloading, verifying, preparing
    kDone,    // finished, with Applied naming the outcome
  };

  enum class ApplyResult {
    kStaged,         // verified and ready, takes effect after restart
    kNoUpdate,       // no manifest yet, or it names no build for this platform
    kDownloadFailed, // network/HTTP failure
    kHashMismatch,   // downloaded bytes do not match the manifest's sha256
    kUnpackFailed,   // corrupt archive or wrong contents
    kInstallFailed,  // payload is invalid or could not replace the application
  };

  // Runs on the check thread with the content url each manifest names,
  // before State turns kDone.
  using ContentCheck = rex::MoveOnlyFunction<void(const std::string &)>;

  // Arms the channel watch and fixes where an accepted update is applied and
  // where its download goes. The first check is the title prompt's
  // BeginCheck.
  void Init(std::filesystem::path install_root,
            std::filesystem::path cache_root, ContentCheck content_check);

  // Fetches the one document this build asks for and hands the content url it
  // names to the content check. State stays kIdle when there is nothing to
  // ask.
  void BeginCheck();

  // Which check produced the current answer, so a caller that acted on one
  // answer can tell a later answer from the same one read twice.
  u32 Generation() const;

  Stage State() const;

  // Calls 'fn' after each change of State and of the answer, on the thread
  // that made the change. One watch at a time, and the guard removes it.
  [[nodiscard]] rex::ScopeGuard OnChange(rex::MoveOnlyFunction<void()> fn);

  // Set once the check finds a release newer than this build.
  std::optional<Release> Newer() const;

  // The same answer without taking the lock, for callers polling per frame.
  bool HasNewer() const;

  // Whether this platform can install what the apply downloads, and whether
  // the place it would write is writable. False means the check still runs
  // and still logs, but nothing offers the user an update it would then fail
  // to apply.
  bool CanApply() const;

  // The manifest the last successful check read, whatever it said about
  // versions.
  std::optional<AppManifest> Current() const;

  // Downloads the build this platform's manifest entry names and verifies it,
  // on its own thread. Windows and macOS unpack it to <install>/.update for
  // InstallStaged to put in place on the next launch. Linux renames the
  // downloaded AppImage over the running one, so the restart alone applies it.
  // The progress and the outcome are read back below rather than handed to a
  // callback, so nothing that raised this has to outlive it.
  void BeginApply();

  // Refuses new work and joins both threads. A running download ends through
  // HTTP::Shutdown, so call that first.
  void Shutdown();

  ApplyStage ApplyState() const;

  static const char *ErrorKey(ApplyResult result);

  // Set once ApplyState reaches kDone.
  ApplyResult Applied() const;

  // Bytes transferred and the total the server named, 0 when it named none.
  u64 ApplyBytesDone() const;
  u64 ApplyBytesTotal() const;

  // Installs a staged update over the install root, then clears the staging
  // tree. True if files were replaced, meaning this process is now stale and
  // must restart into what it just wrote. Call before anything opens the files
  // under the install root. Either every file swaps or none does.
  static bool InstallStaged(const std::filesystem::path &install_root);

  // Removes predecessors retained during the previous successful install, and
  // retries on a later launch whatever is still locked.
  static void ClearReplaced(const std::filesystem::path &install_root);

private:
  Updates() = default;

  void Check(const std::string &url);
  ApplyResult Apply();
  void SetStage(Stage stage);

  mutable std::mutex mutex_;
  std::optional<Release> newer_;
  std::optional<AppManifest> manifest_;
  std::atomic<bool> started_{false};
  rex::ScopeGuard channelWatch_;
  std::atomic<bool> checking_{false};
  std::atomic<Stage> stage_{Stage::kIdle};
  std::atomic<bool> has_newer_{false};
  std::atomic<u32> generation_{0};
  std::mutex watch_mutex_;
  rex::MoveOnlyFunction<void()> watch_;
  std::filesystem::path install_root_;
  std::filesystem::path cache_root_;
  ContentCheck content_check_;
  bool can_apply_ = false;

  std::atomic<bool> apply_started_{false};
  std::atomic<ApplyStage> apply_stage_{ApplyStage::kIdle};
  std::atomic<ApplyResult> apply_result_{ApplyResult::kNoUpdate};
  std::atomic<u64> apply_done_{0};
  std::atomic<u64> apply_total_{0};

  std::mutex thread_mutex_;
  std::jthread check_thread_;
  std::jthread apply_thread_;
};

} // namespace bd::platform
