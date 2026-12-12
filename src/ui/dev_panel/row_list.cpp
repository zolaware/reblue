/**
 * @file    ui/dev_panel/row_list.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "ui/dev_panel/row_list.h"

#include <algorithm>
#include <map>
#include <utility>

#include <imgui.h>
#include <rex/string/text.h>

namespace bd::ui {

namespace {

using engine::PanelSnapshot;

constexpr float kIdColumnWidth = 90.0f;
constexpr float kNameColumnWidth = 170.0f;

constexpr u32 kColumnId = 0;
constexpr u32 kColumnName = 1;

void DrawEntry(const engine::MirrorEntry &entry) {
  ImGui::TableNextRow();
  ImGui::TableNextColumn();
  if (entry.items.empty()) {
    ImGui::TreeNodeEx(entry.name.c_str(),
                      ImGuiTreeNodeFlags_Leaf |
                          ImGuiTreeNodeFlags_NoTreePushOnOpen |
                          ImGuiTreeNodeFlags_SpanFullWidth);
    ImGui::TableNextColumn();
    ImGui::TextWrapped("%s", entry.value.c_str());
    return;
  }
  const bool expanded =
      ImGui::TreeNodeEx(entry.name.c_str(), ImGuiTreeNodeFlags_SpanFullWidth);
  ImGui::TableNextColumn();
  ImGui::TextUnformatted(entry.value.c_str());
  if (!expanded)
    return;
  for (const engine::MirrorEntry &item : entry.items)
    DrawEntry(item);
  ImGui::TreePop();
}

} // namespace

void RowList::Reset() {
  snapshot_.reset();
  viewSerial_ = 0;
  rows_.clear();
  visible_.clear();
  selected_.reset();
  selectedId_.clear();
  selectionChanged_ = false;
}

void RowList::SetTab(bool files) {
  Reset();
  files_ = files;
  search_.fill('\0');
  searchApplied_.clear();
  filter_ = Filter::All;
  filterApplied_ = Filter::All;
}

void RowList::Update(std::string_view tab) {
  if (std::shared_ptr<const engine::BrowseSnapshot> latest =
          engine::LuaMods::Get().Browse(tab)) {
    if (latest->serial != viewSerial_) {
      snapshot_ = std::move(latest);
      viewSerial_ = snapshot_->serial;
      Rebuild();
    }
  }
}

void RowList::Rebuild() {
  rows_.clear();
  selected_.reset();
  if (snapshot_) {
    std::map<u32, u32> fileOfRow;
    if (files_)
      if (const std::shared_ptr<const PanelSnapshot> panel =
              engine::LuaMods::Get().Panel())
        for (const engine::PanelFile &file : panel->files)
          if (file.row != 0)
            fileOfRow[file.row] = file.id;
    rows_.reserve(snapshot_->rows.size());
    for (const engine::MirrorRow &row : snapshot_->rows) {
      Row view;
      const auto owned = fileOfRow.find(row.id);
      if (owned != fileOfRow.end())
        view.file = owned->second;
      view.id = snapshot_->textKeyed ? row.key
                                     : std::to_string(view.file ? view.file
                                                                : row.id);
      view.name = row.name;
      view.number = row.id;
      view.added = row.added;
      view.changed = row.changed;
      view.search = rex::string::utf8_lower_ascii(view.id + ' ' + view.name);
      rows_.push_back(std::move(view));
    }
    if (files_) {
      const std::shared_ptr<const PanelSnapshot> panel =
          engine::LuaMods::Get().Panel();
      if (panel)
        for (const engine::PanelFile &file : panel->files) {
          const bool listed = std::any_of(
              snapshot_->rows.begin(), snapshot_->rows.end(),
              [&file](const engine::MirrorRow &row) {
                return file.row != 0 && row.id == file.row;
              });
          if (listed)
            continue;
          Row view;
          view.id = std::to_string(file.id);
          if (file.capture && file.capture->definition)
            view.name = file.capture->definition->name;
          view.number = file.row;
          view.file = file.id;
          view.added = true;
          view.search = rex::string::utf8_lower_ascii(view.id + ' ' + view.name);
          rows_.push_back(std::move(view));
        }
    }
    for (size_t i = 0; i < rows_.size() && !selectedId_.empty(); ++i) {
      if (rows_[i].id == selectedId_) {
        selected_ = static_cast<u32>(i);
        break;
      }
    }
  }
  Refilter();
}

void RowList::Refilter() {
  searchApplied_ = search_.data();
  filterApplied_ = filter_;
  const std::string needle = rex::string::utf8_lower_ascii(searchApplied_);
  visible_.clear();
  if (!snapshot_)
    return;
  for (size_t i = 0; i < rows_.size(); ++i) {
    if (filter_ == Filter::Added && !rows_[i].added)
      continue;
    if (filter_ == Filter::Changed && !rows_[i].changed)
      continue;
    if (!needle.empty() && rows_[i].search.find(needle) == std::string::npos)
      continue;
    visible_.push_back(static_cast<u32>(i));
  }
  Sort(sortColumn_, sortAscending_);
}

void RowList::Sort(u32 column, bool ascending) {
  sortColumn_ = column;
  sortAscending_ = ascending;
  if (!snapshot_)
    return;
  const bool keyed = snapshot_->textKeyed;
  std::stable_sort(visible_.begin(), visible_.end(), [&](u32 a, u32 b) {
    int order = 0;
    if (column == kColumnName)
      order = rex::string::CompareIgnoreCase(rows_[a].name.c_str(),
                                             rows_[b].name.c_str());
    else if (keyed)
      order = rex::string::CompareIgnoreCase(rows_[a].id.c_str(),
                                             rows_[b].id.c_str());
    else
      order = rows_[a].number < rows_[b].number
                  ? -1
                  : (rows_[a].number > rows_[b].number ? 1 : 0);
    return ascending ? order < 0 : order > 0;
  });
}

void RowList::DrawFilter() {
  ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.3f);
  ImGui::InputTextWithHint("##search", "search", search_.data(),
                           search_.size());
  ImGui::SameLine();
  if (ImGui::RadioButton("all", filter_ == Filter::All))
    filter_ = Filter::All;
  if (snapshot_ && snapshot_->knowsAdded) {
    ImGui::SameLine();
    if (ImGui::RadioButton("added", filter_ == Filter::Added))
      filter_ = Filter::Added;
    ImGui::SameLine();
    if (ImGui::RadioButton("changed", filter_ == Filter::Changed))
      filter_ = Filter::Changed;
  }
  if (searchApplied_ != search_.data() || filterApplied_ != filter_)
    Refilter();
}

void RowList::Draw(float width, float height) {
  constexpr ImGuiTableFlags kFlags =
      ImGuiTableFlags_ScrollY | ImGuiTableFlags_Sortable |
      ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV |
      ImGuiTableFlags_Resizable;
  if (!ImGui::BeginTable("##rows", 2, kFlags, ImVec2(width, height)))
    return;

  const std::string nameHeader =
      snapshot_ && !snapshot_->nameField.empty() ? snapshot_->nameField
                                                  : std::string("name");
  ImGui::TableSetupScrollFreeze(0, 1);
  ImGui::TableSetupColumn(
      "id", ImGuiTableColumnFlags_DefaultSort | ImGuiTableColumnFlags_WidthFixed,
      kIdColumnWidth, kColumnId);
  ImGui::TableSetupColumn(nameHeader.c_str(), ImGuiTableColumnFlags_WidthStretch,
                          0.0f, kColumnName);
  ImGui::TableHeadersRow();

  if (ImGuiTableSortSpecs *specs = ImGui::TableGetSortSpecs()) {
    if (specs->SpecsDirty && specs->SpecsCount > 0) {
      Sort(specs->Specs[0].ColumnUserID,
           specs->Specs[0].SortDirection == ImGuiSortDirection_Ascending);
      specs->SpecsDirty = false;
    }
  }

  ImGuiListClipper clipper;
  clipper.Begin(static_cast<int>(visible_.size()));
  while (clipper.Step()) {
    for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
      const u32 index = visible_[static_cast<size_t>(i)];
      const Row &view = rows_[index];
      ImGui::TableNextRow();
      ImGui::TableNextColumn();
      ImGui::PushID(static_cast<int>(index));
      if (ImGui::Selectable(view.id.c_str(), selected_ == index,
                            ImGuiSelectableFlags_SpanAllColumns)) {
        selected_ = index;
        selectedId_ = view.id;
        selectionChanged_ = true;
      }
      ImGui::PopID();
      ImGui::TableNextColumn();
      ImGui::TextUnformatted(view.name.c_str());
    }
  }
  clipper.End();
  ImGui::EndTable();
}

void RowList::DrawSelected(float height) {
  if (!snapshot_ || !selected_ || *selected_ >= snapshot_->rows.size())
    return;
  const engine::MirrorRow &row = snapshot_->rows[*selected_];
  const Row &view = rows_[*selected_];

  std::string title = view.id;
  if (!view.name.empty())
    title += "  " + view.name;
  if (row.added)
    title += "  added";
  if (row.changed)
    title += "  changed";
  ImGui::TextUnformatted(title.c_str());

  constexpr ImGuiTableFlags kFlags =
      ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg |
      ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_Resizable;
  const float remaining =
      std::max(height - ImGui::GetFrameHeightWithSpacing(), 1.0f);
  if (!ImGui::BeginTable("##fields", 2, kFlags, ImVec2(0.0f, remaining)))
    return;
  ImGui::TableSetupColumn("##field", ImGuiTableColumnFlags_WidthFixed,
                          kNameColumnWidth);
  ImGui::TableSetupColumn("##value", ImGuiTableColumnFlags_WidthStretch);
  for (const engine::MirrorEntry &entry : row.fields)
    DrawEntry(entry);
  ImGui::EndTable();
}

const RowList::Row *RowList::PopSelection() {
  if (!selectionChanged_ || !selected_ || *selected_ >= rows_.size())
    return nullptr;
  selectionChanged_ = false;
  return &rows_[*selected_];
}

} // namespace bd::ui
