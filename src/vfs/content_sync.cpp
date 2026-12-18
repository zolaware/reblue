/**
 * @file    vfs/content_sync.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "vfs/content_sync.h"

#include <algorithm>
#include <filesystem>
#include <string_view>
#include <thread>
#include <vector>

#include <rex/platform/thread.h>

#include "core/build_info.h"
#include "core/i18n.h"
#include "core/logging.h"
#include "platform/platform.h"
#include "vfs/vfs.h"

namespace bd::vfs {

using platform::ContentEntry;
using platform::ContentManifest;
using platform::Package;
using platform::Version;

namespace {

// A pack id names a directory, so it may not reach outside the one it is
// given. Anything else is a malformed manifest, not a pack.
bool IsUsableId(std::string_view id) {
  if (id.empty() || id.size() > 64)
    return false;
  for (char c : id) {
    const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                    (c >= '0' && c <= '9') || c == '-' || c == '_';
    if (!ok)
      return false;
  }
  return true;
}

} // namespace

ContentSync &ContentSync::Get() {
  static ContentSync s;
  return s;
}

ContentSync::Stage ContentSync::State() const { return stage_.load(); }

std::string ContentSync::StatusLine() const {
  using platform::Updates;
  if (Updates::Get().State() == Updates::Stage::kChecking)
    return I18N::Get().Text("update.status.checking");

  switch (State()) {
  case Stage::kChecking:
    return I18N::Get().Text("update.status.content");
  case Stage::kFetching: {
    const size_t total = Total();
    const size_t done = Done();
    return I18N::Get().Fmt("update.status.downloading", Current(),
                           done < total ? done + 1 : total, total);
  }
  default:
    return {};
  }
}

rex::ScopeGuard ContentSync::OnChange(rex::MoveOnlyFunction<void()> fn) {
  {
    std::lock_guard lock(watch_mutex_);
    watch_ = std::move(fn);
  }
  return rex::ScopeGuard([this] {
    std::lock_guard lock(watch_mutex_);
    watch_ = nullptr;
  });
}

void ContentSync::SetStage(Stage stage) {
  stage_.store(stage);
  std::lock_guard lock(watch_mutex_);
  if (watch_)
    watch_();
}

std::string ContentSync::Current() const {
  std::lock_guard lock(mutex_);
  return current_;
}

size_t ContentSync::Done() const { return done_.load(); }
size_t ContentSync::Total() const { return total_.load(); }

size_t ContentSync::PendingCount() const {
  std::lock_guard lock(mutex_);
  return pending_.size();
}

u64 ContentSync::PendingBytes() const { return pending_bytes_.load(); }

bool ContentSync::IsPending(std::string_view id) const {
  std::lock_guard lock(mutex_);
  return std::any_of(pending_.begin(), pending_.end(),
                     [&](const ContentEntry &entry) { return entry.id == id; });
}

void ContentSync::Start(const std::string &url) {
  if (url.empty())
    return;
  if (started_.exchange(true))
    return;

  // Stamped before the thread: what waits on the app check reads this the
  // instant that turns, and kIdle there would pass for serving no content.
  SetStage(Stage::kChecking);

  std::lock_guard lock(thread_mutex_);
  check_thread_ =
      rex::platform::Spawn("content check", [this, url](std::stop_token) { Check(url); });
}

void ContentSync::BeginFetch() {
  if (fetching_.exchange(true))
    return;
  SetStage(Stage::kFetching);
  std::lock_guard lock(thread_mutex_);
  fetch_thread_ = rex::platform::Spawn("content fetch", [this](std::stop_token) { Fetch(); });
}

void ContentSync::Shutdown() {
  started_.store(true);
  fetching_.store(true);
  std::jthread check;
  std::jthread fetch;
  {
    std::lock_guard lock(thread_mutex_);
    check = std::move(check_thread_);
    fetch = std::move(fetch_thread_);
  }
  if (check.joinable())
    check.join();
  if (fetch.joinable())
    fetch.join();
}

void ContentSync::Decline() {
  {
    std::lock_guard lock(mutex_);
    pending_.clear();
  }
  pending_bytes_.store(0);
  total_.store(0);
  SetStage(Stage::kDone);
}

void ContentSync::Check(const std::string &url) {
  std::string error;
  auto manifest = ContentManifest::Fetch(url, error);
  if (!manifest) {
    REXBD_WARN("content manifest fetch from {} failed: {}", url, error);
    SetStage(Stage::kDone);
    return;
  }
  REXBD_INFO("content manifest names {} pack(s)", manifest->packs.size());

  auto &catalog = VFS::Get().Content();

  std::vector<ContentEntry> wanted;
  u64 bytes = 0;
  for (const auto &entry : manifest->packs) {
    if (!IsUsableId(entry.id)) {
      REXBD_WARN("content manifest names an unusable pack id, skipping it");
      continue;
    }
    if (!entry.min_app.empty() &&
        Version::Compare(entry.min_app, REBLUE_VERSION_STRING) > 0) {
      REXBD_INFO("content '{}' needs v{}, skipping", entry.id, entry.min_app);
      continue;
    }
    if (catalog.InstalledVersion(entry.id) >= entry.version)
      continue;
    bytes += entry.artifact.size;
    wanted.push_back(entry);
  }

  if (wanted.empty()) {
    REXBD_INFO("content every pack the manifest names is installed");
    SetStage(Stage::kDone);
    return;
  }

  REXBD_INFO("content {} pack(s) on offer", wanted.size());
  {
    std::lock_guard lock(mutex_);
    pending_ = std::move(wanted);
    total_.store(pending_.size());
  }
  pending_bytes_.store(bytes);
  SetStage(Stage::kPending);
}

void ContentSync::Fetch() {
  std::vector<ContentEntry> wanted;
  {
    std::lock_guard lock(mutex_);
    wanted = std::move(pending_);
    pending_.clear();
  }
  if (wanted.empty()) {
    SetStage(Stage::kDone);
    return;
  }

  auto &catalog = VFS::Get().Content();
  REXBD_INFO("content fetching {} pack(s)", wanted.size());

  std::vector<std::string> fetched;
  for (size_t i = 0; i < wanted.size(); ++i) {
    const ContentEntry &entry = wanted[i];
    done_.store(i);
    {
      std::lock_guard lock(mutex_);
      current_ = entry.id;
    }

    const auto zip = catalog.DownloadPathFor(entry.id, entry.version);
    const auto staged = catalog.StagingDirFor(entry.id);
    if (Package::Fetch(entry.artifact.url, entry.artifact.sha256, zip, staged,
                       nullptr) != Package::Result::kOk)
      continue;

    std::error_code ec;
    if (!catalog.Stamp(entry.id, entry.version)) {
      REXBD_ERROR("content could not stamp '{}' with its version", entry.id);
      std::filesystem::remove_all(staged, ec);
      continue;
    }
    std::filesystem::remove(zip, ec);
    fetched.push_back(entry.id);
    REXBD_INFO("content fetched '{}' v{}", entry.id, entry.version);
  }

  done_.store(wanted.size());
  {
    std::lock_guard lock(mutex_);
    current_.clear();
  }

  // One commit for the batch: it unmounts, swaps every pack in, then re-scans
  // and re-mounts once.
  if (!fetched.empty())
    catalog.Commit(fetched);
  SetStage(Stage::kDone);
}

} // namespace bd::vfs
