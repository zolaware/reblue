/**
 * @file    installer/installer_wizard.cpp
 * @brief   The wizard's lifecycle, its disc, folder and DLC actions, the panel
 *          every page draws in, and the widgets more than one page uses.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "installer/installer_wizard.h"

#include <imgui.h>
#include <imgui_internal.h>
#include <rex/platform/file.h>
#include <rex/ui/style.h>
#include <stb_image.h>

#include <algorithm>
#include <cstring>
#include <span>
#include <functional>

#include "core/cvar_table.h"
#include "core/i18n.h"
#include "core/logging.h"
#include "engine/engine.h"
#include "embedded.h"
#include "platform/platform.h"
#include "ui/ui.h"
#include "vfs/vfs.h"

#include <rex/module.h>
#include <rex/ui/ui_system.h>

namespace bd::installer {
namespace {
void Join(std::string &list, const char *item) {
  if (!list.empty())
    list += ", ";
  list += item;
}
} // namespace

void InstallerWizard::InitFonts(ImFontAtlas *atlas) {
  body_font_ = bd::ui::Theme::LoadFont(atlas, 18.0f);
  title_font_ = bd::ui::Theme::LoadFont(atlas, 40.0f);
  path_font_ = bd::ui::Theme::LoadFont(atlas, 13.0f);
  if (!body_font_) {
    REXBD_WARN(
        "Failed to load installer body font, wizard will use drawer default");
  }
}

void InstallerWizard::DrawTitle(const char *text) {
  if (title_font_)
    ImGui::PushFont(title_font_);
  ImGui::TextUnformatted(text);
  if (title_font_)
    ImGui::PopFont();
}

void InstallerWizard::SectionHeader(const char *text) {
  ImGui::TextUnformatted(text);
  ImGui::Separator();
  ImGui::Spacing();
}

void InstallerWizard::PathLine(const std::string &text, bool dim) {
  if (path_font_)
    ImGui::PushFont(path_font_);
  ImGui::Indent(12.0f);
  if (dim)
    ImGui::TextDisabled("%s", text.c_str());
  else
    ImGui::TextWrapped("%s", text.c_str());
  ImGui::Unindent(12.0f);
  if (path_font_)
    ImGui::PopFont();
}

InstallerWizard::InstallerWizard(
    const std::filesystem::path &default_install_dir, bool repair,
    const InstallConfig *existing, CompletionCallback on_done)
    : on_done_(std::move(on_done)),
      repair_(repair), install_dir_(default_install_dir) {
  // No engine yet, so this resolves to the bd_language cvar or the OS language.
  engine::GameText::Get().SyncLocale();

  update_check_ = bd::cvars::Get().update_check.Get();

  if (existing) {
    for (int i = 0; i < kDiscCount; ++i)
      discs_[i].fingerprint = existing->iso_fingerprints[i];
    connector_ = existing->connector;
    existing_ = *existing;
  }
  if (repair_)
    TargetInstall();
  picked_dir_ = install_dir_;
  portable_allowed_ = !repair_ && InstallConfig::PortableSupported() &&
                      rex::platform::IsDirectoryWritable(
                          InstallConfig::PortableFolder());

  InitDLCCatalog();
}

InstallerWizard::~InstallerWizard() {
  if (background_texture_) {
    ImGuiContext *previous = ImGui::GetCurrentContext();
    ImGui::SetCurrentContext(background_context_);
    ImGui::UnregisterUserTexture(background_texture_.get());
    ImGui::SetCurrentContext(previous);
  }
  if (install_thread_.joinable()) {
    progress_.canceled.store(true);
    install_thread_.join();
  }
  if (index_rebuild_thread_.joinable())
    index_rebuild_thread_.join();
}

void InstallerWizard::Finish(bool completed) {
  if (finished_)
    return;
  finished_ = true;

  InstallConfig cfg;
  cfg.install_root = std::filesystem::absolute(install_dir_);
  cfg.connector = connector_;
  for (int i = 0; i < kDiscCount; ++i)
    cfg.iso_fingerprints[i] = discs_[i].fingerprint;
  cfg.disc_set = disc_set_.Identity();

  REXBD_INFO("InstallerWizard: finished, completed={}", completed);

  auto cb = on_done_;
  const WizardChoices choices = choices_;
  REX_UI()->PostTask(
      [cb, completed, cfg, choices]() { cb(completed, cfg, choices); });
}

void InstallerWizard::AddSource(const std::filesystem::path &file) {
  auto image = DiscImage::Open(file);
  if (!image) {
    sources_status_ = I18N::Get().Text("installer.status.bad_image");
    return;
  }

  std::string carried;
  std::string added;
  std::string refused;
  for (int i = 0; i < kDiscCount; ++i) {
    auto *root = image->Root(i + 1);
    if (!root)
      continue;
    if (discs_[i].Filled()) {
      Join(carried, kDiscLabels[i]);
      continue;
    }
    if (const auto refusal = disc_set_.Add(*image, i + 1)) {
      if (refused.empty())
        refused = *refusal;
      continue;
    }
    Join(carried, kDiscLabels[i]);
    discs_[i].source = file;
    discs_[i].fingerprint = image->Fingerprint(i + 1);
    discs_[i].languages =
        vfs::BootLanguages::FromDisc(image->container(), *root);
    Join(added, kDiscLabels[i]);
  }
  RefreshLanguageChoices();

  if (!refused.empty())
    sources_status_ = refused;
  else if (carried.empty())
    sources_status_ = I18N::Get().Text("installer.status.not_blue_dragon");
  else if (added.empty())
    sources_status_ =
        I18N::Get().Fmt("installer.status.already_added", carried);
  else
    sources_status_ = I18N::Get().Fmt("installer.status.added", added);
}

void InstallerWizard::RemoveSource(int index) {
  const std::filesystem::path file = discs_[index].source;
  for (int i = 0; i < kDiscCount; ++i) {
    if (discs_[i].source != file)
      continue;
    discs_[i] = {};
    disc_set_.Remove(i + 1);
  }
  RefreshLanguageChoices();
  sources_status_.clear();
}

void InstallerWizard::RefreshLanguageChoices() {
  std::vector<vfs::BootLanguages> filled;
  for (const auto &slot : discs_) {
    if (slot.Filled())
      filled.push_back(slot.languages);
  }
  disc_langs_ = vfs::BootLanguages::Union(filled);

  std::vector<LanguageChoice> rebuilt;
  for (const auto &code : disc_langs_.All()) {
    const bool on_text = disc_langs_.HasText(code);
    const bool on_voice = disc_langs_.HasVoice(code);
    LanguageChoice choice{code, on_text, on_voice};
    for (const auto &old : lang_picks_) {
      if (old.code != code)
        continue;
      choice.text = on_text && old.text;
      choice.voice = on_voice && old.voice;
      break;
    }
    if (!disc_langs_.Removable(code)) {
      choice.text = on_text;
      choice.voice = on_voice;
    }
    rebuilt.push_back(std::move(choice));
  }
  std::stable_partition(
      rebuilt.begin(), rebuilt.end(),
      [this](const LanguageChoice &choice) {
        return !disc_langs_.Removable(choice.code);
      });
  lang_picks_ = std::move(rebuilt);
}

InstallSelection InstallerWizard::BuildSelection() const {
  if (repair_)
    return InstallSelection::FromInstall(
        vfs::Paths::FromInstall(std::filesystem::absolute(install_dir_))
            .Game());
  return {.languages = lang_picks_, .movies = movies_};
}

bool InstallerWizard::AllDiscsFilled() const {
  return std::all_of(discs_.begin(), discs_.end(),
                     [](const DiscSlot &s) { return s.Filled(); });
}

bool InstallerWizard::InputsReady() const {
  return AllDiscsFilled() && !install_dir_.empty();
}

void InstallerWizard::PickSource() {
  auto picked = REX_UI()->ShowFileDialog(
      {.title = I18N::Get().Text("installer.dialog.select_source"),
       .filters = {{I18N::Get().Text("installer.filter.any"), "*"},
                   {I18N::Get().Text("installer.filter.iso"), "iso"}}});
  if (!picked || picked->empty())
    return;
  AddSource(picked->front());
}

void InstallerWizard::PickInstallDir() {
  auto picked = REX_UI()->ShowFileDialog(
      {.mode = rex::ui::FileDialogConfig::Mode::kOpenFolder,
       .title = I18N::Get().Text("installer.dialog.select_folder")});
  if (!picked || picked->empty())
    return;
  install_dir_ = picked->front();
  picked_dir_ = install_dir_;
  install_status_.clear();
  if (repair_)
    TargetInstall();
  // The store lives under the install root, so the picker has to follow it.
  InitDLCCatalog();
}

void InstallerWizard::TargetInstall() {
  const auto install = std::filesystem::absolute(install_dir_);
  std::error_code ec;
  const bool recorded =
      existing_ && std::filesystem::equivalent(existing_->install_root,
                                               install, ec);
  const auto refusal =
      disc_set_.SetInstall(vfs::Paths::FromInstall(install).Game(),
                           recorded ? existing_->disc_set : std::nullopt);
  if (!refusal)
    return;
  for (int i = 0; i < kDiscCount; ++i) {
    if (!discs_[i].Filled())
      continue;
    discs_[i] = {};
    disc_set_.Remove(i + 1);
  }
  RefreshLanguageChoices();
  sources_status_ = *refusal;
}

void InstallerWizard::SetPortable(bool portable) {
  const bool was_portable = connector_ == InstallConnector::kPortableFile;
  if (portable == was_portable)
    return;
  if (portable) {
    picked_dir_ = install_dir_;
    install_dir_ = InstallConfig::PortableFolder();
    connector_ = InstallConnector::kPortableFile;
  } else {
    install_dir_ = picked_dir_;
    connector_ = kPlatformConnector;
  }
  install_status_.clear();
  InitDLCCatalog();
}

void InstallerWizard::StartInstall() {
  progress_.Reset();
  done_message_.clear();
  done_success_ = false;
  install_status_.clear();
  page_ = Page::Installing;

  const auto abs_install = std::filesystem::absolute(install_dir_);
  const auto abs_game = vfs::Paths::FromInstall(abs_install).Game();
  REXBD_INFO("InstallerWizard: install root -> '{}'", abs_install.string());
  REXBD_INFO("InstallerWizard:   game data  -> '{}'", abs_game.string());

  std::array<std::filesystem::path, kDiscCount> sources;
  for (int i = 0; i < kDiscCount; ++i)
    sources[i] = discs_[i].source;
  try {
    install_thread_ = Installer::RunAsync(sources, abs_game, repair_,
                                          BuildSelection(), progress_);
  } catch (const std::system_error &e) {
    REXBD_ERROR("Installer::RunAsync failed to spawn worker: {}", e.what());
    progress_.SetError(I18N::Get().Fmt("installer.error.spawn", e.what()));
    progress_.failed.store(true);
    progress_.complete.store(true);
  }
}

void InstallerWizard::StartIndexRebuild() {
  const auto paths =
      vfs::Paths::FromInstall(std::filesystem::absolute(install_dir_));
  const auto game_root = paths.Game();
  const auto cache_root = paths.Cache();

  index_rebuild_done_.store(false);
  page_ = Page::RebuildingIndex;
  index_rebuild_thread_ =
      std::thread([game_root, cache_root, &done = index_rebuild_done_]() {
        bd::vfs::VFS::RebuildPackIndex(game_root, cache_root);
        done.store(true);
      });
}

bool InstallerWizard::Draw(ImGuiIO &) {
  if (!background_texture_ && !background_tried_) {
    int w = 0, h = 0, channels = 0;
    constexpr auto kLogo = bd::Embedded("installer/installer.png");
    u8 *rgba = stbi_load_from_memory(kLogo.data,
                                     static_cast<int>(kLogo.size), &w,
                                     &h, &channels, /*req_comp=*/4);
    if (!rgba) {
      REXBD_ERROR("InstallerWizard: stbi_load_from_memory failed: {}",
               stbi_failure_reason());
      background_tried_ = true;
    } else {
      background_texture_ = std::make_unique<ImTextureData>();
      background_texture_->Create(ImTextureFormat_RGBA32, w, h);
      std::memcpy(background_texture_->GetPixels(), rgba,
                  static_cast<size_t>(w) * h * 4);
      stbi_image_free(rgba);
      background_context_ = ImGui::GetCurrentContext();
      ImGui::RegisterUserTexture(background_texture_.get());
      background_tried_ = true;
    }
  }

  auto *vp = ImGui::GetMainViewport();
  ImGui::SetNextWindowPos(vp->WorkPos);
  ImGui::SetNextWindowSize(vp->WorkSize);
  ImGui::SetNextWindowBgAlpha(
      0.0f); // transparent, the background image fills instead
  ImGuiWindowFlags flags =
      ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
      ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus;
  if (ImGui::Begin("##installer", nullptr, flags)) {
    if (background_texture_) {
      ImVec2 p0 = vp->WorkPos;
      ImVec2 p1 = ImVec2(p0.x + vp->WorkSize.x, p0.y + vp->WorkSize.y);
      ImGui::GetWindowDrawList()->AddImage(background_texture_->GetTexRef(),
                                           p0, p1);
    }

    // Dark panel keeps controls readable over the background image. Wide
    // enough for a row of values to sit beside its label, and never wider than
    // the window it is drawn in.
    constexpr float kPanelMaxWidth = 1040.0f;
    constexpr float kPanelMinWidth = 420.0f;
    constexpr float kPanelMargin = 32.0f;
    const float panel_width =
        std::clamp(vp->WorkSize.x - kPanelMargin * 2.0f, kPanelMinWidth,
                   kPanelMaxWidth);
    ImGui::SetCursorPos(ImVec2(kPanelMargin, kPanelMargin));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, rex::ui::ToImVec4(bd::ui::Theme::kPanel));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(20, 20));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 6.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(14, 7));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(10, 8));
    // Auto-height, but a page taller than the window scrolls rather than
    // running off the bottom of it.
    ImGui::SetNextWindowSizeConstraints(
        ImVec2(0, 0), ImVec2(FLT_MAX, vp->WorkSize.y - kPanelMargin * 2.0f));
    if (ImGui::BeginChild("##installer_panel", ImVec2(panel_width, 0),
                          ImGuiChildFlags_AutoResizeY |
                              ImGuiChildFlags_AlwaysUseWindowPadding,
                          ImGuiWindowFlags_NoSavedSettings)) {
      if (body_font_)
        ImGui::PushFont(body_font_);
      switch (page_) {
      case Page::Content:
        DrawContent();
        break;
      case Page::Options:
        DrawOptions();
        break;
      case Page::Installing:
        DrawInstalling();
        break;
      case Page::RebuildingIndex:
        DrawRebuildingIndex();
        break;
      case Page::Done:
        DrawDone();
        break;
      }
      if (body_font_)
        ImGui::PopFont();
    }
    ImGui::EndChild();
    ImGui::PopStyleVar(4);
    ImGui::PopStyleColor();
  }
  ImGui::End();
  return true;
}

