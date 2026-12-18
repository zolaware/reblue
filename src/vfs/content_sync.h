/**
 * @file    vfs/content_sync.h
 * @brief   Fetches the content packs the content manifest names, and mounts
 *          them.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <atomic>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <rex/types.h>
#include <rex/utility.h>

#include "platform/platform.h"

namespace bd::vfs {

// Reads the content manifest, reconciles the pack list against what the
// catalog has, and holds the difference until something answers for it. The
// fetch and the remount follow. Runs on its own thread: a pack arriving
// mid-session takes effect without a restart, since the mount registry is
// swapped under its own lock.
//
// Nothing here is tied to a release. The app manifest says where the content
// manifest lives, and that document is published on its own schedule.
class ContentSync : public rex::NonCopyable {
public:
  static ContentSync &Get();

  enum class Stage {
    kIdle,     // disabled, or no endpoint to ask
    kChecking, // waiting on the manifest
    kPending,  // it names packs this install lacks, waiting on an answer
    kFetching, // downloading, with Current naming the pack
    kDone,     // everything is installed, or the offer was declined
  };

  // One reconciliation for the life of the process. Returns immediately, and
  // stops at kPending rather than fetching: the title's update prompt offers
  // the download. Call once the VFS is up, since the catalog it reconciles
  // against is the VFS's.
  void Start(const std::string &url);

  Stage State() const;

  // What the update check or the content sync is doing, empty when neither is
  // working.
  std::string StatusLine() const;

  // Calls 'fn' after each change of State, on the thread that made the change.
  // One watch at a time, and the guard removes it.
  [[nodiscard]] rex::ScopeGuard OnChange(rex::MoveOnlyFunction<void()> fn);

  // What the check found and nothing has answered for yet.
  size_t PendingCount() const;
  u64 PendingBytes() const;
  // True when the check found a newer version of this pack, or the pack
  // itself, and nothing has answered for it yet.
  bool IsPending(std::string_view id) const;

  void BeginFetch();

  // The next launch offers it again.
  void Decline();

  // Refuses new work and joins both threads. A running download ends through
  // HTTP::Shutdown, so call that first.
  void Shutdown();

  // The pack being fetched, and how far through the fetch list this is. Done
  // counts the packs already attempted, so it never reaches Total while a pack
  // is still on screen.
  std::string Current() const;
  size_t Done() const;
  size_t Total() const;

private:
  ContentSync() = default;

  void Check(const std::string &url);
  void Fetch();
  void SetStage(Stage stage);

  mutable std::mutex mutex_;
  std::string current_;
  std::vector<platform::ContentEntry> pending_;
  std::atomic<Stage> stage_{Stage::kIdle};
  std::mutex watch_mutex_;
  rex::MoveOnlyFunction<void()> watch_;
  std::atomic<size_t> done_{0};
  std::atomic<size_t> total_{0};
  std::atomic<u64> pending_bytes_{0};
  std::atomic<bool> started_{false};
  std::atomic<bool> fetching_{false};

  std::mutex thread_mutex_;
  std::jthread check_thread_;
  std::jthread fetch_thread_;
};

} // namespace bd::vfs
