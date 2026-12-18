/**
 * @file    engine/achievements/achievements.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "engine/achievements/achievements.h"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

#include <rex/path_settings.h>
#include <rex/ppc/image.h>
#include <rex/kernel/title_runtime.h>
#include <rex/xam/achievement_manager.h>

#include "embedded.h"
#include "core/logging.h"
#include "engine/cheats.h"
#include "engine/events.h"
#include "engine/game/game.h"
#include "engine/save/item_save_data.h"
#include "engine/script/script_man_task.h"
#include "platform/platform.h"

namespace bd::engine {

namespace {

constexpr std::string_view kPrologueStage = "bg01_01";
constexpr std::string_view kBathroomStage = "bi13h01";
constexpr std::string_view kShuffleDungeonStage = "dg51_01";
constexpr std::string_view kSheepTribeCamp = "bg02_01";
// Custom IDs live at 0x10000+ so they never collide with the title's XDBF
// achievement IDs. Unlock state persists per-profile alongside the title's
// (<user_data_root>/achievements/<titleid>.toml), keyed by ID only, so IDs
// must stay stable across builds.
constexpr u32 kBathroomAchievement = 0x10001;
constexpr u32 kLeWoah = 0x10002;
constexpr u32 kShuffleBaus = 0x10003;
constexpr u32 kFungusCollector = 0x10004;
constexpr u32 kCashman = 0x10005;
constexpr u32 kCloacaMaxima = 0x10006;
constexpr u32 kYUDoDis = 0x10007;
constexpr u32 kBaldTribe = 0x10008;

constexpr u32 kNothingsForFungusCollector = 27;
constexpr u32 kGoldForCashman = 666;

// Poo Snake is em001, and enemy type ids < 10000 map 1:1 to the em number
// (bdEnemyResourceInit formats em%03d from the id below 10000, bs%02d from
// id - 10000 above it).
constexpr i32 kPooSnakeTypeId = 1;

struct CustomAchievement {
  rex::Achievement info;
  bool registered = false;
  bool done = false;
};

CustomAchievement s_achievements[] = {
    {{kBathroomAchievement, "Where is the bathroom?",
      "Where does Zola sh**? (Dedicated to InfernoZotza)", "???",
      "achievements/0x10001.png", 0, 69, 0}},
    {{kLeWoah, "Le WOooAH",
      "Use a Corporeal attack. (Dedicated to wolfaeterni)", "???",
      "achievements/0x10002.png", 0, 50, 0}},
    {{kShuffleBaus, "Shuffle Baus",
      "Enter the shuffle dungeon. (Dedicated to baus.98)", "???",
      "achievements/0x10003.png", 0, 50, 0}},
    {{kFungusCollector, "The Fungus Collector",
      "Collect 27 Nothings. (Dedicated to Fungus, the king of Nothings)", "???",
      "achievements/0x10004.png", 0, 50, 0}},
    {{kCashman, "The Cashman", "Obtain 666 gold. (Dedicated to griever666)",
      "???", "achievements/0x10005.png", 0, 50, 0}},
    {{kCloacaMaxima, "Cloaca Maxima",
      "Slay a Poo Snake and purge the Great Sewer. (Dedicated to rcold)", "???",
      "achievements/0x10006.png", 0, 420, 0}},
    {{kYUDoDis, "y u do dis",
      "Landshark... y u do dis (Dedicated to Graine25)", "???",
      "achievements/0x10007.png", 0, 50, 0}},
    {{kBaldTribe, "Please Stop Shaving Me",
      "Where did the bald people use to be? (Dedicated to crack - by rcold)", "???",
      "achievements/0x10008.png", 0, 7, 0}},
};

// Not cleared on a return to title: nothing publishes that edge, and clearing
// it from SaveLoaded would race the new game's first PostMapLoaded.
std::string s_stage;

CustomAchievement *Find(u32 id) {
  for (auto &a : s_achievements)
    if (a.info.id == id)
      return &a;
  return nullptr;
}

void Unlock(u32 id) {
  Achievements::Get().Register();
  CustomAchievement *a = Find(id);
  if (!a || !a->registered || a->done)
    return;
  a->done = true;
  if (auto *rt = REX_RUNTIME())
    (void)rt->GetAchievementManager().UnlockAchievement(
        a->info.id, rex::xam::AchievementNotification::kShow);
}

// The two predicates that describe a state rather than an edge, evaluated on
// SaveLoaded to catch a save that holds enough gold or Nothings. Gold is
// evaluated on BattleEnded too, because spoils credit it through a route with
// no publisher. The shop till, the camp item screen and field item drops stay
// uncovered, so a false result does not prove gold never crossed the line.
void EvaluateLevelTriggered() {
  if (Game::Get().ItemSaveData().Gold() >= kGoldForCashman)
    Unlock(kCashman);
  const ScriptVars vars = Game::Get().ScriptManTask().Vars();
  if (vars && vars.NothingsCollected() >= kNothingsForFungusCollector)
    Unlock(kFungusCollector);
}

// The two stage predicates. Evaluated on PostMapLoaded and again on SaveLoaded,
// because save-anywhere puts a save inside either stage and the order the two
// events publish in on a continue is not established.
void EvaluateStageTriggered() {
  if (s_stage == kBathroomStage)
    Unlock(kBathroomAchievement);
  if (s_stage == kShuffleDungeonStage)
    Unlock(kShuffleBaus);
  if (s_stage == kSheepTribeCamp)
    Unlock(kBaldTribe);
}

} // namespace

Achievements &Achievements::Get() {
  static Achievements instance;
  return instance;
}

void Achievements::Register() {
  rex::kernel::TitleRuntime *runtime = REX_RUNTIME();
  if (!runtime) {
    REXBD_WARN("achv runtime not ready, catalog registration deferred");
    return;
  }
  auto &manager = runtime->GetAchievementManager();
  std::vector<rex::Achievement> infos;
  infos.reserve(std::size(s_achievements));
  for (const CustomAchievement &a : s_achievements)
    infos.push_back(a.info);
  if (auto registered = manager.RegisterAchievements(infos); !registered) {
    REXBD_WARN("achv catalog not registered: {}", registered.error().message);
    return;
  }
  for (CustomAchievement &a : s_achievements) {
    a.registered = a.info.id != 0;
    a.done = manager.IsUnlocked(a.info.id);
  }
}

void Achievements::Reset() { s_stage.clear(); }

u32 Achievements::UnlockAll() {
  Register();

  // The whole catalog, not just the rows in s_achievements. That array holds
  // only re:Blue's own additions; the kernel manager also carries the title's
  // XDBF achievements, and it is the manager the viewer enumerates. Awarding
  // just the custom ones left almost every row still locked on screen.
  rex::kernel::TitleRuntime *rt = REX_RUNTIME();
  if (!rt) {
    BD_CHEAT_DIAG("[cheat-diag] unlock_achievements: no title runtime");
    return 0;
  }
  auto &mgr = rt->GetAchievementManager();

  u32 awarded = 0;
  u32 total = 0;
  for (const auto &a : mgr.ListAchievements()) {
    ++total;
    if (mgr.IsUnlocked(a.id))
      continue;
    (void)mgr.UnlockAchievement(a.id, rex::xam::AchievementNotification::kShow);
    ++awarded;
  }

  // Re-sync our own done flags off the store, so a condition that fires later
  // does not try to award something the store already holds.
  for (auto &a : s_achievements)
    a.done = mgr.IsUnlocked(a.info.id);

  BD_CHEAT_DIAG("[cheat-diag] unlock_achievements: {} awarded, {} in catalog",
                awarded, total);
  return awarded;
}

u32 Achievements::LockAll() {
  rex::kernel::TitleRuntime *rt = REX_RUNTIME();
  if (!rt) {
    BD_CHEAT_DIAG("[cheat-diag] reset_achievements: no title runtime");
    return 0;
  }
  auto &mgr = rt->GetAchievementManager();

  u32 before = 0;
  for (const auto &a : mgr.ListAchievements())
    if (mgr.IsUnlocked(a.id))
      ++before;

  // The store is <profile>/achievements/<titleid>.toml. The title id is not
  // known here, so every .toml in that directory is reset -- and only exactly
  // ".toml", so the hand-made .toml.backup_* copies beside it are left alone.
  std::error_code ec;
  const auto dir =
      std::filesystem::path(REX_PATHS().user_root.Get()) / "achievements";
  u32 files = 0;
  for (const auto &e : std::filesystem::directory_iterator(dir, ec)) {
    if (!e.is_regular_file(ec) || e.path().extension() != ".toml")
      continue;
    std::ofstream out(e.path(), std::ios::trunc);
    if (!out)
      continue;
    out << "# Achievement unlock state - managed by ReXGlue runtime\n";
    ++files;
  }
  if (ec || files == 0) {
    BD_CHEAT_DIAG("[cheat-diag] reset_achievements: no store found under {}",
                  dir.string());
    return before;
  }

  mgr.LoadUnlockState();

  u32 after = 0;
  for (const auto &a : mgr.ListAchievements())
    if (mgr.IsUnlocked(a.id))
      ++after;

  for (auto &a : s_achievements)
    a.done = mgr.IsUnlocked(a.info.id);

  BD_CHEAT_DIAG("[cheat-diag] reset_achievements: {} were unlocked, {} file(s) "
                "cleared, {} still unlocked in memory{}",
                before, files, after,
                after ? " [reload merged; restart to see it]" : "");
  return after;
}

void Achievements::Init() {
  for (const EmbeddedAsset &icon : EmbeddedGroup("achievements"))
    rex::ppc::RegisterEmbeddedMetadataAsset(icon.name, icon.data, icon.size);

  Events::Subscribe<SaveLoaded>([this](const SaveLoaded &) {
    Register();
    EvaluateStageTriggered();
    EvaluateLevelTriggered();
  });

  Events::Subscribe<PostMapLoaded>([this](const PostMapLoaded &e) {
    Register();
    // e.script, never the ScriptManTask's own: the engine appends the
    // incoming Script at the tail of its chain, so the root still resolves the
    // outgoing stage here.
    s_stage = e.script.Name();
    EvaluateStageTriggered();
  });

  Events::Subscribe<SummonStarted>(
      [](const SummonStarted &) { Unlock(kLeWoah); });

  Events::Subscribe<GoldChanged>([](const GoldChanged &e) {
    if (e.current >= kGoldForCashman)
      Unlock(kCashman);
  });

  Events::Subscribe<BattleEnded>(
      [](const BattleEnded &) { EvaluateLevelTriggered(); });

  // Nothings are not inventory items. They are search points that gave nothing,
  // counted in a script global, so PostItemAdded never sees one.
  Events::Subscribe<NothingCollected>([](const NothingCollected &e) {
    if (e.total >= kNothingsForFungusCollector)
      Unlock(kFungusCollector);
  });

  Events::Subscribe<EnemyKO>([](const EnemyKO &e) {
    if (e.enemy.TypeId() == kPooSnakeTypeId)
      Unlock(kCloacaMaxima);
  });

  Events::Subscribe<GameOverShown>([](const GameOverShown &) {
    if (s_stage == kPrologueStage)
      Unlock(kYUDoDis);
  });
}

} // namespace bd::engine
