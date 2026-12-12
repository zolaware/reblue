/**
 * @file    platform/updates.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "platform/updates.h"

#include <algorithm>
#include <span>
#include <string_view>
#include <thread>
#include <vector>

#include <rex/platform/file.h>
#include <rex/platform/process.h>
#include <rex/platform/thread.h>
#include <rex/string/text.h>
#include <rex/types.h>

#include "core/app_root.h"
#include "core/build_info.h"
#include "core/cvar_table.h"
#include "core/i18n.h"
#include "core/logging.h"
#include "core/program_files.h"
#include "core/settings.h"
#include "platform/appimage_update.h"
#include "platform/content_sync.h"
#include "platform/manifest.h"
#include "platform/package.h"

namespace bd::platform {
namespace {

// Staging sits in the install root rather than the cache because the install
// runs before any config is read, and the cache path is a config value.
constexpr const char *kStagingDir = ".update";

// Written last, so an interrupted download can never look installable.
constexpr const char *kReadyMarker = "ready";

#if REX_PLATFORM_MAC
std::filesystem::path RunningBundle() {
  const auto exe = rex::platform::GetExecutablePath();
  // <bundle>.app/Contents/MacOS/reblue
  const auto bundle = exe.parent_path().parent_path().parent_path();
  if (bundle.extension() != ".app")
    return {};
  std::error_code ec;
  return std::filesystem::exists(bundle / "Contents" / "MacOS", ec) ? bundle
                                                                    : std::filesystem::path{};
}
#endif

#if !REX_PLATFORM_WIN32 && !REX_PLATFORM_MAC
std::filesystem::path RunningAppImage() {
  const auto value = rex::platform::GetEnvironmentValue("APPIMAGE");
  if (!value || value->empty())
    return {};
  const std::filesystem::path appimage(*value);
  if (!appimage.is_absolute() || !IsType2AppImage(appimage))
    return {};
  return appimage;
}
#endif

bool StartedByLauncher() {
  const auto value = rex::platform::GetEnvironmentValue("RECOMPLAUNCHER");
  return value && *value == "1";
}

Updates::ApplyResult ToApplyResult(Package::Result result) {
  switch (result) {
  case Package::Result::kOk:
    return Updates::ApplyResult::kStaged;
  case Package::Result::kDownloadFailed:
    return Updates::ApplyResult::kDownloadFailed;
  case Package::Result::kHashMismatch:
    return Updates::ApplyResult::kHashMismatch;
  case Package::Result::kUnpackFailed:
    return Updates::ApplyResult::kUnpackFailed;
  }
  return Updates::ApplyResult::kUnpackFailed;
}

#if REX_PLATFORM_WIN32 || REX_PLATFORM_MAC
std::vector<std::string> ReadReplacedList(const std::filesystem::path &path) {
  const auto bytes = rex::platform::ReadHostFile(path);
  if (!bytes)
    return {};
  const std::string_view text(reinterpret_cast<const char *>(bytes->data()),
                              bytes->size());
  std::vector<std::string> out;
  for (const std::string_view line : rex::string::utf8_split(text, "\n", true))
    out.emplace_back(line);
  return out;
}

void WriteReplacedList(const std::filesystem::path &path,
                       const std::vector<std::string> &entries) {
  std::error_code ec;
  if (entries.empty()) {
    std::filesystem::remove(path, ec);
    return;
  }
  std::string text;
  for (const auto &entry : entries)
    text += entry + "\n";
  if (auto written = rex::platform::WriteHostFile(path, text); !written) {
    REXBD_WARN("Could not write {}: {}", path.string(),
               written.error().message);
  }
}
#endif

} // namespace

Updates &Updates::Get() {
  static Updates s;
  return s;
}

void Updates::Init(std::filesystem::path install_root) {
  if (started_.exchange(true))
    return;
  install_root_ = std::move(install_root);

#if REX_PLATFORM_WIN32 || REX_PLATFORM_MAC
  const std::filesystem::path target = install_root_;
#else
  const std::filesystem::path appimage = RunningAppImage();
  const std::filesystem::path target =
      appimage.empty() ? std::filesystem::path{} : appimage.parent_path();
#endif
  const bool launcher = StartedByLauncher();
  can_apply_ = !launcher && !target.empty() &&
               rex::platform::IsDirectoryWritable(target);
  if (launcher)
    REXBD_INFO("Started by RecompLauncher, the update offer is off");
  else if (!can_apply_)
    REXBD_INFO("Updates cannot be applied here, none will be offered");

  // This is the only watch on the channel, and a change function runs after
  // the store, so the URL BeginCheck reads back is already the new channel's.
  channelWatch_ = bd::cvars::Get().update_channel.OnChange(
      [this](const std::string &) { BeginCheck(); });
}

bool Updates::CanApply() const { return can_apply_; }

void Updates::BeginCheck() {
  if (!bd::cvars::Get().update_check.Get())
    return;
  const std::string url = bd::GetUpdateURL();
  if (url.empty()) {
    REXBD_INFO("No update endpoint, skipping the update and content checks");
    return;
  }
  // A download already running was accepted against the answer this replaces.
  if (apply_stage_.load() == ApplyStage::kWorking)
    return;
  if (checking_.exchange(true))
    return;

  {
    std::lock_guard lock(mutex_);
    newer_.reset();
  }
  has_newer_.store(false);
  SetStage(Stage::kChecking);

  std::lock_guard lock(thread_mutex_);
  check_thread_ = rex::platform::Spawn("update check", [this, url](std::stop_token) {
    Check(url);
    checking_.store(false);
  });
}

void Updates::Shutdown() {
  channelWatch_.Reset();
  checking_.store(true);
  apply_started_.store(true);
  std::jthread check;
  std::jthread apply;
  {
    std::lock_guard lock(thread_mutex_);
    check = std::move(check_thread_);
    apply = std::move(apply_thread_);
  }
  if (check.joinable())
    check.join();
  if (apply.joinable())
    apply.join();
}

u32 Updates::Generation() const { return generation_.load(); }

Updates::Stage Updates::State() const { return stage_.load(); }

rex::ScopeGuard Updates::OnChange(rex::MoveOnlyFunction<void()> fn) {
  {
    std::lock_guard lock(watch_mutex_);
    watch_ = std::move(fn);
  }
  return rex::ScopeGuard([this] {
    std::lock_guard lock(watch_mutex_);
    watch_ = nullptr;
  });
}

void Updates::SetStage(Stage stage) {
  stage_.store(stage);
  std::lock_guard lock(watch_mutex_);
  if (watch_)
    watch_();
}

bool Updates::HasNewer() const { return has_newer_.load(); }

std::optional<Release> Updates::Newer() const {
  std::lock_guard lock(mutex_);
  return newer_;
}

std::optional<AppManifest> Updates::Current() const {
  std::lock_guard lock(mutex_);
  return manifest_;
}

void Updates::Check(const std::string &url) {
  std::string error;
  auto manifest = AppManifest::Fetch(url, error);
  if (!manifest) {
    REXBD_WARN("Manifest fetch from {} failed: {}", url, error);
    generation_.fetch_add(1);
    SetStage(Stage::kDone);
    return;
  }

  const Artifact *artifact = manifest->ArtifactForThisPlatform();
  const bool newer =
      Version::Compare(manifest->app_version, REBLUE_VERSION_STRING) > 0;
  const std::string content_url = manifest->content_url;

  {
    std::lock_guard lock(mutex_);
    manifest_ = std::move(manifest);
    if (!newer) {
      REXBD_INFO("v" REBLUE_VERSION_STRING " is current");
    } else if (artifact == nullptr) {
      REXBD_INFO("v{} is available but names no build for {}",
              manifest_->app_version, AppManifest::PlatformKey());
    } else {
      REXBD_INFO("Update available: v{} (this build is v" REBLUE_VERSION_STRING
              ")",
              manifest_->app_version);
      newer_ = Release{manifest_->app_version, manifest_->notes_url};
      has_newer_.store(true);
    }
  }

  generation_.fetch_add(1);

  // Packs carry their own versions and their own document, so this runs
  // when the app has no update waiting too. It starts before the stage
  // becomes kDone, the point where whatever waits on this check reads the
  // content one.
  ContentSync::Get().Start(content_url);

  SetStage(Stage::kDone);
}

Updates::ApplyStage Updates::ApplyState() const { return apply_stage_.load(); }

const char *Updates::ErrorKey(ApplyResult result) {
  switch (result) {
  case ApplyResult::kDownloadFailed:
    return "update.error.download_failed";
  case ApplyResult::kHashMismatch:
    return "update.error.hash_mismatch";
  default:
    return "update.error.apply_failed";
  }
}

std::string Updates::StatusLine() {
  if (Get().State() == Stage::kChecking)
    return i18n::Text("update.status.checking");

  auto &sync = ContentSync::Get();
  switch (sync.State()) {
  case ContentSync::Stage::kChecking:
    return i18n::Text("update.status.content");
  case ContentSync::Stage::kFetching: {
    const size_t total = sync.Total();
    const size_t done = sync.Done();
    return i18n::Fmt("update.status.downloading", sync.Current(),
                     done < total ? done + 1 : total, total);
  }
  default:
    return {};
  }
}

Updates::ApplyResult Updates::Applied() const { return apply_result_.load(); }

u64 Updates::ApplyBytesDone() const { return apply_done_.load(); }

u64 Updates::ApplyBytesTotal() const { return apply_total_.load(); }

void Updates::BeginApply() {
  if (apply_started_.exchange(true))
    return;
  apply_done_.store(0);
  apply_total_.store(0);
  apply_stage_.store(ApplyStage::kWorking);

  std::lock_guard lock(thread_mutex_);
  apply_thread_ = rex::platform::Spawn("update apply", [this](std::stop_token) {
    apply_result_.store(Apply());
    apply_stage_.store(ApplyStage::kDone);
  });
}

Updates::ApplyResult Updates::Apply() {
  const DownloadProgress progress = [this](u64 done, u64 total) {
    apply_done_.store(done, std::memory_order_relaxed);
    if (total != 0)
      apply_total_.store(total, std::memory_order_relaxed);
  };
  auto manifest = Current();
  if (!manifest)
    return ApplyResult::kNoUpdate;
  const Artifact *artifact = manifest->ArtifactForThisPlatform();
  if (artifact == nullptr) {
    REXBD_WARN("Manifest names no build for {}", AppManifest::PlatformKey());
    return ApplyResult::kNoUpdate;
  }
  apply_total_.store(artifact->size, std::memory_order_relaxed);

  namespace fs = std::filesystem;
#if !REX_PLATFORM_WIN32 && !REX_PLATFORM_MAC
  const fs::path appimage = RunningAppImage();
  if (appimage.empty()) {
    REXBD_ERROR("Update apply needs a running Type 2 AppImage");
    return ApplyResult::kNoUpdate;
  }

  fs::path incoming = appimage;
  incoming += ".incoming";
  REXBD_INFO("Downloading v{} AppImage ({} bytes)", manifest->app_version,
          artifact->size);
  if (const auto fetched = Package::FetchVerified(
          artifact->url, artifact->sha256, incoming, progress);
      fetched != Package::Result::kOk)
    return ToApplyResult(fetched);

  std::string error;
  // Warm reboot exits back to Steam instead of spawning in Game Mode, so the
  // pathname has to hold the new image before the reboot is requested.
  if (!ReplaceAppImage(appimage, incoming, error)) {
    REXBD_ERROR("Could not install the downloaded AppImage: {}", error);
    std::error_code ec;
    fs::remove(incoming, ec);
    return ApplyResult::kInstallFailed;
  }

  apply_done_.store(artifact->size, std::memory_order_relaxed);
  REXBD_INFO("Installed v{} over {}, it takes effect after restart",
          manifest->app_version, appimage.string());
  return ApplyResult::kStaged;
#else
  const auto zip = bd::CacheRootFor(install_root_) / "update" /
                   ("reblue-" + manifest->app_version + ".zip");
  const auto staging = install_root_ / kStagingDir;

#if REX_PLATFORM_MAC
  // Nothing to swap the download into, so this fails before spending the
  // bandwidth rather than after.
  if (RunningBundle().empty()) {
    REXBD_ERROR("Update apply needs a bundled build, this one is not in a .app");
    return ApplyResult::kNoUpdate;
  }
#endif

  REXBD_INFO("Downloading v{} ({} bytes)", manifest->app_version, artifact->size);
  if (const auto fetched = Package::Fetch(artifact->url, artifact->sha256, zip,
                                          staging, progress);
      fetched != Package::Result::kOk)
    return ToApplyResult(fetched);

  std::error_code ec;
#if REX_PLATFORM_MAC
  // The bundle is a top-level entry of the archive, beside recomplauncher.json,
  // so this is both the "did it unpack" check and the "is it the mac artifact"
  // check.
  if (!fs::exists(staging / "reblue.app" / "Contents" / "MacOS" / "reblue",
                  ec)) {
    REXBD_ERROR("Update archive holds no reblue.app");
    fs::remove_all(staging, ec);
    return ApplyResult::kUnpackFailed;
  }
#else
  if (!fs::exists(staging / "reblue.exe", ec)) {
    REXBD_ERROR("Update archive holds no reblue.exe");
    fs::remove_all(staging, ec);
    return ApplyResult::kUnpackFailed;
  }
#endif

  if (auto written = rex::platform::WriteHostFile(staging / kReadyMarker,
                                                  manifest->app_version);
      !written) {
    REXBD_ERROR("Could not mark the staged update ready: {}",
                written.error().message);
    fs::remove_all(staging, ec);
    return ApplyResult::kUnpackFailed;
  }
  fs::remove_all(zip.parent_path(), ec);
  REXBD_INFO("v{} staged, installs on the next launch", manifest->app_version);
  return ApplyResult::kStaged;
#endif
}

#if REX_PLATFORM_WIN32
namespace {

namespace fs = std::filesystem;

// Windows locks a loaded image against overwrite but not against rename, and
// that covers rex-runtime.dll and the DXC pair as much as the exes. So every
// byte is written beside its target first, and only then does each file swap
// in.
constexpr const wchar_t *kIncomingSuffix = L".incoming";
constexpr const wchar_t *kReplacedSuffix = L".replaced";

// Names what the last install moved aside, so the next launch deletes exactly
// those instead of walking an install root that holds the whole game.
constexpr const char *kReplacedList = ".replaced-files";

std::vector<fs::path> StagedFiles(const fs::path &staging,
                                  std::error_code &ec) {
  std::vector<fs::path> out;
  for (fs::recursive_directory_iterator it(staging, ec), end; it != end;
       it.increment(ec)) {
    if (ec)
      return out;
    if (it->is_directory(ec))
      continue;
    auto rel = fs::relative(it->path(), staging, ec);
    if (ec || rel.empty() || rel == fs::path(kReadyMarker))
      continue;
    out.push_back(std::move(rel));
  }
  return out;
}

void RemoveIncoming(const fs::path &install_root,
                    const std::vector<fs::path> &files) {
  std::error_code ec;
  for (const auto &rel : files)
    fs::remove((install_root / rel).native() + kIncomingSuffix, ec);
}

void RetireFiles(const fs::path &install_root,
                 std::span<const char *const> names,
                 const std::vector<std::string> &kept,
                 std::vector<std::string> &replaced) {
  std::error_code ec;
  for (const char *rel : names) {
    if (std::find(kept.begin(), kept.end(), rel) != kept.end())
      continue;
    const auto dst = install_root / rel;
    if (!fs::exists(dst, ec))
      continue;
    const auto aside = dst.native() + kReplacedSuffix;
    fs::remove(aside, ec);
    fs::rename(dst, aside, ec);
    if (ec) {
      REXBD_WARN("Could not retire {}: {}", rel, ec.message());
      continue;
    }
    if (std::find(replaced.begin(), replaced.end(), rel) == replaced.end())
      replaced.emplace_back(rel);
  }
}

} // namespace

bool Updates::InstallStaged(const fs::path &install_root) {
  std::error_code ec;
  const auto staging = install_root / kStagingDir;
  if (!fs::exists(staging / kReadyMarker, ec))
    return false;

  const auto files = StagedFiles(staging, ec);
  if (ec || files.empty()) {
    REXBD_ERROR("Staged update is unreadable, discarding it");
    fs::remove_all(staging, ec);
    return false;
  }

  // Phase one writes every byte. A failure here has touched nothing under the
  // install root, so the staging tree stays for the next launch to retry.
  for (const auto &rel : files) {
    const auto incoming = (install_root / rel).native() + kIncomingSuffix;
    fs::create_directories((install_root / rel).parent_path(), ec);
    fs::copy_file(staging / rel, incoming, fs::copy_options::overwrite_existing,
                  ec);
    if (ec) {
      REXBD_ERROR("Update install could not write {}: {}", rel.string(),
               ec.message());
      RemoveIncoming(install_root, files);
      return false;
    }
  }

  // Phase two swaps. A failure part way through rolls back rather than leave a
  // mixed install, and drops the marker so the next launch boots the version it
  // already had instead of retrying a swap that will fail again.
  struct SwappedFile {
    fs::path rel;
    bool had_old = false;
  };
  std::vector<SwappedFile> swapped;
  auto roll_back = [&] {
    for (auto it = swapped.rbegin(); it != swapped.rend(); ++it) {
      const auto dst = install_root / it->rel;
      fs::remove(dst, ec);
      if (it->had_old)
        fs::rename(dst.native() + kReplacedSuffix, dst, ec);
    }
    RemoveIncoming(install_root, files);
    fs::remove(staging / kReadyMarker, ec);
  };

  // Whatever a previous install could not delete is still standing aside, so
  // this adds to that list rather than replacing it and orphaning the file.
  std::vector<std::string> replaced =
      ReadReplacedList(install_root / kReplacedList);
  for (const auto &rel : files) {
    const auto dst = install_root / rel;
    const auto aside = dst.native() + kReplacedSuffix;
    const bool had_old = fs::exists(dst, ec);
    if (had_old) {
      fs::remove(aside, ec);
      fs::rename(dst, aside, ec);
      if (ec) {
        REXBD_ERROR("Update install could not move {} aside: {}", rel.string(),
                 ec.message());
        roll_back();
        return false;
      }
    }
    fs::rename(dst.native() + kIncomingSuffix, dst, ec);
    if (ec) {
      REXBD_ERROR("Update install could not swap in {}: {}", rel.string(),
               ec.message());
      if (had_old)
        fs::rename(aside, dst, ec);
      roll_back();
      return false;
    }
    swapped.push_back({rel, had_old});
    if (had_old) {
      auto name = rel.generic_string();
      if (std::find(replaced.begin(), replaced.end(), name) == replaced.end())
        replaced.push_back(std::move(name));
    }
  }

  std::vector<std::string> staged_names;
  for (const auto &rel : files)
    staged_names.push_back(rel.generic_string());
  RetireFiles(install_root, kProgramFiles, staged_names, replaced);
  WriteReplacedList(install_root / kReplacedList, replaced);
  fs::remove_all(staging, ec);
  REXBD_INFO("Installed the staged update into {}", install_root.string());
  return true;
}

void Updates::ClearReplaced(const fs::path &install_root) {
  const auto list_path = install_root / kReplacedList;
  auto entries = ReadReplacedList(list_path);
  RetireFiles(install_root, kRetiredFiles, {}, entries);
  if (entries.empty())
    return;

  // The process that wrote the replacements is usually still exiting, so its
  // own image and rex-runtime.dll are still locked. Whatever will not go keeps
  // its place in the list for a later launch.
  std::error_code ec;
  std::vector<std::string> pending;
  for (const auto &rel : entries) {
    const auto aside = (install_root / rel).native() + kReplacedSuffix;
    fs::remove(aside, ec);
    if (fs::exists(aside, ec))
      pending.push_back(rel);
  }
  WriteReplacedList(list_path, pending);
}
#elif REX_PLATFORM_MAC
namespace {

namespace fs = std::filesystem;

// Absolute paths, one per line: the bundle sits beside its replacement rather
// than under the install root, so a relative list has nothing to resolve
// against.
constexpr const char *kReplacedBundles = ".replaced-bundles";
constexpr const char *kReplacedSuffix = ".replaced";

// The staging tree and the bundle can be on different volumes, since the
// install root is wherever the user put the game. A rename covers the usual
// case in one atomic step; the copy is the fallback, and copy_symlinks keeps
// the loader alias the bundle seal records.
bool MoveTree(const fs::path &from, const fs::path &to, std::error_code &ec) {
  fs::rename(from, to, ec);
  if (!ec)
    return true;

  ec.clear();
  fs::copy(from, to,
           fs::copy_options::recursive | fs::copy_options::copy_symlinks, ec);
  if (ec)
    return false;
  std::error_code drop;
  fs::remove_all(from, drop);
  return true;
}

} // namespace

bool Updates::InstallStaged(const fs::path &install_root) {
  std::error_code ec;
  const auto staging = install_root / kStagingDir;
  if (!fs::exists(staging / kReadyMarker, ec))
    return false;

  const auto bundle = RunningBundle();
  const auto staged = staging / "reblue.app";
  if (bundle.empty() || !fs::exists(staged, ec)) {
    REXBD_ERROR("Staged update has nothing to install into, discarding it");
    fs::remove_all(staging, ec);
    return false;
  }

  // Unlike Windows, macOS lets a running bundle be renamed out from under its
  // own process: the image stays mapped by inode. So the swap is two renames
  // of one directory each, and the whole signed tree is replaced or none of
  // it is.
  const auto aside = fs::path(bundle.native() + kReplacedSuffix);
  fs::remove_all(aside, ec);
  fs::rename(bundle, aside, ec);
  if (ec) {
    REXBD_ERROR("Update install could not move {} aside: {}", bundle.string(),
             ec.message());
    return false;
  }

  if (!MoveTree(staged, bundle, ec)) {
    REXBD_ERROR("Update install could not swap in {}: {}", bundle.string(),
             ec.message());
    std::error_code back;
    fs::rename(aside, bundle, back);
    if (back)
      REXBD_ERROR("...and could not put {} back: {}", bundle.string(),
               back.message());
    fs::remove(staging / kReadyMarker, ec);
    return false;
  }

  auto replaced = ReadReplacedList(install_root / kReplacedBundles);
  auto name = aside.string();
  if (std::find(replaced.begin(), replaced.end(), name) == replaced.end())
    replaced.push_back(std::move(name));
  WriteReplacedList(install_root / kReplacedBundles, replaced);

  fs::remove_all(staging, ec);
  REXBD_INFO("Installed the staged update into {}", bundle.string());
  return true;
}

void Updates::ClearReplaced(const fs::path &install_root) {
  const auto list_path = install_root / kReplacedBundles;
  const auto entries = ReadReplacedList(list_path);
  if (entries.empty())
    return;

  std::error_code ec;
  std::vector<std::string> pending;
  for (const auto &entry : entries) {
    const fs::path aside(entry);
    fs::remove_all(aside, ec);
    if (fs::exists(aside, ec))
      pending.push_back(entry);
  }
  WriteReplacedList(list_path, pending);
}
#else
bool Updates::InstallStaged(const std::filesystem::path &install_root) {
  (void)install_root;
  return false;
}

void Updates::ClearReplaced(const std::filesystem::path &install_root) {
  (void)install_root;
  const auto appimage = RunningAppImage();
  if (appimage.empty())
    return;
  std::string error;
  if (!ClearReplacedAppImage(appimage, error))
    REXBD_WARN("Could not clear the previous AppImage: {}", error);
}
#endif

} // namespace bd::platform
