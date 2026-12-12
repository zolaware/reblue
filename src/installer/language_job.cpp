/**
 * @file    installer/language_job.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "installer/language_job.h"

#include <array>
#include <thread>
#include <utility>

#include <rex/module.h>
#include <rex/ui/ui_system.h>

#ifdef REBLUE_BUILD_INSTALLER
#include <system_error>

#include <rex/string/text.h>
#include <rex/types.h>

#include "core/i18n.h"
#include "core/logging.h"
#include "installer/boot_languages.h"
#include "installer/disc_install.h"
#include "platform/platform.h"
#include "vfs/vfs.h"
#endif

namespace bd::installer {

struct LanguageJob::State {
  bool changed = false;
#ifdef REBLUE_BUILD_INSTALLER
  std::array<std::filesystem::path, kDiscCount> sources;
  InstallProgress progress;
  std::thread thread;
  std::string names;
  bool removing = false;

  std::vector<LanguageChoice> offer;
  std::vector<std::string> movieCodes;
#endif
};

LanguageJob &LanguageJob::Get() {
  static LanguageJob s;
  return s;
}

LanguageJob::LanguageJob() : state_(std::make_unique<State>()) {}

LanguageJob::~LanguageJob() = default;

bool LanguageJob::Changed() const { return state_->changed; }

void LanguageJob::ResetChanged() { state_->changed = false; }

#ifdef REBLUE_BUILD_INSTALLER

void LanguageJob::ClearSources() {
  for (auto &slot : state_->sources)
    slot.clear();
  state_->offer.clear();
  state_->movieCodes.clear();
}

LanguageAddResult LanguageJob::AddSources(std::string &detail) {
  detail.clear();

  auto chosen = REX_UI()->ShowFileDialog(
      {.mode = rex::ui::FileDialogConfig::Mode::kOpenFiles,
       .title = I18N::Get().Text("installer.dialog.select_source"),
       .filters = {{I18N::Get().Text("installer.filter.any"), "*"},
                   {I18N::Get().Text("installer.filter.iso"), "iso"}}});
  const std::vector<std::filesystem::path> picked =
      chosen ? std::move(*chosen) : std::vector<std::filesystem::path>{};

  std::string refused;
  for (const auto &file : picked) {
    auto image = DiscImage::Open(file);
    if (!image) {
      REXBD_WARN("config not a readable disc image: {}", file.string());
      continue;
    }

    bool carried = false;
    for (int n = 1; n <= kDiscCount; ++n) {
      if (!image->Root(n))
        continue;
      if (const auto refusal =
              image->ReleaseRefusal(n, kLanguageSourceSectionDigests)) {
        if (refused.empty())
          refused = *refusal;
        continue;
      }
      carried = true;
      auto &slot = state_->sources[static_cast<size_t>(n - 1)];
      if (slot.empty())
        slot = file;
    }
    if (!carried)
      REXBD_WARN("config image carries no Blue Dragon disc: {}", file.string());
  }

  if (picked.empty()) {
    ClearSources();
    return LanguageAddResult::Canceled;
  }
  if (!refused.empty()) {
    ClearSources();
    detail = refused;
    return LanguageAddResult::Failed;
  }

  std::string missing;
  for (int n = 0; n < kDiscCount; ++n) {
    if (!state_->sources[static_cast<size_t>(n)].empty())
      continue;
    if (!missing.empty())
      missing += ", ";
    missing += kDiscLabels[n];
  }
  if (!missing.empty()) {
    detail = missing;
    return LanguageAddResult::Missing;
  }

  std::vector<std::unique_ptr<DiscImage>> images;
  std::vector<BootLanguages> parts;
  for (int n = 0; n < kDiscCount; ++n) {
    auto image = DiscImage::Open(state_->sources[static_cast<size_t>(n)]);
    const auto *root = image ? image->Root(n + 1) : nullptr;
    if (!root) {
      REXBD_ERROR("config disc {} image became unreadable", n + 1);
      detail = I18N::Get().Text("installer.status.bad_image");
      ClearSources();
      return LanguageAddResult::Failed;
    }
    parts.push_back(BootLanguages::FromDisc(image->container(), *root));
    images.push_back(std::move(image));
  }
  const BootLanguages disc = BootLanguages::Union(parts);

  const auto game = vfs::VFS::Get().Paths().Game();
  const BootLanguages installed =
      BootLanguages::FromFile(game / "bd_boot.ini");

  state_->offer.clear();
  state_->movieCodes = disc.Voice();
  for (const auto &code : disc.All()) {
    LanguageChoice offer;
    offer.code = code;
    offer.text = disc.HasText(code) && !installed.HasText(code);
    offer.voice = disc.HasVoice(code) && !installed.HasVoice(code);
    if (offer.text || offer.voice)
      state_->offer.push_back(offer);
  }

  if (state_->offer.empty()) {
    ClearSources();
    return LanguageAddResult::NothingNew;
  }

  REXBD_INFO("config disc set offers {} language(s)", state_->offer.size());
  return LanguageAddResult::Picked;
}

size_t LanguageJob::OfferCount() const { return state_->offer.size(); }

std::string LanguageJob::OfferName(int index) const {
  if (index < 0 || index >= static_cast<int>(state_->offer.size()))
    return {};
  return I18N::Get().Text("locale." +
                          state_->offer[static_cast<size_t>(index)].code);
}

std::string LanguageJob::OfferKinds(int index) const {
  if (index < 0 || index >= static_cast<int>(state_->offer.size()))
    return {};
  const LanguageChoice &offer = state_->offer[static_cast<size_t>(index)];
  if (offer.text && offer.voice)
    return I18N::Get().Text("menu.language.text_and_voice");
  return I18N::Get().Text(offer.text ? "menu.language.text"
                                     : "menu.language.voice");
}

std::string LanguageJob::OfferMovies() const {
  std::string codes;
  for (const auto &code : state_->movieCodes) {
    if (!codes.empty())
      codes += ", ";
    codes += rex::string::utf8_upper_ascii(code);
  }
  return I18N::Get().Fmt("menu.language.movies_set", codes);
}

bool LanguageJob::Start(const std::vector<bool> &accepted, bool movies,
                        std::string &detail) {
  detail.clear();

  InstallSelection selection;
  selection.movies = movies;

  state_->names.clear();
  for (size_t i = 0; i < state_->offer.size(); ++i) {
    if (i >= accepted.size() || !accepted[i])
      continue;
    const LanguageChoice &offer = state_->offer[i];
    selection.languages.push_back(offer);
    if (!state_->names.empty())
      state_->names += ", ";
    state_->names += I18N::Get().Text("locale." + offer.code);
  }

  if (state_->names.empty())
    state_->names = I18N::Get().Text("menu.language.movies");

  state_->progress.Reset();
  state_->removing = false;

  const auto game = vfs::VFS::Get().Paths().Game();
  try {
    state_->thread = Installer::AddLanguagesAsync(state_->sources, game,
                                                  selection, state_->progress);
  } catch (const std::system_error &e) {
    REXBD_ERROR("config language install failed to spawn worker: {}", e.what());
    detail = I18N::Get().Fmt("installer.error.spawn", e.what());
    ClearSources();
    return false;
  }

  REXBD_INFO("config adding languages: {} (movies {})", state_->names,
          movies ? "yes" : "no");
  return true;
}

bool LanguageJob::Remove(const std::filesystem::path &game, std::string code,
                         std::string name) {
  state_->progress.Reset();
  state_->removing = true;
  state_->names = name;

  try {
    state_->thread =
        Installer::RemoveLanguageAsync(game, code, state_->progress);
  } catch (const std::system_error &e) {
    REXBD_ERROR("config language removal failed to spawn worker: {}", e.what());
    return false;
  }

  REXBD_INFO("config removing language: {}", name);
  return true;
}

std::string LanguageJob::Status() const {
  return I18N::Get().Fmt(state_->removing ? "menu.language.removing"
                                          : "menu.language.installing",
                         state_->names);
}

int LanguageJob::Percent() const {
  if (state_->removing)
    return -1;
  const u64 total = state_->progress.bytes_total.load();
  const u64 done = state_->progress.bytes_done.load();
  return total != 0 ? static_cast<int>(done * 100 / total) : 0;
}

bool LanguageJob::Cancelable() const {
  return !state_->removing && state_->thread.joinable();
}

LanguageJobOutcome LanguageJob::Poll(std::string &error) {
  if (!state_->progress.complete.load())
    return LanguageJobOutcome::Running;

  if (state_->thread.joinable())
    state_->thread.join();
  ClearSources();

  if (state_->progress.canceled.load())
    return LanguageJobOutcome::Canceled;
  if (state_->progress.failed.load()) {
    error = state_->progress.GetError();
    return LanguageJobOutcome::Failed;
  }

  state_->changed = true;
  return LanguageJobOutcome::Done;
}

void LanguageJob::RequestCancel() { state_->progress.canceled.store(true); }

void LanguageJob::Cancel() {
  if (!state_->thread.joinable())
    return;
  state_->progress.canceled.store(true);
  state_->thread.join();
  ClearSources();
}

#else

LanguageAddResult LanguageJob::AddSources(std::string &detail) {
  detail.clear();
  return LanguageAddResult::Canceled;
}

void LanguageJob::ClearSources() {}

size_t LanguageJob::OfferCount() const { return 0; }

std::string LanguageJob::OfferName(int) const { return {}; }

std::string LanguageJob::OfferKinds(int) const { return {}; }

std::string LanguageJob::OfferMovies() const { return {}; }

bool LanguageJob::Start(const std::vector<bool> &, bool, std::string &detail) {
  detail.clear();
  return false;
}

bool LanguageJob::Remove(const std::filesystem::path &, std::string,
                         std::string) {
  return false;
}

std::string LanguageJob::Status() const { return {}; }

int LanguageJob::Percent() const { return -1; }

bool LanguageJob::Cancelable() const { return false; }

LanguageJobOutcome LanguageJob::Poll(std::string &) {
  return LanguageJobOutcome::Done;
}

void LanguageJob::RequestCancel() {}

void LanguageJob::Cancel() {}

#endif

} // namespace bd::installer
