/**
 * @file    engine/menus/list_menu.h
 * @brief   A scrolling list of host strings in the game's menu style, opened
 *          under the running script task and polled for a pick.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#pragma once

#include <array>
#include <cstddef>
#include <functional>
#include <string>
#include <vector>

#include <rex/types.h>

#include "engine/d2anime/d2anime.h"

namespace bd::engine {

class ListMenu final : public HostMainTask {
public:
  static constexpr size_t kWindowRows = 9;

  enum class State { Idle, Open, Picked, Cancelled };

  struct Row {
    std::string label;
    std::string value;
    bool enabled = true;
  };

  struct Spec {
    std::string title;
    std::string confirm;
    std::string cancel;
    std::vector<Row> rows;
    int start = 0;
    // Asked once for a row the first time the cursor reaches it.
    std::function<std::string(int index)> description;
  };

  static ListMenu &Get();

  // Loads the screen under parent. A screen that will not load reports
  // Cancelled from the first Update.
  void Open(const Task &parent, Spec spec);

  // Once per engine tick, inside the Script turn and ahead of its
  // children.
  State Update();

  State Current() const { return static_cast<State>(CurrentState()); }

  // Zero based, valid after Update reports Picked.
  int Picked() const { return picked_; }

  // Safe on a task the engine already freed. Every handle checks its identity.
  void Close();

  // After the title unloaded. Releases the screen without killing it and
  // returns to Idle.
  void Reset();

private:
  using Lines = std::array<std::u16string, 2>;

  void Step() override;
  void Prepare();
  void Run();
  void Describe(int index);
  State Finish(State result);

  int picked_ = -1;
  int frames_ = 0;
  int shown_ = -1;

  Spec spec_;
  std::u16string title_;
  std::u16string confirm_;
  std::u16string cancel_;
  // The catalog wording, used when the mod gives none. It can be any language,
  // so it goes in as UTF-8 and is converted, not filtered.
  std::string confirmDefault_;
  std::string cancelDefault_;
  bool released_ = false;
  std::vector<std::u16string> labels_;
  std::vector<std::u16string> values_;
  std::vector<Lines> descriptions_;
  std::vector<bool> cached_;
};

} // namespace bd::engine
