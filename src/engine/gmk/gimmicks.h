/**
 * @file    engine/gmk/gimmicks.h
 * @brief   How many of a map's gimmicks are still untouched: search points,
 *          scripted loot, treasure chests and elemental barriers, read off the
 *          stage the engine has loaded.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <rex/types.h>
#include <rex/utility.h>

#include "engine/events.h"
#include "engine/object.h"

namespace bd::engine {

class Script;
class SearchPoint;

// The first eleven are Gmk::ReactGim's kind, in the order of the engine's own
// name table, and are what the search point CSVs spell NONE, MESS and so on.
// Chest and Barrier sit past that table.
enum class GimmickKind : u32 {
  Nothing,
  Message,
  Item,
  Gold,
  Heal,
  Damage,
  Status,
  Medal,
  Lock,
  Grass,
  Param,
  Chest,
  Barrier,
};
inline constexpr u32 kSearchKindCount = 11; // the ones a search point can be

const char *ToString(GimmickKind kind);

// bdFlagListLoad's own order.
enum class BarrierColor : u32 { Blue, Red, Green, White, Black };
inline constexpr u32 kBarrierColorCount = 5;

const char *ToString(BarrierColor color);

struct Tally {
  u32 total = 0;
  u32 remaining = 0;

  u32 Found() const { return total - remaining; }
  bool IsComplete() const { return remaining == 0; }
};

struct Marker {
  GimmickKind kind = GimmickKind::Nothing;
  bool collected = false;
  // False when a search point carries no flag: it respawns on every map load,
  // so collected is meaningless and it can never be counted down.
  bool trackable = false;
  u16 flag = 0;
  u8 opensAt = 0;
  u32 value = 0;
  f32 x = 0.0f;
  f32 y = 0.0f;
  f32 z = 0.0f;
};

struct ItemOrigin {
  ItemSource source = ItemSource::kScript;
  std::optional<ItemLocationKey> location;
};

// A Box or Zone entry whose active block changes the map.
enum class ExitKind : u32 { WalkIn, Confirm };

struct Exit {
  ExitKind kind = ExitKind::WalkIn;
  f32 x = 0.0f;
  f32 z = 0.0f;
  // The footprint on the ground plane, before the yaw turns it.
  f32 halfX = 0.0f;
  f32 halfZ = 0.0f;
  f32 yaw = 0.0f;
};

struct SearchPointShape {
  Vec3 position{};
  f32 yaw = 0.0f; // radians
  Vec3 size{};

  static SearchPointShape Of(const SearchPoint &point);
  void Apply(SearchPoint point) const;

  bool operator==(const SearchPointShape &) const = default;
};

struct LiveSearchPoint {
  u32 task = 0;
  u64 uid = 0;
  u32 index = 0;
  i32 flag = -1;
  GimmickKind kind = GimmickKind::Nothing;
  std::string name;
  u32 taken = 0;
  SearchPointShape shape;
  SearchPointShape loaded; // before any edit
  f32 distance = 0.0f;
  bool inRange = false;
  bool inHeight = false;

  // The engine adds to the saved Nothings total each time one is taken.
  bool CanClear() const { return taken != 0 && kind != GimmickKind::Nothing; }
};

struct SearchPointsSnapshot {
  std::string map;
  std::optional<Vec3> leader;
  std::vector<LiveSearchPoint> points; // nearest to the leader first
};

// Rows built from the stage the engine has loaded, read against the live flag
// array. Every query takes a map stem as bdStageNameBuild spells it
// ("dg05_01", "bi03d02"). A stem no held stage carries tallies zero, including
// the one an off-field Stage().Name() gives.
//
// Points whose flag is -1 respawn on every map load and count in neither total
// nor remaining, so a floor made only of those reads as 0 of 0.
class Gimmicks : public rex::NonCopyable {
public:
  static Gimmicks &Get();

  void Init();
  void Build(const Script &script);

  // After the title unloaded. Clears the held stages and the stock locations.
  void Reset();

  // True once the engine's flag array resolves. Every tally is zero until
  // then.
  bool IsReady() const;

  bool Has(std::string_view stem) const;

  Tally Points(std::string_view stem,
               std::optional<GimmickKind> kind = {}) const;
  Tally Chests(std::string_view stem) const;
  Tally Barriers(std::string_view stem,
                 std::optional<BarrierColor> color = {}) const;

  // Everything placed on one map, taken or not.
  std::vector<Marker> Markers(std::string_view stem) const;

  std::optional<ItemLocationKey> ChestAt(const Script &script,
                                         u32 entryId) const;
  std::optional<ItemLocationKey> ScriptAddAt(const Script &script, u32 entryId,
                                             u32 record) const;
  std::vector<ItemLocationKey> Locations(std::string_view stem) const;

  std::optional<std::vector<ItemLocationKey>>
  StockLocations(std::string_view stem);

  // The exits open right now. The active block of an entry follows the
  // chapter and the script variables, so this runs the engine's own block
  // selection and must be called on the guest thread.
  std::vector<Exit> Exits(std::string_view stem) const;

  // Any thread. The engine thread carries out each request after its next step.
  void RequestSearchPoints();
  void RequestShape(u32 task, u64 uid, const SearchPointShape &shape);
  void RequestClearTaken(u32 task, u64 uid);

  // Any thread. Null before the first RequestSearchPoints is carried out.
  std::shared_ptr<const SearchPointsSnapshot> SearchPoints() const;

private:
  Gimmicks();
  ~Gimmicks();

  struct Stage;

  void Drop(const Script &script);
  void PublishSearchPoints();
  const Stage *Find(std::string_view stem) const;

  std::vector<Stage> stages_;
  std::map<std::string, std::vector<ItemLocationKey>, std::less<>> stock_;

  mutable std::mutex search_mutex_;
  std::shared_ptr<const SearchPointsSnapshot> search_points_;
  std::map<u64, SearchPointShape> loaded_shapes_; // by task UID
  std::atomic<bool> search_requested_ = false;
};

} // namespace bd::engine
