/**
 * @file    engine/events.h
 * @brief   Engine event bus: what the game announces, and how to hear it.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#pragma once

#include <array>
#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <rex/types.h>

#include "engine/battle_camera_task.h"
#include "engine/ene_task.h"
#include "engine/ply_task.h"
#include "engine/script.h"

namespace bd::engine {

// Publish and subscribe over engine state changes. Three rules bind every user.
//
// Engine thread only. Every publisher runs on the engine thread, so every
// subscriber does too and hands off its own slow work. The bus does not
// marshal.
//
// Handles are callback-scoped. A PlyTask, EneTask or BattleCameraTask is valid
// for the duration of the call and no longer, so delivery is synchronous
// rather than queued. Extract the scalars you need.
//
// Subscriptions are permanent. There is no unsubscribe, and a subscriber that
// subscribes during a publish appends and does not run that round.

// ---- Battle ----

struct BattleStarted {
  static constexpr const char *kName = "OnBattleStarted";
  engine::BattleCameraTask battle;
  std::array<u32, 2> Trace() const { return {0, 0}; }
};

struct BattleEnded {
  static constexpr const char *kName = "OnBattleEnded";
  engine::BattleCameraTask battle;
  std::array<u32, 2> Trace() const { return {0, 0}; }
};

struct EnemySpawned {
  static constexpr const char *kName = "OnEnemySpawned";
  explicit EnemySpawned(u32 taskAddress) : enemy(taskAddress) {}
  engine::EneTask enemy;
  std::array<u32, 2> Trace() const {
    return {static_cast<u32>(enemy.TypeId()), enemy.Address()};
  }
};

struct EnemyKO {
  static constexpr const char *kName = "OnEnemyKO";
  explicit EnemyKO(u32 taskAddress) : enemy(taskAddress) {}
  engine::EneTask enemy;
  std::array<u32, 2> Trace() const {
    return {static_cast<u32>(enemy.TypeId()), enemy.Address()};
  }
};

struct GameOverShown {
  static constexpr const char *kName = "OnGameOverShown";
  std::array<u32, 2> Trace() const { return {0, 0}; }
};

struct SummonStarted {
  static constexpr const char *kName = "OnSummonStarted";
  std::array<u32, 2> Trace() const { return {0, 0}; }
};

// ---- Field and session ----

enum class SaveStart : u8 { kNewGame, kLoadGame, kNewGamePlus, kRetry };

struct SaveLoaded {
  static constexpr const char *kName = "OnSaveLoaded";
  SaveStart start = SaveStart::kNewGame;
  std::array<u32, 2> Trace() const { return {static_cast<u32>(start), 0}; }
};

struct PostMapLoaded {
  static constexpr const char *kName = "OnPostMapLoaded";
  engine::Script script;
  std::array<u32, 2> Trace() const {
    return {script.CombinedNum(), script.Category()};
  }
};

// Arrives after PostMapLoaded for the incoming map, not before it: the engine
// appends the new Script to the tail of its chain and initializes it there,
// and the outgoing one is only torn down once it reaches its own teardown.
//
// It means the map was replaced, not that the field is gone. A wholesale
// field shutdown such as a return to title destroys Scripts without this pop.
struct PreMapUnloaded {
  static constexpr const char *kName = "OnPreMapUnloaded";
  engine::Script script;
  std::array<u32, 2> Trace() const { return {script.CombinedNum(), 0}; }
};

struct MemberSpawned {
  static constexpr const char *kName = "OnMemberSpawned";
  explicit MemberSpawned(u32 taskAddress) : member(taskAddress) {}
  engine::PlyTask member;
  std::array<u32, 2> Trace() const {
    return {member.Chara().SlotId(), member.Address()};
  }
};

struct MemberKO {
  static constexpr const char *kName = "OnMemberKO";
  explicit MemberKO(u32 taskAddress) : member(taskAddress) {}
  engine::PlyTask member;
  std::array<u32, 2> Trace() const {
    return {member.Chara().SlotId(), member.Address()};
  }
};

// The lifetime count of search points that turned out to hold nothing, which
// the title keeps in a script global of its own and the Nothing Man reads back
// in his dialogue. Carries the new total, the one number a subscriber wants.
struct NothingCollected {
  static constexpr const char *kName = "OnNothingCollected";
  u32 total = 0;
  std::array<u32, 2> Trace() const { return {total, 0}; }
};

// ---- Inventory ----

// GoldChanged publishes only from the script gold opcode. PostItemAdded and
// ItemRemoved publish from bdInventoryAddItem and bdInventoryRemoveItem.
// bdSaveBlockRestoreItems (0x823570A8) writes the slots with neither.
struct GoldChanged {
  static constexpr const char *kName = "OnGoldChanged";
  u32 previous = 0;
  u32 current = 0;
  std::array<u32, 2> Trace() const { return {previous, current}; }
};

enum class ItemSource : u8 {
  kScript,
  kChest,
  kSearchPoint,
  kVictoryDrop,
  kShop,
  kSteal,
  kBattle,
  kCamp,
  kEquipment,
  kMinigame,
  kDownload,
  kMod,
};

struct ItemLocationKey {
  std::string key;
  ItemSource source = ItemSource::kScript;
  std::string map;
  std::optional<u32> entry;
  std::optional<u32> enemy;
  std::optional<u32> var;
  std::optional<u32> value;
  std::optional<u32> flag;
  std::optional<u32> item;
  std::optional<u32> shop;
  std::optional<u32> kind; // the GimmickKind of a search point
};

struct PostItemAdded {
  static constexpr const char *kName = "OnPostItemAdded";
  u32 itemId = 0;
  u32 count = 0;
  std::optional<ItemSource> source;
  std::optional<ItemLocationKey> location;
  std::array<u32, 2> Trace() const { return {itemId, count}; }
};

struct ItemRemoved {
  static constexpr const char *kName = "OnItemRemoved";
  u32 itemId = 0;
  u32 count = 0;
  std::optional<ItemSource> source;
  std::array<u32, 2> Trace() const { return {itemId, count}; }
};

// ---- Party ----

struct MemberAdded {
  static constexpr const char *kName = "OnMemberAdded";
  explicit MemberAdded(u32 taskAddress) : member(taskAddress) {}
  engine::PlyTask member;
  std::array<u32, 2> Trace() const {
    return {member.Chara().SlotId(), member.Address()};
  }
};

struct PartyLeaderChanged {
  static constexpr const char *kName = "OnPartyLeaderChanged";
  explicit PartyLeaderChanged(u32 taskAddress) : leader(taskAddress) {}
  engine::PlyTask leader;
  std::array<u32, 2> Trace() const {
    return {leader.Chara().SlotId(), leader.Address()};
  }
};

// ---- Event ----

struct EventStarted {
  static constexpr const char *kName = "OnEventStarted";
  i32 eventId = -1;
  std::array<u32, 2> Trace() const {
    return {static_cast<u32>(eventId), 0};
  }
};

struct EventEnded {
  static constexpr const char *kName = "OnEventEnded";
  i32 eventId = -1;
  std::array<u32, 2> Trace() const {
    return {static_cast<u32>(eventId), 0};
  }
};

struct StaffRollStarted {
  static constexpr const char *kName = "OnStaffRollStarted";
  std::array<u32, 2> Trace() const { return {0, 0}; }
};

// Every event above, which is every event a Lua handler can hear. A consumer
// that has to handle all of them folds over this list, so one it does not cover
// fails to compile. The host only events below stay out of it.
template <class... E> struct EventList {};
using AllEvents = EventList<
    BattleStarted, BattleEnded, EnemySpawned, EnemyKO, GameOverShown,
    SummonStarted, SaveLoaded, PostMapLoaded, PreMapUnloaded, MemberSpawned,
    MemberKO, NothingCollected, GoldChanged, PostItemAdded, ItemRemoved,
    MemberAdded, PartyLeaderChanged, EventStarted, EventEnded,
    StaffRollStarted>;

// ---- Host only ----

// A mod's Lua state is closing, or one run owner of a state is being removed.
// Published before anything of the state is torn down.
struct PreModUnloaded {
  static constexpr const char *kName = "OnPreModUnloaded";
  std::string_view folder;               // the mod state
  std::optional<std::string_view> owner; // empty: the whole state closes
  std::array<u32, 2> Trace() const { return {0, 0}; }
};

// The skill, item and effect tables were rebuilt from their files and the
// host read state was refreshed.
struct TablesReloaded {
  static constexpr const char *kName = "OnTablesReloaded";
  std::array<u32, 2> Trace() const { return {0, 0}; }
};

class Events {
public:
  template <class E> static void Subscribe(std::function<void(const E &)> cb) {
    Subscribers<E>().push_back(std::move(cb));
  }

  template <class E> static void Publish(const E &e) {
    Record(E::kName, e.Trace());
    // Count taken first and indexed rather than iterated: a subscriber may
    // publish or subscribe, either of which can grow the vector underneath.
    auto &subs = Subscribers<E>();
    const size_t count = subs.size();
    for (size_t i = 0; i < count; ++i)
      subs[i](e);
  }

private:
  template <class E>
  static std::vector<std::function<void(const E &)>> &Subscribers() {
    static std::vector<std::function<void(const E &)>> subs;
    return subs;
  }

  static void Record(const char *name, std::array<u32, 2> trace);
};

// One published event, as the game_events command prints it.
struct EventTrace {
  const char *name = nullptr;
  u64 tick = 0;
  u32 a = 0;
  u32 b = 0;
};

// The trace ring, oldest first, holding at most kCapacity entries.
class EventLog {
public:
  static constexpr size_t kCapacity = 64;

  static std::vector<EventTrace> Recent();
  static u64 TotalPublished();
};

} // namespace bd::engine
