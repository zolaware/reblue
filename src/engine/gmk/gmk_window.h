/**
 * @file    engine/gmk/gmk_window.h
 * @brief   The field message window an item drop opens, shown for text or an
 *          item a mod asks for, one at a time while the field is free.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <cstddef>
#include <deque>
#include <optional>
#include <string>

#include <rex/types.h>

#include "engine/task.h"

namespace bd::engine {

class GmkWindow {
public:
  static constexpr size_t kMaxWaiting = 8;
  static constexpr u32 kTextId = 195100;

  static GmkWindow &Get();
  void Init();

  bool ShowText(std::u16string page);
  bool ShowItem(u32 item, u32 count);

  static void SetAskedItem(u32 window, u32 item, u32 count);

  void Step();
  void Clear();

  // After the title unloaded. Clears the queue and releases the window without
  // freeing or killing anything.
  void Reset();

  u32 Record() const { return record_; }

private:
  struct Message {
    std::optional<std::u16string> page;
    u32 item = 0;
    u32 count = 0;
  };

  bool Open(const Message &message);
  void Finish();

  std::deque<Message> waiting_;
  Task live_;
  u32 record_ = 0;
  bool open_ = false;
};

} // namespace bd::engine
