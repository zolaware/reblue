/**
 * @file    engine/achievements/achievement_list.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "engine/achievements/achievements.h"

#include <algorithm>
#include <format>
#include <utility>

#include <rex/kernel/title_runtime.h>
#include <rex/xam/achievement_manager.h>

#include "core/logging.h"
#include "platform/platform.h"

namespace bd::engine {

const std::vector<AchievementRow> &Achievements::Reload() {
  Register();
  rows_.clear();

  auto *rt = REX_RUNTIME();
  if (!rt) {
    REXBD_WARN("achv no runtime, achievement list is empty");
    return rows_;
  }
  auto &mgr = rt->GetAchievementManager();

  for (const auto &a : mgr.ListAchievements()) {
    AchievementRow row;
    row.id = a.id;
    row.label = a.label;
    row.unlocked = mgr.IsUnlocked(a.id);
    row.unlockedAt = row.unlocked ? mgr.GetUnlockTime(a.id).value_or(0) : 0;
    row.desc = row.unlocked ? a.description : a.unachieved_description;
    row.gamerscore = a.gamerscore;
    rows_.push_back(std::move(row));
  }

  // Newest unlock first, then everything still locked. Stable, so the locked
  // tail keeps registration order: the title's XDBF catalog, then the reblue
  // achievements registered when the save loads.
  std::stable_sort(rows_.begin(), rows_.end(),
                   [](const AchievementRow &a, const AchievementRow &b) {
                     if (a.unlocked != b.unlocked)
                       return a.unlocked;
                     return a.unlocked && a.unlockedAt > b.unlockedAt;
                   });

  REXBD_DEBUG("achv catalog refreshed: {} achievements", rows_.size());
  return rows_;
}

AchievementSummary Achievements::Summary() const {
  AchievementSummary s;
  s.total = static_cast<int>(rows_.size());
  for (const auto &row : rows_) {
    s.totalScore += static_cast<int>(row.gamerscore);
    if (row.unlocked) {
      ++s.unlocked;
      s.earnedScore += static_cast<int>(row.gamerscore);
    }
  }
  return s;
}

std::string Achievements::SummaryLine() const {
  const AchievementSummary s = Summary();
  return std::format("{} / {}   {}G / {}G", s.unlocked, s.total, s.earnedScore,
                     s.totalScore);
}

} // namespace bd::engine
