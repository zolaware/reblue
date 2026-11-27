/**
 * @file    installer/installer_wizard.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "core/cvar_table.h"
#include "installer/installer_wizard.h"

#include <imgui.h>
#include <imgui_internal.h>
#include <rex/platform/file.h>
#include <rex/ui/style.h>
#include <stb_image.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <span>
#include <functional>

#include "core/app_root.h"
#include "core/i18n.h"
#include "core/logging.h"
#include "core/settings.h"
#include "core/settings_model.h"
#include "embedded.h"
#include "installer/boot_languages.h"
#include "platform/platform.h"
#include "ui/ui.h"
#include "vfs/vfs.h"

namespace bd::installer {
namespace {
constexpr rex::ui::Color kDim = rex::ui::Color::FromRGBA(0.32f, 0.34f, 0.40f);
constexpr rex::ui::Color kPanelFill = rex::ui::Color::FromRGBA(0.049f, 0.039f, 0.122f, 0.86f);

const rex::ui::Style &UIStyle() { return bd::platform::UI()->GetStyle(); }

void Join(std::string &list, const char *item) {
  if (!list.empty())
    list += ", ";
  list += item;
}

constexpr const char *kRequiredLang = "us";

bool HasCode(const std::vector<std::string> &list, const std::string &code) {
  return std::find(list.begin(), list.end(), code) != list.end();
}

std::string UpperJoin(const std::vector<std::string> &codes) {
  std::string out;
  for (const auto &code : codes) {
    if (!out.empty())
      out += ", ";
    for (char ch : code)
      out += static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
  }
  return out;
}

std::string LanguageName(const std::string &code) {
  const std::string &name = i18n::Text("locale." + code);
  if (!name.empty() && name.front() != '#')
    return name;
  std::string upper;
  for (char ch : code)
    upper += static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
  return upper;
}

// Pushed only while the wizard draws, so other overlays keep the default font.
ImFont *g_body_font = nullptr;
ImFont *g_title_font = nullptr;
ImFont *g_path_font = nullptr;
} // namespace

void InitInstallerFonts(ImFontAtlas *atlas) {
  ImFontConfig cfg;
  cfg.FontDataOwnedByAtlas = false; // blob is static, imgui must not free it
  cfg.OversampleH = 2;
  cfg.OversampleV = 2;

  auto load = [&](float px) {
    constexpr auto kFont = bd::Embedded("fonts/HelveticaNeueRoman.otf");
    return atlas->AddFontFromMemoryTTF(const_cast<u8 *>(kFont.data),
                                       static_cast<int>(kFont.size),
                                       px, &cfg);
  };
  g_body_font = load(18.0f);
  g_title_font = load(40.0f);
  g_path_font = load(13.0f);
  if (!g_body_font) {
    REXBD_WARN(
        "Failed to load installer body font, wizard will use drawer default");
  }
}

InstallerWizard::InstallerWizard(
    const std::filesystem::path &default_install_dir, bool repair,
    const InstallConfig *existing, CompletionCallback on_done)
    : on_done_(std::move(on_done)),
      repair_(repair), install_dir_(default_install_dir) {
  // No engine yet, so this resolves to the bd_language cvar or the OS language.
  i18n::SyncLocale();

  update_check_ = bd::cvars::Get().update_check.Get();

  if (existing) {
    for (int i = 0; i < kDiscCount; ++i)
      discs_[i].fingerprint = existing->iso_fingerprints[i];
    connector_ = existing->connector;
  }
  picked_dir_ = install_dir_;
  portable_allowed_ = !repair_ && !rex::platform::IsPackagedApp() &&
                      rex::platform::IsDirectoryWritable(
                          rex::platform::GetExecutableFolder());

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

  REXBD_INFO("InstallerWizard: finished, completed={}", completed);

  auto cb = on_done_;
  const WizardChoices choices = choices_;
  bd::platform::UI()->PostTask(
      [cb, completed, cfg, choices]() { cb(completed, cfg, choices); });
}

void InstallerWizard::AddSource(const std::filesystem::path &file) {
  auto image = DiscImage::Open(file);
  if (!image) {
    sources_status_ = i18n::Text("installer.status.bad_image");
    return;
  }

  std::string carried;
  std::string added;
  for (int i = 0; i < kDiscCount; ++i) {
    auto *root = image->Root(i + 1);
    if (!root)
      continue;
    Join(carried, kDiscLabels[i]);
    if (discs_[i].Filled())
      continue;
    discs_[i].source = file;
    discs_[i].fingerprint = DiscFingerprint(
        image->ContentSize(), image->container(), *root, i + 1);
    discs_[i].languages = BootLanguages::FromDisc(image->container(), *root);
    Join(added, kDiscLabels[i]);
  }
  RefreshLanguageChoices();

  if (carried.empty())
    sources_status_ = i18n::Text("installer.status.not_blue_dragon");
  else if (added.empty())
    sources_status_ = i18n::Fmt("installer.status.already_added", carried);
  else
    sources_status_ = i18n::Fmt("installer.status.added", added);
}

void InstallerWizard::RemoveSource(int index) {
  const std::filesystem::path file = discs_[index].source;
  for (auto &slot : discs_) {
    if (slot.source == file)
      slot = {};
  }
  RefreshLanguageChoices();
  sources_status_.clear();
}

void InstallerWizard::RefreshLanguageChoices() {
  BootLanguages merged;
  for (const auto &slot : discs_) {
    if (slot.Filled())
      merged.Add(slot.languages, slot.languages.All());
  }
  disc_langs_ = merged;

  std::vector<LanguageChoice> rebuilt;
  for (const auto &code : disc_langs_.All()) {
    const bool on_text = HasCode(disc_langs_.Text(), code);
    const bool on_voice = HasCode(disc_langs_.Voice(), code);
    LanguageChoice choice{code, on_text, on_voice};
    for (const auto &old : lang_picks_) {
      if (old.code != code)
        continue;
      choice.text = on_text && old.text;
      choice.voice = on_voice && old.voice;
      break;
    }
    if (code == kRequiredLang) {
      choice.text = on_text;
      choice.voice = on_voice;
    }
    rebuilt.push_back(std::move(choice));
  }
  std::stable_partition(
      rebuilt.begin(), rebuilt.end(),
      [](const LanguageChoice &choice) { return choice.code == kRequiredLang; });
  lang_picks_ = std::move(rebuilt);
}

InstallSelection InstallerWizard::BuildSelection() const {
  InstallSelection selection;
  if (!repair_) {
    selection.languages = lang_picks_;
    selection.movies = movies_;
    return selection;
  }

  const auto game = std::filesystem::absolute(install_dir_) / "game";
  const BootLanguages installed = BootLanguages::FromFile(game / "bd_boot.ini");
  for (const auto &code : installed.All()) {
    selection.languages.push_back({code, HasCode(installed.Text(), code),
                                   HasCode(installed.Voice(), code)});
  }
  std::error_code ec;
  selection.movies = std::filesystem::is_directory(game / "movie", ec);
  return selection;
}

bool InstallerWizard::AllDiscsFilled() const {
  return std::all_of(discs_.begin(), discs_.end(),
                     [](const DiscSlot &s) { return s.Filled(); });
}

bool InstallerWizard::InputsReady() const {
  return AllDiscsFilled() && !install_dir_.empty();
}

void InstallerWizard::PickSource() {
  auto picked = bd::platform::UI()->ShowFileDialog(
      {.title = i18n::Text("installer.dialog.select_source"),
       .filters = {{i18n::Text("installer.filter.any"), "*"},
                   {i18n::Text("installer.filter.iso"), "iso"}}});
  if (!picked || picked->empty())
    return;
  AddSource(picked->front());
}

void InstallerWizard::PickInstallDir() {
  auto picked = bd::platform::UI()->ShowFileDialog(
      {.mode = rex::ui::FileDialogConfig::Mode::kOpenFolder,
       .title = i18n::Text("installer.dialog.select_folder")});
  if (!picked || picked->empty())
    return;
  install_dir_ = picked->front();
  picked_dir_ = install_dir_;
  install_status_.clear();
  // The store lives under the install root, so the picker has to follow it.
  InitDLCCatalog();
}

void InstallerWizard::SetPortable(bool portable) {
  const bool was_portable = connector_ == InstallConnector::kPortableFile;
  if (portable == was_portable)
    return;
  if (portable) {
    picked_dir_ = install_dir_;
    install_dir_ = rex::platform::GetExecutableFolder();
    connector_ = InstallConnector::kPortableFile;
  } else {
    install_dir_ = picked_dir_;
    connector_ = kPlatformConnector;
  }
  install_status_.clear();
  InitDLCCatalog();
}

void InstallerWizard::StartInstall() {
  progress_.files_done.store(0);
  progress_.files_total.store(0);
  progress_.bytes_done.store(0);
  progress_.bytes_total.store(0);
  progress_.complete.store(false);
  progress_.failed.store(false);
  progress_.canceled.store(false);
  progress_.SetCurrentFile("");
  progress_.SetError("");
  done_message_.clear();
  done_success_ = false;
  install_status_.clear();
  page_ = Page::Installing;

  const auto abs_install = std::filesystem::absolute(install_dir_);
  const auto abs_game = abs_install / "game";
  const auto abs_user = abs_install / "user";
  REXBD_INFO("InstallerWizard: install root -> '{}'", abs_install.string());
  REXBD_INFO("InstallerWizard:   game data  -> '{}'", abs_game.string());
  REXBD_INFO("InstallerWizard:   user data  -> '{}'", abs_user.string());

  std::error_code ec;
  std::filesystem::create_directories(abs_user / "dlc", ec);
  if (ec) {
    REXBD_WARN("InstallerWizard: could not create user/dlc dir '{}': {}",
            (abs_user / "dlc").string(), ec.message());
  }

  std::array<std::filesystem::path, kDiscCount> sources;
  for (int i = 0; i < kDiscCount; ++i)
    sources[i] = discs_[i].source;
  try {
    install_thread_ = Installer::RunAsync(sources, abs_game, repair_,
                                          BuildSelection(), progress_);
  } catch (const std::system_error &e) {
    REXBD_ERROR("Installer::RunAsync failed to spawn worker: {}", e.what());
    progress_.SetError(i18n::Fmt("installer.error.spawn", e.what()));
    progress_.failed.store(true);
    progress_.complete.store(true);
  }
}

void InstallerWizard::StartIndexRebuild() {
  const auto game_root = std::filesystem::absolute(install_dir_) / "game";
  const auto cache_root = bd::CacheRootFor(game_root.parent_path());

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
    ImGui::PushStyleColor(ImGuiCol_ChildBg, rex::ui::ToImVec4(kPanelFill));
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
      if (g_body_font)
        ImGui::PushFont(g_body_font);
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
      if (g_body_font)
        ImGui::PopFont();
    }
    ImGui::EndChild();
    ImGui::PopStyleVar(4);
    ImGui::PopStyleColor();
  }
  ImGui::End();
  return true;
}

namespace {
void DrawTitle(const char *text) {
  if (g_title_font)
    ImGui::PushFont(g_title_font);
  ImGui::TextUnformatted(text);
  if (g_title_font)
    ImGui::PopFont();
}

void SectionHeader(const char *text) {
  ImGui::TextUnformatted(text);
  ImGui::Separator();
  ImGui::Spacing();
}

void DrawSpinner() {
  constexpr float kRadius = 9.0f;
  const ImVec2 pos = ImGui::GetCursorScreenPos();
  const ImVec2 center(pos.x + kRadius, pos.y + kRadius);
  const float t = static_cast<float>(ImGui::GetTime());
  auto *draw_list = ImGui::GetWindowDrawList();
  draw_list->PathArcTo(center, kRadius, t * 6.0f, t * 6.0f + 4.0f, 20);
  draw_list->PathStroke(rex::ui::ToImU32(UIStyle().palette.highlight), 0,
                        3.0f);
  ImGui::Dummy(ImVec2(kRadius * 2.0f, kRadius * 2.0f));
}

void Light(bool on) {
  const float h = ImGui::GetFrameHeight();
  const ImVec2 p = ImGui::GetCursorScreenPos();
  ImGui::GetWindowDrawList()->AddCircleFilled(
      ImVec2(p.x + h * 0.5f, p.y + h * 0.5f), h * 0.22f,
      rex::ui::ToImU32(on ? bd::ui::Theme::kSuccess : kDim));
  ImGui::Dummy(ImVec2(h, h));
}

void FilenameCell(const std::filesystem::path &path) {
  if (path.empty()) {
    ImGui::TextDisabled("%s", i18n::Text("installer.status.not_selected").c_str());
    return;
  }
  ImGui::TextUnformatted(path.filename().string().c_str());
  if (ImGui::IsItemHovered()) {
    ImGui::SetTooltip("%s", path.string().c_str());
  }
}

void DirectoryRow(const char *heading, const char *sublabel,
                  const std::filesystem::path &path, const char *id,
                  const std::function<void()> &on_change) {
  ImGui::PushID(id);
  // Align text baseline to the Change button so the row reads as one line.
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted(heading);
  ImGui::SameLine();
  ImGui::PushStyleColor(ImGuiCol_Text, rex::ui::ToImVec4(rex::ui::colors::kWhite.WithAlpha(0.55f)));
  ImGui::TextUnformatted(sublabel);
  ImGui::PopStyleColor();
  ImGui::SameLine();
  if (ImGui::Button(i18n::Text("installer.button.change").c_str()))
    on_change();

  if (g_path_font)
    ImGui::PushFont(g_path_font);
  ImGui::Indent(12.0f);
  if (path.empty()) {
    ImGui::TextDisabled("%s", i18n::Text("installer.status.not_selected").c_str());
  } else {
    ImGui::TextWrapped("%s", path.string().c_str());
  }
  ImGui::Unindent(12.0f);
  if (g_path_font)
    ImGui::PopFont();
  ImGui::PopID();
}

// The label column on the Options page. Wide enough for the longest row label
// the catalog carries, so every value strip on the page starts at one x.
constexpr float kLabelColumn = 190.0f;

bool BeginRows(const char *id) {
  if (!ImGui::BeginTable(id, 2, ImGuiTableFlags_SizingFixedFit))
    return false;
  ImGui::TableSetupColumn("##label", ImGuiTableColumnFlags_WidthFixed,
                          kLabelColumn);
  ImGui::TableSetupColumn("##value", ImGuiTableColumnFlags_WidthStretch);
  return true;
}

// The width every row's dropdown gets, off the longest value any of them
// offers. Uniform, so the page reads as one column of controls.
constexpr float kValueWidth = 200.0f;

// One Options row: its label, then its values in a dropdown. Whether the
// config model drives the row or the wizard holds the value itself is the
// caller's business, so both line up.
void OptionRow(const char *label, int count, int selected,
               const std::function<std::string(int)> &text,
               const std::function<bool(int)> &disabled,
               const std::function<void(int)> &pick) {
  if (count <= 0)
    return;
  // Rows share value names ("Auto" is both a resolution and an aspect ratio),
  // so the row's own label is what keeps their widgets distinct.
  ImGui::PushID(label);
  ImGui::TableNextRow();
  ImGui::TableSetColumnIndex(0);
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted(label);
  ImGui::TableSetColumnIndex(1);

  const std::string current =
      selected >= 0 && selected < count ? text(selected) : std::string();
  ImGui::SetNextItemWidth(kValueWidth);
  if (ImGui::BeginCombo("##value", current.c_str())) {
    for (int i = 0; i < count; ++i) {
      ImGui::PushID(i);
      ImGui::BeginDisabled(disabled && disabled(i));
      if (ImGui::Selectable(text(i).c_str(), i == selected))
        pick(i);
      ImGui::EndDisabled();
      if (i == selected)
        ImGui::SetItemDefaultFocus();
      ImGui::PopID();
    }
    ImGui::EndCombo();
  }
  ImGui::PopID();
}
} // namespace

void InstallerWizard::DrawContent() {
  DrawTitle(
      i18n::Text(repair_ ? "installer.title.repair" : "installer.title.main")
          .c_str());
  ImGui::Spacing();

  if (repair_) {
    ImGui::TextWrapped("%s", i18n::Text("installer.repair_notice").c_str());
    ImGui::Spacing();
  }

  DrawDiscs();

  if (!repair_) {
    ImGui::Dummy(ImVec2(0, 10));
    DrawLanguages();
  }

  ImGui::Dummy(ImVec2(0, 10));
  SectionHeader(i18n::Text("installer.section.install_dir").c_str());
  if (!repair_)
    DrawInstallMode();
  if (connector_ == InstallConnector::kPortableFile) {
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(i18n::Text("installer.install_location").c_str());
    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_Text, rex::ui::ToImVec4(rex::ui::colors::kWhite.WithAlpha(0.55f)));
    ImGui::TextUnformatted(
        i18n::Text(repair_ ? "installer.hint.existing"
                           : "installer.hint.portable")
            .c_str());
    ImGui::PopStyleColor();
    if (g_path_font)
      ImGui::PushFont(g_path_font);
    ImGui::Indent(12.0f);
    ImGui::TextWrapped("%s", install_dir_.string().c_str());
    ImGui::Unindent(12.0f);
    if (g_path_font)
      ImGui::PopFont();
  } else {
    DirectoryRow(
        i18n::Text("installer.install_location").c_str(),
        i18n::Text(repair_ ? "installer.hint.existing" : "installer.hint.space")
            .c_str(),
        install_dir_, "install_dir", [this]() { PickInstallDir(); });
  }

  ImGui::Dummy(ImVec2(0, 10));
  DrawDLCSection();
  DrawFooter();
}

void InstallerWizard::DrawDiscs() {
  SectionHeader(i18n::Text("installer.section.sources").c_str());

  const std::string remove_label = i18n::Text("installer.dlc.remove");
  const float remove_width = ImGui::CalcTextSize(remove_label.c_str()).x +
                             ImGui::GetStyle().FramePadding.x * 2.0f + 16.0f;

  const ImGuiTableFlags flags =
      ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_NoBordersInBody;
  if (ImGui::BeginTable("##sources", 4, flags)) {
    ImGui::TableSetupColumn("##light", ImGuiTableColumnFlags_WidthFixed,
                            ImGui::GetFrameHeight());
    ImGui::TableSetupColumn("##disc", ImGuiTableColumnFlags_WidthFixed, 70.0f);
    ImGui::TableSetupColumn("##file", ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableSetupColumn("##remove", ImGuiTableColumnFlags_WidthFixed,
                            remove_width);

    for (int i = 0; i < kDiscCount; ++i) {
      ImGui::PushID(i);
      ImGui::TableNextRow();

      ImGui::TableSetColumnIndex(0);
      Light(discs_[i].Filled());

      ImGui::TableSetColumnIndex(1);
      ImGui::AlignTextToFramePadding();
      ImGui::TextUnformatted(kDiscLabels[i]);

      ImGui::TableSetColumnIndex(2);
      ImGui::AlignTextToFramePadding();
      FilenameCell(discs_[i].source);

      ImGui::TableSetColumnIndex(3);
      if (discs_[i].Filled() &&
          ImGui::Button(remove_label.c_str(), ImVec2(remove_width, 0)))
        RemoveSource(i);

      ImGui::PopID();
    }
    ImGui::EndTable();
  }

  ImGui::Spacing();
  ImGui::BeginDisabled(AllDiscsFilled());
  if (ImGui::Button(i18n::Text("installer.button.add_source").c_str(), ImVec2(0, 0)))
    PickSource();
  ImGui::EndDisabled();
  if (!sources_status_.empty()) {
    ImGui::SameLine(0, 12);
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(rex::ui::ToImVec4(bd::ui::Theme::kWarning), "%s", sources_status_.c_str());
  }
}

void InstallerWizard::DrawLanguages() {
  SectionHeader(i18n::Text("installer.section.languages").c_str());

  if (lang_picks_.empty()) {
    ImGui::TextDisabled("%s", i18n::Text("installer.language.none").c_str());
    return;
  }

  const std::string text_label = i18n::Text("installer.language.text");
  const float text_width = ImGui::GetFrameHeight() +
                           ImGui::GetStyle().ItemInnerSpacing.x +
                           ImGui::CalcTextSize(text_label.c_str()).x + 16.0f;
  const std::string voice_label = i18n::Text("installer.language.voice");
  const float voice_width = ImGui::GetFrameHeight() +
                            ImGui::GetStyle().ItemInnerSpacing.x +
                            ImGui::CalcTextSize(voice_label.c_str()).x + 16.0f;

  ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(0, 5));
  if (ImGui::BeginTable("##languages", 3,
                        ImGuiTableFlags_SizingFixedFit |
                            ImGuiTableFlags_NoBordersInBody)) {
    ImGui::TableSetupColumn("##name", ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableSetupColumn("##text", ImGuiTableColumnFlags_WidthFixed,
                            text_width);
    ImGui::TableSetupColumn("##voice", ImGuiTableColumnFlags_WidthFixed,
                            voice_width);

    for (size_t i = 0; i < lang_picks_.size(); ++i) {
      LanguageChoice &pick = lang_picks_[i];
      const bool locked = pick.code == kRequiredLang;
      ImGui::PushID(static_cast<int>(i));
      ImGui::TableNextRow();

      ImGui::TableSetColumnIndex(0);
      ImGui::AlignTextToFramePadding();
      ImGui::TextUnformatted(LanguageName(pick.code).c_str());

      ImGui::BeginDisabled(locked);
      ImGui::TableSetColumnIndex(1);
      if (HasCode(disc_langs_.Text(), pick.code))
        ImGui::Checkbox(text_label.c_str(),&pick.text);

      ImGui::TableSetColumnIndex(2);
      if (HasCode(disc_langs_.Voice(), pick.code))
        ImGui::Checkbox(voice_label.c_str(),&pick.voice);
      ImGui::EndDisabled();

      ImGui::PopID();
    }
    ImGui::EndTable();
  }
  ImGui::PopStyleVar();

  ImGui::Spacing();
  const std::string voices = UpperJoin(disc_langs_.Voice());
  const std::string movies_label =
      voices.empty() ? i18n::Text("installer.language.movies")
                     : i18n::Fmt("installer.language.movies_of", voices);
  ImGui::Checkbox(movies_label.c_str(), &movies_);
}

void InstallerWizard::DrawInstallMode() {
  const bool portable = connector_ == InstallConnector::kPortableFile;
  if (ImGui::RadioButton(i18n::Text("installer.mode.installed").c_str(), !portable))
    SetPortable(false);
  ImGui::SameLine(0, 24);
  ImGui::BeginDisabled(!portable_allowed_);
  if (ImGui::RadioButton(i18n::Text("installer.mode.portable").c_str(), portable))
    SetPortable(true);
  ImGui::EndDisabled();
  if (!portable_allowed_) {
    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_Text, rex::ui::ToImVec4(rex::ui::colors::kWhite.WithAlpha(0.55f)));
    ImGui::TextUnformatted(i18n::Text(rex::platform::IsPackagedApp()
                                          ? "installer.hint.portable_packaged"
                                          : "installer.hint.portable_readonly")
                               .c_str());
    ImGui::PopStyleColor();
  }
}

void InstallerWizard::DrawOptions() {
  DrawTitle(i18n::Text("installer.title.options").c_str());
  ImGui::Spacing();

  SectionHeader(i18n::Text("installer.section.display").c_str());
  if (BeginRows("##display_rows")) {
    DrawSettingRow(SettingsPage::Display,
                   "settings.display.display_mode.label");
    DrawSettingRow(SettingsPage::Display, "settings.display.resolution.label");
    DrawSettingRow(SettingsPage::Display, "settings.display.window_size.label");
    DrawSettingRow(SettingsPage::Display,
                   "settings.display.aspect_ratio.label");
    ImGui::EndTable();
  }

  ImGui::Dummy(ImVec2(0, 6));
  SectionHeader(i18n::Text("installer.section.graphics").c_str());
  if (BeginRows("##graphics_rows")) {
    DrawSettingRow(SettingsPage::Graphics,
                   "settings.graphics.quality_preset.label");
    DrawSettingRow(SettingsPage::Graphics, "settings.graphics.msaa.label");
    DrawSettingRow(SettingsPage::Graphics,
                   "settings.graphics.supersampling.label");
    ImGui::EndTable();
  }

  ImGui::Dummy(ImVec2(0, 6));
  DrawPreferences();
  DrawFooter();
}

void InstallerWizard::DrawSettingRow(SettingsPage page, const char *label) {
  const int row = bd::SettingsFindRow(page, label);
  if (row < 0)
    return;
  OptionRow(
      bd::SettingsLabel(page, row).c_str(), bd::SettingsOptionCount(page, row),
      bd::SettingsSelectedOption(page, row),
      [page, row](int i) { return bd::SettingsOptionText(page, row, i); },
      [page, row](int i) { return bd::SettingsOptionDisabled(page, row, i); },
      [this, page, row, label](int i) {
        if (bd::SetSelectedOption(page, row, i))
          RecordPick(page, label, i);
      });
}

void InstallerWizard::RecordPick(SettingsPage page, const char *label,
                                 int option) {
  // One entry per row, appended where the newest pick is: a preset writes the
  // rows below it, so replaying in the order they were picked is what keeps a
  // later choice from being undone by an earlier one.
  std::erase_if(choices_.settings, [&](const SettingPick &p) {
    return p.page == page && std::strcmp(p.label, label) == 0;
  });
  choices_.settings.push_back({page, label, option});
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
    if (ImGui::Button(i18n::Text("installer.button.exit").c_str(), kButton))
      Finish(false);
    ImGui::SameLine();
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() +
                         ImGui::GetContentRegionAvail().x - kButtonWidth);
    if (ImGui::Button(i18n::Text("installer.button.next").c_str(), kButton))
      page_ = Page::Options;
    return;
  }

  if (ImGui::Button(i18n::Text("installer.button.back").c_str(), kButton))
    page_ = Page::Content;

  // Repair mode offers one more way on: an install whose discs still check out
  // can boot without copying anything.
  const int forward = repair_ ? 2 : 1;
  ImGui::SameLine();
  ImGui::SetCursorPosX(ImGui::GetCursorPosX() +
                       ImGui::GetContentRegionAvail().x -
                       forward * kButtonWidth - (forward - 1) * kGap);

  if (repair_) {
    if (ImGui::Button(i18n::Text("installer.button.done").c_str(), kButton))
      StartIndexRebuild();
    ImGui::SameLine(0, kGap);
  }
  ImGui::BeginDisabled(!InputsReady());
  if (ImGui::Button(i18n::Text(repair_ ? "installer.button.repair"
                                       : "installer.button.install")
                        .c_str(),
                    kButton))
    StartInstall();
  ImGui::EndDisabled();
}

void InstallerWizard::DrawDLCSection() {
  SectionHeader(i18n::Text("installer.section.dlc").c_str());

  auto &dlc = bd::vfs::VFS::Get().DLC();
  const size_t count = dlc.Count();
  if (count == 0) {
    ImGui::TextDisabled("%s", i18n::Text("installer.dlc.none").c_str());
  } else {
    const std::string remove_label = i18n::Text("installer.dlc.remove");
    const float remove_width = ImGui::CalcTextSize(remove_label.c_str()).x +
                               ImGui::GetStyle().FramePadding.x * 2.0f + 16.0f;

    // A checkbox against a name says what the column headings used to, so the
    // rows carry nothing over them.
    ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(0, 5));
    if (ImGui::BeginTable("##dlc", 3,
                          ImGuiTableFlags_SizingFixedFit |
                              ImGuiTableFlags_NoBordersInBody)) {
      ImGui::TableSetupColumn("##on", ImGuiTableColumnFlags_WidthFixed,
                              ImGui::GetFrameHeight());
      ImGui::TableSetupColumn("##name", ImGuiTableColumnFlags_WidthStretch);
      ImGui::TableSetupColumn("##remove", ImGuiTableColumnFlags_WidthFixed,
                              remove_width);

      for (size_t i = 0; i < count; ++i) {
        ImGui::PushID(static_cast<int>(i));
        ImGui::TableNextRow();

        ImGui::TableSetColumnIndex(0);
        bool enabled = dlc.IsEnabled(i);
        if (ImGui::Checkbox("##enabled", &enabled))
          dlc.SetEnabled(i, enabled);

        ImGui::TableSetColumnIndex(1);
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(dlc.At(i).display_name.c_str());

        ImGui::TableSetColumnIndex(2);
        if (ImGui::Button(remove_label.c_str(), ImVec2(remove_width, 0))) {
          const std::string name = dlc.At(i).display_name;
          dlc.Remove(i);
          dlc.Reload();
          dlc_results_.push_back(
              {true, i18n::Fmt("installer.dlc.removed", name)});
          ImGui::PopID();
          break;
        }

        ImGui::PopID();
      }
      ImGui::EndTable();
    }
    ImGui::PopStyleVar();
  }

  ImGui::Spacing();
  if (ImGui::Button(i18n::Text("installer.dlc.add_file").c_str(), ImVec2(UIStyle().metrics.value_width, 0)))
    PickAndInstallDLC();

  if (!dlc_results_.empty()) {
    ImGui::Spacing();
    for (const auto &r : dlc_results_) {
      const ImVec4 col = rex::ui::ToImVec4(r.ok ? bd::ui::Theme::kSuccess
                                                : bd::ui::Theme::kError);
      ImGui::TextColored(col, "%s", r.message.c_str());
    }
  }
}

// The URL sits under the checkbox so a person turning this on can see where
// the build is about to call.
void InstallerWizard::DrawPreferences() {
  SectionHeader(i18n::Text("installer.section.preferences").c_str());

  if (ImGui::Checkbox(i18n::Text("installer.update_check").c_str(), &update_check_)) {
    choices_.update_check = update_check_;
    if (auto set = bd::cvars::Get().update_check.Set(rex::SettingLayer::kRuntime,
                                                     update_check_);
        !set)
      REXBD_WARN("update check choice not applied: {}", set.error().message);
  }

  // A build with no endpoint compiled in has nothing to show, and an empty
  // TextDisabled still takes a line and its spacing.
  if (const std::string &url = bd::GetUpdateURL(); !url.empty()) {
    if (g_path_font)
      ImGui::PushFont(g_path_font);
    ImGui::Indent(12.0f);
    ImGui::TextDisabled("%s", url.c_str());
    ImGui::Unindent(12.0f);
    if (g_path_font)
      ImGui::PopFont();
  }

#if defined(_WIN32)
  if (ImGui::Checkbox(i18n::Text("installer.option.shortcut").c_str(), &create_shortcut_))
    choices_.create_shortcut = create_shortcut_;
#endif
  if (repair_) {
    if (ImGui::Checkbox(i18n::Text("installer.option.reset_config").c_str(), &reset_config_))
      choices_.reset_config = reset_config_;
  }
}

void InstallerWizard::DrawInstalling() {
  DrawTitle(i18n::Text(repair_ ? "installer.progress.repairing"
                               : "installer.progress.installing")
                .c_str());
  ImGui::Spacing();

  size_t total_bytes = progress_.bytes_total.load();
  size_t done_bytes = progress_.bytes_done.load();
  float fraction = total_bytes == 0 ? 0.0f
                                    : static_cast<float>(done_bytes) /
                                          static_cast<float>(total_bytes);
  ImGui::ProgressBar(fraction, ImVec2(-FLT_MIN, 0), nullptr);

  auto format_bytes = [](size_t bytes) {
    constexpr double kGiB = 1024.0 * 1024.0 * 1024.0;
    constexpr double kMiB = 1024.0 * 1024.0;
    char buf[32];
    double b = static_cast<double>(bytes);
    if (b >= kGiB) {
      std::snprintf(buf, sizeof(buf), "%.2f GiB", b / kGiB);
    } else {
      std::snprintf(buf, sizeof(buf), "%.1f MiB", b / kMiB);
    }
    return std::string(buf);
  };
  ImGui::Text("%s / %s", format_bytes(done_bytes).c_str(),
              format_bytes(total_bytes).c_str());

  auto current = progress_.GetCurrentFile();
  if (!current.empty())
    ImGui::Text("%s", i18n::Fmt("installer.progress.current", current).c_str());

  ImGui::Spacing();
  if (ImGui::Button(i18n::Text("installer.button.cancel").c_str(), ImVec2(UIStyle().metrics.button_width, 0))) {
    progress_.canceled.store(true);
  }

  if (progress_.complete.load()) {
    if (install_thread_.joinable())
      install_thread_.join();
    if (progress_.canceled.load()) {
      install_status_ = i18n::Text("installer.canceled_notice");
      // Back to the page the Install button is on, not to the first one.
      page_ = Page::Options;
    } else if (progress_.failed.load()) {
      done_success_ = false;
      done_message_ = i18n::Fmt("installer.done.failed", progress_.GetError());
      page_ = Page::Done;
    } else {
      done_success_ = true;
      done_message_ = i18n::Text(repair_ ? "installer.done.repair_complete"
                                         : "installer.done.complete");
      page_ = Page::Done;
    }
  }
}

void InstallerWizard::DrawRebuildingIndex() {
  DrawTitle(i18n::Text("installer.progress.rebuilding_index").c_str());
  ImGui::Spacing();
  DrawSpinner();

  if (index_rebuild_done_.load()) {
    if (index_rebuild_thread_.joinable())
      index_rebuild_thread_.join();
    Finish(true);
  }
}

void InstallerWizard::DrawDone() {
  DrawTitle(i18n::Text(done_success_ ? "installer.done.title"
                                     : "installer.done.stopped")
                .c_str());
  ImGui::Spacing();
  ImGui::TextWrapped("%s", done_message_.c_str());
  ImGui::Spacing();
  if (done_success_) {
    if (ImGui::Button(i18n::Text("installer.button.continue").c_str(), ImVec2(UIStyle().metrics.button_width, 0)))
      Finish(true);
  } else {
    if (ImGui::Button(i18n::Text("installer.button.quit").c_str(), ImVec2(UIStyle().metrics.button_width, 0)))
      Finish(false);
  }
}

void InstallerWizard::InitDLCCatalog() {
  // Only <install>/dlc is needed here, so this derives it locally instead of
  // reaching for VFS::Get().Init(): that call also opens the access log and
  // prunes the user's detail_*.csv files, which at wizard time would run
  // against default settings, not the profile's, and do so on the UI thread.
  const bd::vfs::Paths paths(std::filesystem::absolute(install_dir_) / "game",
                             {});
  auto &dlc = bd::vfs::VFS::Get().DLC();
  dlc.Init(paths.DLC());
  dlc.Reload();
}

void InstallerWizard::PickAndInstallDLC() {
  auto picked = bd::platform::UI()->ShowFileDialog(
      {.title = i18n::Text("installer.dialog.select_dlc"),
       .filters = {{i18n::Text("installer.filter.dlc"), "*"}}});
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
    dlc_results_.push_back({false, i18n::Fmt("installer.dlc.install_failed",
                                             validation.display_name)});
    return;
  }
  dlc_results_.push_back(
      {true, i18n::Fmt("installer.dlc.added", validation.display_name)});
}

} // namespace bd::installer
