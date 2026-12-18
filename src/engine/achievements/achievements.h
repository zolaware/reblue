/**
 * @file    engine/achievements/achievements.h
 * @brief   reblue-authored achievements, unlocked from engine events.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <cstddef>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <rex/types.h>
#include <rex/utility.h>

#include "engine/graphics/live_texture_stamp.h"

namespace bd::engine {

struct AchievementRow {
  u32 id = 0;
  std::string label;
  std::string desc;
  u32 gamerscore = 0;
  bool unlocked = false;
  u64 unlockedAt = 0; // Windows FILETIME, 0 while locked
};

struct AchievementSummary {
  int unlocked = 0;
  int total = 0;
  int earnedScore = 0;
  int totalScore = 0;
};

// One atlas rather than a texture per achievement: a tex element's file column
// has to be a CSV literal. A path written into a string var at runtime is
// re-anchored to the directory of the CSV that declared the var and then
// prefixed again by the loader, which is not a path any mount can serve. UVs
// are expressions in the same columns the camp volume bars drive (L_cfg01.csv),
// so the row picks its cell without the file ever changing.
struct AchievementIconUv {
  float u0 = 0.0f, v0 = 0.0f, u1 = 0.0f, v1 = 0.0f;
};

class Achievements : public rex::NonCopyable {
public:
  static Achievements &Get();

  // Subscribes every condition to the events that can satisfy it. Called once
  // at startup.
  void Init();

  // After the title unloaded. Clears the stage the conditions follow.
  void Reset();

  // Repeatable: the SDK clears the store when it loads the title's own XDBF
  // catalog at kernel boot, so readers assert the catalog rather than trust an
  // earlier registration.
  void Register();

  // Awards every achievement through the same path a condition would, so the
  // store, the internal done flag and the viewer all stay in step. Returns how
  // many were newly awarded. For the cheat menu; nothing in the game calls it.
  u32 UnlockAll();

  // Re-locks everything. The manager exposes no clear, so this rewrites the
  // per-profile unlock store and asks it to reload. Returns how many were
  // still unlocked afterwards: non-zero means the reload merged rather than
  // replaced and the reset needs a restart to show.
  u32 LockAll();

  const std::vector<AchievementRow> &Rows() const { return rows_; }

  const std::vector<AchievementRow> &Reload();

  AchievementSummary Summary() const;
  std::string SummaryLine() const;

  // Every icon in catalog order, cells left transparent where an achievement
  // has none. Ours come from the baked metadata assets, the title's from its
  // XDBF image table. Emitted in the native form bdAllocRenderBuffer
  // (0x82285740) reads for a file that does not start with 'DDS', a tiled
  // k_8_8_8_8 payload behind a Xenos fetch constant, because the 'DDS' branch
  // hands the buffer to the recompiled D3DXCreateTextureFromFileInMemoryEx
  // instead. Built on first read and cached until the catalog outgrows it.
  const std::vector<u8> *IconAtlas();

  // Rebuilds the atlas once the catalog has grown past the one it was built
  // from, and rewrites the loaded instances in place: the custom rows register
  // on engine events, which can fire after the engine first loads the texture.
  // Called from the viewers' refresh, every frame one is up.
  void SyncIconAtlas();

  AchievementIconUv IconUV(u32 id);

  static std::string IconKey(std::string_view csvDir);

  static constexpr std::string_view kIconDirs[2] = {"d2anime\\camp\\dia",
                                                    "d2anime\\modmgr"};

  static constexpr const char *kIconAtlasRef = "res\\ach_icons";

private:
  Achievements() = default;

  void BuildAtlas();

  std::vector<AchievementRow> rows_;

  std::mutex mutex_;
  std::optional<std::vector<u8>> atlas_;
  u32 atlasRows_ = 0;
  std::unordered_map<u32, u32> cells_;
  size_t builtCount_ = 0;
  LiveTextureStamp stamp_;
};

} // namespace bd::engine
