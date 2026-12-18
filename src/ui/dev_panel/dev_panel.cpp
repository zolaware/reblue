/**
 * @file    ui/dev_panel/dev_panel.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "ui/dev_panel/dev_panel.h"

#include <algorithm>
#include <format>
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include <imgui.h>
#include <rex/ui/style.h>
#include <rex/module.h>
#include <rex/ui/ui_system.h>

#include "core/cvar_table.h"
#include "engine/engine.h"
#include "ui/dev_panel/row_list.h"
#include "ui/dev_panel/skill_editor.h"

namespace bd::ui {

namespace {

using engine::LuaMods;
using engine::PanelSnapshot;

constexpr float kTextScale = 1.4f;
constexpr float kWindowFraction = 0.8f;
constexpr float kListFraction = 0.4f;

u64 FilesHash(const std::vector<engine::PanelFile> &files) {
  u64 hash = 14695981039346656037ull;
  for (const engine::PanelFile &file : files) {
    hash = (hash ^ file.id) * 1099511628211ull;
    hash = (hash ^ file.row) * 1099511628211ull;
    hash = (hash ^ std::hash<std::string>{}(file.text)) * 1099511628211ull;
  }
  return hash;
}

bool DevmodeOn() { return bd::cvars::Get().devmode.Get(); }

} // namespace

DevPanel::DevPanel(rex::ui::IUISystem &ui) : ui_(ui) {
  instance_ = this;
  rows_ = std::make_unique<RowList>();
  editor_ = std::make_unique<SkillEditor>([this] {
    std::set<u32> used;
    if (const engine::BrowseSnapshot *snapshot = rows_->Snapshot())
      for (const engine::MirrorRow &row : snapshot->rows)
        used.insert(row.id);
    if (const std::shared_ptr<const PanelSnapshot> panel =
            LuaMods::Get().Panel())
      for (const engine::PanelFile &file : panel->files)
        used.insert(file.id);
    return used;
  });
}

DevPanel::~DevPanel() {
  if (open_)
    engine::LuaMods::Get().SetBrowsing(false);
  if (instance_ == this)
    instance_ = nullptr;
}

void DevPanel::Init() {
  engine::ActionDispatch::Get().SetHandler(engine::Action::DevPanel, Toggle,
                                           DevmodeOn);
}

void DevPanel::Toggle() {
  REX_UI()->PostTask([] {
    if (DevPanel *panel = Get())
      panel->SetOpen(!panel->open_);
  });
}

void DevPanel::SetOpen(bool open) {
  if (open == open_)
    return;
  open_ = open;
  if (open) {
    pointer_ = std::make_unique<engine::HostPointerClaim>();
    keyboard_ = std::make_unique<engine::HostKeyboardClaim>();
    tab_.clear();
    filesHash_ = 0;
    editor_->Forget();
  } else {
    engine::HostKeyboardClaim::SetTyping(false);
    pointer_.reset();
    keyboard_.reset();
  }
  engine::LuaMods::Get().SetBrowsing(open);
  if (open)
    engine::LuaMods::Get().RequestPanelFiles();
  ui_.ShowOverlay(kName, open);
}

void DevPanel::Reset() {
  SetOpen(false);
  tab_.clear();
  rows_->Reset();
  editor_->Reset();
}

void DevPanel::SelectTab(std::string_view collection) {
  tab_ = collection;
  rows_->SetTab(collection == SkillEditor::kTab);
  editor_->Reset();
  engine::LuaMods::Get().RequestBrowse(collection);
  if (collection == SkillEditor::kTab)
    engine::LuaMods::Get().RequestPanelFiles();
}

void DevPanel::DrawBody() {
  rows_->Update(tab_);

  static const PanelSnapshot kNoPanel;
  const std::shared_ptr<const PanelSnapshot> panelHeld =
      engine::LuaMods::Get().Panel();
  const PanelSnapshot &panel = panelHeld ? *panelHeld : kNoPanel;
  const bool skill = tab_ == SkillEditor::kTab;
  if (skill) {
    const u64 hash = FilesHash(panel.files);
    if (hash != filesHash_) {
      filesHash_ = hash;
      rows_->Rebuild();
    }
  }

  if (ImGui::Button("Refresh")) {
    engine::LuaMods::Get().RequestBrowse(tab_);
    if (skill)
      engine::LuaMods::Get().RequestPanelFiles();
  }
  ImGui::SameLine();
  rows_->DrawFilter();

  const float height = std::max(
      ImGui::GetContentRegionAvail().y - ImGui::GetFrameHeightWithSpacing(),
      1.0f);
  const float width = ImGui::GetContentRegionAvail().x * kListFraction;
  rows_->Draw(width, height);
  ImGui::SameLine();
  if (skill)
    if (const RowList::Row *row = rows_->PopSelection())
      editor_->Select(row->number, row->file, panel);
  if (ImGui::BeginChild("##row", ImVec2(0.0f, height), ImGuiChildFlags_None)) {
    if (skill)
      editor_->Draw(panel, ImGui::GetContentRegionAvail().y);
    else
      rows_->DrawSelected(ImGui::GetContentRegionAvail().y);
  }
  ImGui::EndChild();
}

void DevPanel::DrawStatus() {
  ImGui::Separator();
  const bool devmode = bd::cvars::Get().devmode.Get();
  const engine::BrowseSnapshot *snapshot = rows_->Snapshot();
  const std::string &map = snapshot ? snapshot->map : std::string();
  const size_t rows = snapshot ? snapshot->rows.size() : 0;
  ImGui::TextUnformatted(
      std::format("devmode {}   map {}   rows {}", devmode ? "on" : "off",
                  map.empty() ? "none" : map, rows)
          .c_str());
}

bool DevPanel::Draw(ImGuiIO &io) {
  if (!open_)
    return true;
  if (!bd::cvars::Get().devmode.Get()) {
    SetOpen(false);
    return true;
  }
  if (io.DisplaySize.x <= 0.0f || io.DisplaySize.y <= 0.0f)
    return true;

  ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * kTextScale);
  ImGui::SetNextWindowSize(ImVec2(io.DisplaySize.x * kWindowFraction,
                                  io.DisplaySize.y * kWindowFraction),
                           ImGuiCond_FirstUseEver);
  ImGui::SetNextWindowPos(
      ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f),
      ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
  ImGui::SetNextWindowBgAlpha(ui_.GetStyle().metrics.window_alpha.panel);

  bool keepOpen = true;
  if (ImGui::Begin("dev panel", &keepOpen, ImGuiWindowFlags_NoSavedSettings)) {
    if (ImGui::BeginTabBar("##tabs", ImGuiTabBarFlags_FittingPolicyScroll)) {
      for (const std::string_view name : engine::LuaMods::BrowseNames()) {
        const std::string label(name);
        if (!ImGui::BeginTabItem(label.c_str()))
          continue;
        if (std::string_view(tab_) != name)
          SelectTab(name);
        DrawBody();
        ImGui::EndTabItem();
      }
      ImGui::EndTabBar();
    }
    DrawStatus();
  }
  ImGui::End();
  ImGui::PopFont();
  engine::HostKeyboardClaim::SetTyping(io.WantTextInput);

  if (!keepOpen)
    SetOpen(false);
  return true;
}

} // namespace bd::ui