// The way back sits at the far left, the way on at the far right, so the two
// edges of the panel are the two directions through it.
void InstallerWizard::DrawFooter() {
  ImGui::Dummy(ImVec2(0, 6));
  ImGui::Separator();
  ImGui::Spacing();

  if (!install_status_.empty()) {
    ImGui::TextColored(rex::ui::ToImVec4(bd::ui::Theme::kWarning), "%s", install_status_.c_str());
    ImGui::Spacing();
  }

  constexpr float kButtonWidth = 130.0f;
  constexpr float kGap = 8.0f;
  constexpr ImVec2 kButton(kButtonWidth, 0);

  // The first page has nothing to go back to, so its left edge is the way out
  // of the wizard instead.
  if (page_ == Page::Content) {
    if (ImGui::Button(I18N::Get().Text("installer.button.exit").c_str(),
                      kButton))
      Finish(false);
    ImGui::SameLine();
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() +
                         ImGui::GetContentRegionAvail().x - kButtonWidth);
    if (ImGui::Button(I18N::Get().Text("installer.button.next").c_str(),
                      kButton))
      page_ = Page::Options;
    return;
  }

  if (ImGui::Button(I18N::Get().Text("installer.button.back").c_str(), kButton))
    page_ = Page::Content;

  // Repair mode offers one more way on: an install whose discs still check out
  // can boot without copying anything.
  const int forward = repair_ ? 2 : 1;
  ImGui::SameLine();
  ImGui::SetCursorPosX(ImGui::GetCursorPosX() +
                       ImGui::GetContentRegionAvail().x -
                       forward * kButtonWidth - (forward - 1) * kGap);

  if (repair_) {
    if (ImGui::Button(I18N::Get().Text("installer.button.done").c_str(),
                      kButton))
      StartIndexRebuild();
    ImGui::SameLine(0, kGap);
  }
  ImGui::BeginDisabled(!InputsReady());
  if (ImGui::Button(I18N::Get()
                        .Text(repair_ ? "installer.button.repair"
                                      : "installer.button.install")
                        .c_str(),
                    kButton))
    StartInstall();
  ImGui::EndDisabled();
}

