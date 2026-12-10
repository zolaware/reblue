/**
 * @file    engine/gimmicks.h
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

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <rex/types.h>

#include "engine/chara.h"
#include "engine/events.h"
#include "engine/task.h"

namespace bd::engine {

class Script;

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

// Rows built from the stage the engine has loaded, read against the live flag
// array. Every query takes a map stem as bdStageNameBuild spells it
// ("dg05_01", "bi03d02"). A stem no held stage carries tallies zero, including
// the one an off-field Stage().Name() gives.
//
// Points whose flag is -1 respawn on every map load and count in neither total
// nor remaining, so a floor made only of those reads as 0 of 0.
class Gimmicks {
public:
  static Gimmicks &Get();

  Gimmicks(const Gimmicks &) = delete;
  Gimmicks &operator=(const Gimmicks &) = delete;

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

private:
  Gimmicks();
  ~Gimmicks();

  struct Stage;

  void Drop(const Script &script);
  const Stage *Find(std::string_view stem) const;

  std::vector<Stage> stages_;
  std::map<std::string, std::vector<ItemLocationKey>, std::less<>> stock_;
};

// The link task a scene entry of type Link builds, which a treasure chest is.
// Its gimmick instance, a list of parts, sits at +0x80 and is zero until the
// model is built. Every method refuses and reads a fallback until then.
class GimmickTask : public Task {
public:
  GimmickTask() = default;
  explicit GimmickTask(u32 address) : Task(address) {}

  bool HasInstance() const;

  // Where the first part sits.
  std::optional<Vec3> Position() const;

  std::optional<f32> Yaw() const;

  // Moves every part.
  bool SetPosition(const Vec3 &position);
  bool SetYaw(f32 radians);

  // The instance's visible word. The engine's inactive refresh clears it and
  // every part's own, and nothing sets them again until an active refresh.
  u32 Visible() const;

  // Runs the instance's own visibility setter over every part. Refuses an
  // instance whose class does not use the shared setter.
  bool SetVisible(u32 visible);
};

} // namespace bd::engine
