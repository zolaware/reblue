/**
 * @file    engine/d2anime/sel_mes_win_task.h
 * @brief       The engine's SelMesWinTask, the yes/no confirmation popup.
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 * @license     BSD 3-Clause - see LICENSE
 */
#pragma once

#include <rex/types.h>

#include "engine/d2anime/command_select_task.h"
#include "engine/task.h"

namespace bd::engine {

// The popup runs its own input, so its owner reads the answer back out of it
// rather than driving it.
class SelMesWinTask : public Task {
public:
  SelMesWinTask() = default;
  explicit SelMesWinTask(u32 address) : Task(address) {}

  // Spawn a yes/no popup as a child of parent. Up to 3 UTF-8 question lines.
  // a1/a2 are answer labels, null for the catalog's own yes/no.
  bool Create(const Task &parent, const char *q1, const char *q2 = "",
              const char *q3 = "", const char *a1 = nullptr,
              const char *a2 = nullptr, int defaultSel = 1);

  // True once the user has made a choice (confirm or cancel).
  bool Poll() const;

  // The first answer chosen.
  bool Confirmed() const;
  bool Canceled() const;
  int SelectedAnswer() const;

  // The list the popup gives its answers to, and where the chosen one is.
  CommandSelectTask CommandSelect() const;

  void Kill();

private:
  // Set by a confirm press on either answer.
  bool ConfirmPressed() const;
};

} // namespace bd::engine
