/**
 * @file    ui/dev_panel/dev_panel.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "ui/dev_panel/dev_panel.h"

#include <algorithm>
#include <array>
#include <format>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include <imgui.h>
#include <rex/string/text.h>
#include <rex/ui/style.h>
#include <rex/module.h>
#include <rex/ui/ui_system.h>

#include "core/cvar_table.h"
#include "engine/engine.h"
#include "ui/dev_panel/row_list.h"
#include "ui/dev_panel/skill_editor.h"
#include "ui/dev_panel/widgets.h"

namespace bd::ui {

namespace {

using engine::LuaMods;
using engine::PanelSnapshot;

constexpr float kTextScale = 1.4f;
constexpr float kWindowFraction = 0.8f;
constexpr float kListFraction = 0.4f;

constexpr f32 kRadiansPerDegree = 0.017453292f;
constexpr float kSearchFilterWidth = 320.0f;
constexpr float kStepInputWidth = 200.0f;
constexpr float kStepMin = 0.01f;
constexpr float kFastStepScale = 10.0f;
constexpr f32 kSizeMin = 0.1f;
constexpr f32 kSizeMax = 1000.0f;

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

std::string CSVCell(f32 value) {
  std::string text = std::format("{:.3f}", value);
  text.erase(text.find_last_not_of('0') + 1);
  if (text.back() == '.')
    text.pop_back();
  return text == "-0" ? "0" : text;
}

std::string CSVCells(const engine::SearchPointShape &shape) {
  return std::format("{},{},{},{},{},{},{}", CSVCell(shape.position[0]),
                     CSVCell(shape.position[1]), CSVCell(shape.position[2]),
                     CSVCell(shape.yaw / kRadiansPerDegree),
                     CSVCell(shape.size[0]), CSVCell(shape.size[1]),
                     CSVCell(shape.size[2]));
}

} // namespace

class SearchPointsTab {
public:
  static constexpr std::string_view kTab = "search points";

  void Reset();
  void Draw(float height);

private:
  void DrawList(const engine::SearchPointsSnapshot &snapshot, float width,
                float height);
  void DrawPoint(const engine::LiveSearchPoint &point, bool hasLeader);
  void DrawShape(const engine::LiveSearchPoint &point);
  bool Input(const char *label, float &value, const char *format,
             bool &typing);

  std::array<char, kFilterCapacity> filter_{};
  u64 selected_ = 0; // task UID, 0 for none
  bool loaded_ = false;
  engine::SearchPointShape edit_;
  float step_ = 1.0f;

  // The point a typed value waits for until its field is left.
  u32 pendingTask_ = 0;
  u64 pendingUid_ = 0;
};

void SearchPointsTab::Reset() {
  selected_ = 0;
  loaded_ = false;
  pendingUid_ = 0;
}

void SearchPointsTab::Draw(float height) {
  const float top = ImGui::GetCursorPosY();
  engine::Gimmicks &gimmicks = engine::Gimmicks::Get();
  gimmicks.RequestSearchPoints();
  const std::shared_ptr<const engine::SearchPointsSnapshot> snapshot =
      gimmicks.SearchPoints();
  if (!snapshot) {
    ImGui::TextDisabled("reading the stage");
    return;
  }

  std::string status =
      std::format("map {}   points {}",
                  snapshot->map.empty() ? "none" : snapshot->map,
                  snapshot->points.size());
  if (const std::optional<engine::Vec3> &leader = snapshot->leader)
    status += std::format("   leader {:.1f}, {:.1f}, {:.1f}", (*leader)[0],
                          (*leader)[1], (*leader)[2]);
  ImGui::TextUnformatted(status.c_str());

  ImGui::SetNextItemWidth(kSearchFilterWidth);
  ImGui::InputTextWithHint("##pointfilter", "flag, row, type or name",
                           filter_.data(), filter_.size());

  const float remaining =
      std::max(height - (ImGui::GetCursorPosY() - top), 1.0f);
  DrawList(*snapshot, ImGui::GetContentRegionAvail().x * kListFraction,
           remaining);
  ImGui::SameLine();
  if (ImGui::BeginChild("##point", ImVec2(0.0f, remaining),
                        ImGuiChildFlags_None)) {
    const auto point = std::find_if(
        snapshot->points.begin(), snapshot->points.end(),
        [this](const engine::LiveSearchPoint &p) { return p.uid == selected_; });
    if (selected_ && point != snapshot->points.end()) {
      DrawPoint(*point, snapshot->leader.has_value());
    } else {
      Reset();
      ImGui::TextDisabled("select a point");
    }
  }
  ImGui::EndChild();
}

void SearchPointsTab::DrawList(const engine::SearchPointsSnapshot &snapshot,
                               float width, float height) {
  constexpr ImGuiTableFlags kFlags =
      ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg |
      ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_Resizable;
  if (!ImGui::BeginTable("##points", 6, kFlags, ImVec2(width, height)))
    return;
  ImGui::TableSetupScrollFreeze(0, 1);
  ImGui::TableSetupColumn("flag", ImGuiTableColumnFlags_WidthFixed, 70.0f);
  ImGui::TableSetupColumn("row", ImGuiTableColumnFlags_WidthFixed, 50.0f);
  ImGui::TableSetupColumn("type", ImGuiTableColumnFlags_WidthFixed, 80.0f);
  ImGui::TableSetupColumn("name", ImGuiTableColumnFlags_WidthStretch);
  ImGui::TableSetupColumn("taken", ImGuiTableColumnFlags_WidthFixed, 60.0f);
  ImGui::TableSetupColumn("distance", ImGuiTableColumnFlags_WidthFixed, 90.0f);
  ImGui::TableHeadersRow();

  const std::string needle = rex::string::utf8_lower_ascii(filter_.data());
  for (const engine::LiveSearchPoint &point : snapshot.points) {
    const std::string text = rex::string::utf8_lower_ascii(
        std::format("{} {} {} {}", point.flag, point.index,
                    engine::ToString(point.kind), point.name));
    if (text.find(needle) == std::string::npos)
      continue;
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    ImGui::PushID(static_cast<int>(point.task));
    if (ImGui::Selectable(std::to_string(point.flag).c_str(),
                          selected_ == point.uid,
                          ImGuiSelectableFlags_SpanAllColumns) &&
        selected_ != point.uid) {
      selected_ = point.uid;
      loaded_ = false;
    }
    ImGui::PopID();
    ImGui::TableNextColumn();
    ImGui::Text("%u", point.index);
    ImGui::TableNextColumn();
    ImGui::TextUnformatted(engine::ToString(point.kind));
    ImGui::TableNextColumn();
    ImGui::TextUnformatted(point.name.c_str());
    ImGui::TableNextColumn();
    ImGui::Text("%u", point.taken);
    ImGui::TableNextColumn();
    if (snapshot.leader)
      ImGui::Text("%.1f", point.distance);
  }
  ImGui::EndTable();
}

bool SearchPointsTab::Input(const char *label, float &value,
                            const char *format, bool &typing) {
  Label(label);
  ImGui::SetNextItemWidth(kStepInputWidth);
  const bool edited =
      ImGui::InputFloat(std::format("##{}", label).c_str(), &value, step_,
                        step_ * kFastStepScale, format);
  typing |= ImGui::IsItemActive() && ImGui::GetIO().WantTextInput;
  return edited;
}

void SearchPointsTab::DrawShape(const engine::LiveSearchPoint &point) {
  engine::Gimmicks &gimmicks = engine::Gimmicks::Get();
  if (!loaded_) {
    if (pendingUid_ && pendingUid_ != point.uid)
      gimmicks.RequestShape(pendingTask_, pendingUid_, edit_);
    pendingUid_ = 0;
    edit_ = point.shape;
    loaded_ = true;
  }

  Label("step");
  ImGui::SetNextItemWidth(kNumberWidth);
  ImGui::InputFloat("##step", &step_, 0.0f, 0.0f, "%.2f");
  step_ = std::max(step_, kStepMin);

  bool changed = false;
  bool typing = false;
  changed |= Input("position x", edit_.position[0], "%.3f", typing);
  changed |= Input("position y", edit_.position[1], "%.3f", typing);
  changed |= Input("position z", edit_.position[2], "%.3f", typing);
  f32 degrees = edit_.yaw / kRadiansPerDegree;
  if (Input("yaw (degrees)", degrees, "%.1f", typing)) {
    edit_.yaw = degrees * kRadiansPerDegree;
    changed = true;
  }
  constexpr std::array<const char *, 3> kSizeLabels{"size x", "size y",
                                                    "size z"};
  for (size_t axis = 0; axis < kSizeLabels.size(); ++axis)
    if (Input(kSizeLabels[axis], edit_.size[axis], "%.3f", typing)) {
      edit_.size[axis] = std::clamp(edit_.size[axis], kSizeMin, kSizeMax);
      changed = true;
    }
  if (changed) {
    pendingTask_ = point.task;
    pendingUid_ = point.uid;
  }

  Label("as loaded");
  ImGui::TextDisabled("%s", CSVCells(point.loaded).c_str());
  ImGui::SameLine();
  ImGui::BeginDisabled(edit_ == point.loaded);
  if (ImGui::Button("restore")) {
    edit_ = point.loaded;
    pendingTask_ = point.task;
    pendingUid_ = point.uid;
  }
  ImGui::EndDisabled();

  if (pendingUid_ && !typing) {
    gimmicks.RequestShape(pendingTask_, pendingUid_, edit_);
    pendingUid_ = 0;
  }

  Label("csv cells");
  const std::string cells = CSVCells(edit_);
  ImGui::TextUnformatted(cells.c_str());
  ImGui::SameLine();
  if (ImGui::Button("copy"))
    ImGui::SetClipboardText(cells.c_str());
  Hint("posX,posY,posZ,rotY,sclX,sclY,sclZ");
}

void SearchPointsTab::DrawPoint(const engine::LiveSearchPoint &point,
                                bool hasLeader) {
  ImGui::TextUnformatted(std::format("flag {}   row {}   {}   {}", point.flag,
                                     point.index, engine::ToString(point.kind),
                                     point.name)
                             .c_str());
  DrawShape(point);

  Label("taken");
  ImGui::Text("%u", point.taken);
  ImGui::SameLine();
  ImGui::BeginDisabled(!point.CanClear());
  if (ImGui::Button("clear"))
    engine::Gimmicks::Get().RequestClearTaken(point.task, point.uid);
  ImGui::EndDisabled();
  Hint(point.flag < 0 ? "reset by a map load" : "kept in the save");

  if (!hasLeader)
    return;
  Label("distance");
  ImGui::Text("%.1f", point.distance);
  Hint(point.inRange ? "in range" : "out of range");
  Label("height");
  ImGui::TextUnformatted(point.inHeight ? "in reach" : "out of reach");
}

DevPanel::DevPanel(rex::ui::IUISystem &ui) : ui_(ui) {
  instance_ = this;
  rows_ = std::make_unique<RowList>();
  searchPoints_ = std::make_unique<SearchPointsTab>();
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
  searchPoints_->Reset();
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

void DevPanel::DrawSearchPoints() {
  if (tab_ != SearchPointsTab::kTab) {
    tab_ = SearchPointsTab::kTab;
    editor_->Reset();
  }
  searchPoints_->Draw(std::max(ImGui::GetContentRegionAvail().y -
                                   ImGui::GetFrameHeightWithSpacing(),
                               1.0f));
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
      if (ImGui::BeginTabItem(SearchPointsTab::kTab.data())) {
        DrawSearchPoints();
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
