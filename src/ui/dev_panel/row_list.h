/**
 * @file    ui/dev_panel/row_list.h
 * @brief   The rows of a dev panel tab: the search and filter bar, the id and
 *          name list, and the fields of the selected row.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <array>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <rex/types.h>

#include "engine/engine.h"

namespace bd::ui {

class RowList {
public:
  struct Row {
    std::string id;
    std::string name;
    std::string search;
    u32 number = 0;
    u32 file = 0;
    bool added = false;
    bool changed = false;
  };

  // Clears the rows and the selection.
  void Reset();
  // Reset, and clears the search and the filter. With files the list adds
  // the skill files of the panel to the rows.
  void SetTab(bool files);
  // Reads the newest snapshot of tab and rebuilds the list when it changed.
  void Update(std::string_view tab);
  void Rebuild();

  void DrawFilter();
  void Draw(float width, float height);
  void DrawSelected(float height);

  // The row the user selected since the last PopSelection, null for none.
  const Row *PopSelection();
  const engine::BrowseSnapshot *Snapshot() const { return snapshot_.get(); }

private:
  enum class Filter : u8 { All, Added, Changed };

  void Refilter();
  void Sort(u32 column, bool ascending);

  bool files_ = false;
  std::shared_ptr<const engine::BrowseSnapshot> snapshot_;
  u64 viewSerial_ = 0;
  std::vector<Row> rows_;
  std::vector<u32> visible_;
  std::array<char, 128> search_{};
  std::string searchApplied_;
  Filter filter_ = Filter::All;
  Filter filterApplied_ = Filter::All;
  u32 sortColumn_ = 0;
  bool sortAscending_ = true;
  std::optional<u32> selected_;
  std::string selectedId_;
  bool selectionChanged_ = false;
};

} // namespace bd::ui