void InstallerWizard::InitDLCCatalog() {
  // Only <install>/dlc is needed here, so this derives it locally instead of
  // reaching for VFS::Get().Init(): that call also opens the access log and
  // prunes the user's detail_*.csv files, which at wizard time would run
  // against default settings, not the profile's, and do so on the UI thread.
  const auto paths =
      vfs::Paths::FromInstall(std::filesystem::absolute(install_dir_));
  auto &dlc = bd::vfs::VFS::Get().DLC();
  dlc.Init(paths.DLC());
  dlc.Reload();
}

void InstallerWizard::PickAndInstallDLC() {
  auto picked = REX_UI()->ShowFileDialog(
      {.title = I18N::Get().Text("installer.dialog.select_dlc"),
       .filters = {{I18N::Get().Text("installer.filter.dlc"), "*"}}});
  if (!picked || picked->empty())
    return;
  const std::filesystem::path file = picked->front();

  auto validation = bd::vfs::DLCCatalog::Validate(file);
  if (!validation.ok) {
    dlc_results_.push_back(
        {false, file.filename().string() + ": " + validation.error});
    return;
  }
  if (!bd::vfs::VFS::Get().DLC().Install(file)) {
    dlc_results_.push_back(
        {false, I18N::Get().Fmt("installer.dlc.install_failed",
                                validation.display_name)});
    return;
  }
  dlc_results_.push_back(
      {true, I18N::Get().Fmt("installer.dlc.added", validation.display_name)});
}

} // namespace bd::installer
