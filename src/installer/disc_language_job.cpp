/**
 * @file    installer/disc_language_job.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "installer/disc_language_job.h"

#include <array>
#include <system_error>
#include <thread>
#include <utility>

#include <rex/module.h>
#include <rex/string/text.h>
#include <rex/types.h>
#include <rex/ui/ui_system.h>

#include "core/i18n.h"
#include "core/logging.h"
#include "installer/disc_install.h"
#include "platform/platform.h"
#include "vfs/vfs.h"

namespace bd::installer {

struct DiscLanguageJob::State {
  bool changed = false;
  std::array<std::filesystem::path, kDiscCount> sources;
  DiscSet discs{kLanguageSourceSectionDigests};
  InstallProgress progress;
  std::thread thread;
  std::string names;
  bool removing = false;

  std::vector<LanguageChoice> offer;
  std::vector<std::string> movieCodes;
};

DiscLanguageJob &DiscLanguageJob::Get() {
  static DiscLanguageJob s;
  return s;
}

DiscLanguageJob::DiscLanguageJob() : state_(std::make_unique<State>()) {}

DiscLanguageJob::~DiscLanguageJob() = default;

void DiscLanguageJob::Init() { engine::LanguageJob::Set(*this); }

bool DiscLanguageJob::Changed() const { return state_->changed; }

void DiscLanguageJob::ResetChanged() { state_->changed = false; }

void DiscLanguageJob::ClearSources() {
  for (auto &slot : state_->sources)
    slot.clear();
  state_->discs.Reset();
  state_->offer.clear();
  state_->movieCodes.clear();
}

engine::LanguageAddResult DiscLanguageJob::AddSources(std::string &detail) {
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
      auto &slot = state_->sources[static_cast<size_t>(n - 1)];
      if (slot.empty()) {
        if (const auto refusal = state_->discs.Add(*image, n)) {
          if (refused.empty())
            refused = *refusal;
          continue;
        }
        slot = file;
      }
      carried = true;
    }
    if (!carried)
      REXBD_WARN("config image carries no Blue Dragon disc: {}", file.string());
  }

  if (picked.empty()) {
    ClearSources();
    return engine::LanguageAddResult::Canceled;
  }
  if (!refused.empty()) {
    ClearSources();
    detail = refused;
    return engine::LanguageAddResult::Failed;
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
    return engine::LanguageAddResult::Missing;
  }

  std::vector<std::unique_ptr<DiscImage>> images;
  std::vector<vfs::BootLanguages> parts;
  for (int n = 0; n < kDiscCount; ++n) {
    auto image = DiscImage::Open(state_->sources[static_cast<size_t>(n)]);
    const auto *root = image ? image->Root(n + 1) : nullptr;
    if (!root) {
      REXBD_ERROR("config disc {} image became unreadable", n + 1);
      detail = I18N::Get().Text("installer.status.bad_image");
      ClearSources();
      return engine::LanguageAddResult::Failed;
    }
    parts.push_back(vfs::BootLanguages::FromDisc(image->container(), *root));
    images.push_back(std::move(image));
  }
  const vfs::BootLanguages disc = vfs::BootLanguages::Union(parts);

  const auto game = vfs::VFS::Get().Paths().Game();
  const vfs::BootLanguages installed =
      vfs::BootLanguages::FromFile(game / "bd_boot.ini");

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
    return engine::LanguageAddResult::NothingNew;
  }

  REXBD_INFO("config disc set offers {} language(s)", state_->offer.size());
  return engine::LanguageAddResult::Picked;
}

size_t DiscLanguageJob::OfferCount() const { return state_->offer.size(); }

std::string DiscLanguageJob::OfferName(int index) const {
  if (index < 0 || index >= static_cast<int>(state_->offer.size()))
    return {};
  return I18N::Get().Text("locale." +
                          state_->offer[static_cast<size_t>(index)].code);
}

std::string DiscLanguageJob::OfferKinds(int index) const {
  if (index < 0 || index >= static_cast<int>(state_->offer.size()))
    return {};
  const LanguageChoice &offer = state_->offer[static_cast<size_t>(index)];
  if (offer.text && offer.voice)
    return I18N::Get().Text("menu.language.text_and_voice");
  return I18N::Get().Text(offer.text ? "menu.language.text"
                                     : "menu.language.voice");
}

std::string DiscLanguageJob::OfferMovies() const {
  std::string codes;
  for (const auto &code : state_->movieCodes) {
    if (!codes.empty())
      codes += ", ";
    codes += rex::string::utf8_upper_ascii(code);
  }
  return I18N::Get().Fmt("menu.language.movies_set", codes);
}

bool DiscLanguageJob::Start(const std::vector<bool> &accepted, bool movies,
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

bool DiscLanguageJob::Remove(const std::filesystem::path &game,
                             std::string code, std::string name) {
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

std::string DiscLanguageJob::Status() const {
  return I18N::Get().Fmt(state_->removing ? "menu.language.removing"
                                          : "menu.language.installing",
                         state_->names);
}

int DiscLanguageJob::Percent() const {
  if (state_->removing)
    return -1;
  const u64 total = state_->progress.bytes_total.load();
  const u64 done = state_->progress.bytes_done.load();
  return total != 0 ? static_cast<int>(done * 100 / total) : 0;
}

bool DiscLanguageJob::Cancelable() const {
  return !state_->removing && state_->thread.joinable();
}

engine::LanguageJobOutcome DiscLanguageJob::Poll(std::string &error) {
  if (!state_->progress.complete.load())
    return engine::LanguageJobOutcome::Running;

  if (state_->thread.joinable())
    state_->thread.join();
  ClearSources();

  if (state_->progress.canceled.load())
    return engine::LanguageJobOutcome::Canceled;
  if (state_->progress.failed.load()) {
    error = state_->progress.GetError();
    return engine::LanguageJobOutcome::Failed;
  }

  state_->changed = true;
  return engine::LanguageJobOutcome::Done;
}

void DiscLanguageJob::RequestCancel() {
  state_->progress.canceled.store(true);
}

void DiscLanguageJob::Cancel() {
  if (!state_->thread.joinable())
    return;
  state_->progress.canceled.store(true);
  state_->thread.join();
  ClearSources();
}

} // namespace bd::installer
