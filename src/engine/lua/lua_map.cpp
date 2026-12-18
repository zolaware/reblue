/**
 * @file    engine/lua/lua_map.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#include "engine/lua/lua_map.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <format>
#include <initializer_list>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include <rex/string/text.h>

#include "core/logging.h"
#include "core/parse.h"
#include "engine/chara/npc_task.h"
#include "engine/db/game_tables.h"
#include "engine/game/game.h"
#include "engine/gmk/gimmicks.h"
#include "engine/gmk/gmk_window.h"
#include "engine/lua/lua_events.h"
#include "engine/lua/lua_mods.h"
#include "engine/lua/lua_runner.h"
#include "engine/lua/lua_state.h"
#include "engine/script/ene_emit.h"
#include "engine/script/message_record.h"
#include "engine/script/script.h"
#include "engine/script/script_man_task.h"
#include "engine/script/stage_record.h"

namespace bd::engine {

namespace {

constexpr size_t kModelNameLength = 8; // chNNN_MM
constexpr size_t kModelSeriesAt = 2;
constexpr size_t kModelSeriesDigits = 3;
constexpr size_t kModelSeparatorAt = 5;
constexpr size_t kModelVariantAt = 6;
constexpr u32 kModelSeriesScale = 100;
constexpr double kModelMax = 99999;
constexpr double kModelMin = 1;

bool IsNil(const sol::object &o) {
  const sol::type t = o.get_type();
  return t == sol::type::none || t == sol::type::lua_nil;
}

constexpr const char *kLuaMapKey = "reblue.map";

// Call texts the messages name a call by. A movement table names the table
// itself.
constexpr std::string_view kNpcCall = "map.AddNPC";
constexpr std::string_view kLinkCall = "map.AddLink";
constexpr std::string_view kZoneCall = "map.AddZone";
constexpr std::string_view kTeamCall = "map.AddTeam";
constexpr std::string_view kEnemyCall = "map.AddEnemy";
constexpr std::string_view kMovementTable = "movement";
constexpr std::string_view kAboveZero = "a number above zero";
constexpr std::string_view kEntityWhat = "an entity or an entity id";
constexpr std::string_view kModelWhat =
    "a chNNN_MM name, a number or a db.id_chr_table row";

f32 Number(lua_State *L, const sol::object &o, std::string_view call,
           std::string_view name) {
  if (o.get_type() != sol::type::number)
    Raise(L, LuaField::Is(call, name, "a number"));
  const double v = o.as<double>();
  if (!std::isfinite(v))
    Raise(L, LuaField::Is(call, name, "a finite number"));
  return static_cast<f32>(v);
}

void RejectUnknown(lua_State *L, const sol::table &spec, std::string_view call,
                   std::initializer_list<std::string_view> allowed) {
  for (const auto &field : spec) {
    const sol::object key = field.first;
    if (key.get_type() != sol::type::string)
      Raise(L, LuaField::KeysMessage(call));
    const std::string name = key.as<std::string>();
    if (std::find(allowed.begin(), allowed.end(), name) == allowed.end())
      Raise(L, LuaField::NotAFieldMessage(call, name));
  }
}

Vec3 ReadAxes(lua_State *L, const sol::object &position,
              std::string_view call) {
  return LuaVector::Read(L, position, call, "position");
}

void ReadPosition(lua_State *L, const sol::table &spec,
                  EntryDefinition &definition, std::string_view call) {
  const Vec3 axes = ReadAxes(L, spec.get<sol::object>("position"), call);
  definition.x = axes[0];
  definition.y = axes[1];
  definition.z = axes[2];
}

// The movement table of map.AddNPC and Entity:SetMovement: a circle
// of radius around where the NPC stands, a speed the engine holds in half
// steps and a pause level.
SceneMovement ReadMovement(lua_State *L, const sol::object &value,
                           std::string_view call) {
  if (value.get_type() != sol::type::table)
    Raise(L, LuaField::Is(call, "movement",
                          "a table with radius and, if wanted, speed and "
                          "pause"));
  const sol::table spec = value.as<sol::table>();
  RejectUnknown(L, spec, kMovementTable, {"radius", "speed", "pause"});

  SceneMovement movement;
  movement.mode = SceneMoveMode::Wander;
  movement.area = SceneMoveArea::Circle;

  const sol::object radius = spec.get<sol::object>("radius");
  if (IsNil(radius))
    Raise(L, LuaField::Is(kMovementTable, "radius", kAboveZero));
  movement.radius = Number(L, radius, kMovementTable, "radius");
  if (movement.radius <= 0)
    Raise(L, LuaField::Is(kMovementTable, "radius", kAboveZero));

  const sol::object speed = spec.get<sol::object>("speed");
  if (!IsNil(speed)) {
    const f32 step = (Number(L, speed, kMovementTable, "speed") -
                      SceneMovement::kSpeedBase) /
                     SceneMovement::kSpeedPerStep;
    if (step != std::floor(step) || step < 0 ||
        step > static_cast<f32>(SceneMovement::kSpeedStepMax))
      Raise(L, LuaField::Is(kMovementTable, "speed",
                            "one of 1.0, 1.5, 2.0, 2.5, 3.0, 3.5 or 4.0"));
    movement.speedStep = static_cast<u32>(step);
  }

  const sol::object pause = spec.get<sol::object>("pause");
  if (!IsNil(pause)) {
    const f32 level = Number(L, pause, kMovementTable, "pause");
    if (level != std::floor(level) || level < 0 ||
        level > static_cast<f32>(SceneMovement::kPauseLevelMax))
      Raise(L, LuaField::Is(kMovementTable, "pause",
                            "a whole number from 0 to 15"));
    movement.pauseLevel = static_cast<u32>(level);
  }
  return movement;
}

sol::object TypeObject(lua_State *L, SceneEntryType type) {
  const u32 value = static_cast<u32>(type);
  if (const EnumEntry *entry = kEntityTypeSet.Holding(value))
    return sol::make_object(
        L, EnumMember{std::string(kEntityTypeSet.name), entry->value,
                      std::string(entry->name)});
  return sol::make_object(L, static_cast<lua_Integer>(value));
}

std::optional<SceneEntryType> TypeFilter(const sol::object &type) {
  if (type.is<EnumMember>()) {
    const EnumMember &member = type.as<EnumMember &>();
    if (member.set != kEntityTypeSet.name)
      return std::nullopt;
    return static_cast<SceneEntryType>(member.value);
  }
  const std::optional<i64> n =
      Whole(type, 0, std::numeric_limits<u32>::max());
  if (!n)
    return std::nullopt;
  return static_cast<SceneEntryType>(*n);
}

struct TeamHandle {
  Script script;
  u32 id = 0;
};

constexpr double kEnemyIdMax = 99999;

u32 EnemyId(lua_State *L, const sol::object &value, size_t position) {
  const std::string what = "enemies[" + std::to_string(position) + "]";
  const std::string wanted = "a member of " + kEnemySet.Prefix() +
                             ", an enemy id, an enemy row, what "
                             "db.enemy_zako:Add returned or its key";
  u32 id = 0;
  if (const std::optional<u32> added = AddedEnemyId(value)) {
    id = *added;
  } else if (value.get_type() == sol::type::string) {
    Raise(L, what + ": no enemy has key '" + value.as<std::string>() + "'");
  } else if (value.is<MirrorRecord>()) {
    const MirrorRecord &row = value.as<MirrorRecord &>();
    if (!ScriptManTask::EnemyZako().Holds(row) &&
        !ScriptManTask::EnemyBoss().Holds(row))
      Raise(L, LuaField::Is(kTeamCall, what,
                            "a row of db.enemy_zako or "
                            "db.enemy_boss"));
    id = row.Id();
  } else if (value.is<EnumMember>()) {
    const EnumMember &member = value.as<EnumMember &>();
    if (member.set != kEnemySet.name)
      Raise(L, LuaField::Is(kTeamCall, what, wanted));
    id = member.value;
  } else if (value.get_type() == sol::type::number) {
    const double v = value.as<double>();
    if (v != std::floor(v) || v < 1 || v > kEnemyIdMax)
      Raise(L, LuaField::Is(kTeamCall, what, wanted));
    id = static_cast<u32>(v);
  } else {
    Raise(L, LuaField::Is(kTeamCall, what, wanted));
  }
  const MirrorCollection &table = id >= kEnemyBossIdBase
                                      ? ScriptManTask::EnemyBoss()
                                      : ScriptManTask::EnemyZako();
  if (!table.Get(id))
    Raise(L, what + ": no enemy has id " + std::to_string(id));
  return id;
}

constexpr std::string_view kBuildOnly =
    "works inside an OnPreMapLoaded hook or a scene script file function";
constexpr std::string_view kLiveAdd =
    "works inside an OnPreMapLoaded hook, or on a loaded map with no map "
    "change running";
constexpr std::string_view kStockRemove =
    "works on a stock entry inside an OnPreMapLoaded hook or a scene script "
    "file function";
constexpr std::string_view kNoRoom =
    "cannot add an entry to this map, it has no reserved local left for a link "
    "or zone or no room for an entry";
constexpr std::string_view kNoTeamRoom = "cannot add a team to this map";

SceneImage *BuildImage(const Entity &h) {
  return h.building && *h.building ? LuaEntries::Get().Editing(h.script)
                                   : nullptr;
}

std::optional<SceneImageEntry> CurrentEntry(const Entity &h) {
  const SceneImage *image = BuildImage(h);
  if (!image)
    return std::nullopt;
  return image->Entry(h.id);
}

constexpr u32 kNoEntity = 0;

// The entry id an argument names: an entity, or the id itself. A number that
// is no valid id, or an entity made on another scene than stem, names
// kNoEntity. Anything else is nullopt.
std::optional<u32> EntityId(const sol::object &o, std::string_view stem) {
  if (o.is<Entity>()) {
    const Entity &h = o.as<Entity &>();
    return h.stem == stem ? h.id : kNoEntity;
  }
  if (o.get_type() != sol::type::number)
    return std::nullopt;
  const double v = o.as<double>();
  if (v != std::floor(v) || v < 1 || v > std::numeric_limits<u32>::max())
    return kNoEntity;
  return static_cast<u32>(v);
}

Script LiveScript(const Entity &h) {
  if (BuildImage(h))
    return Script();
  const Script current = LuaMods::Get().MapScript();
  return current && h.script && current.Address() == h.script.Address()
             ? h.script
             : Script();
}

constexpr std::string_view kLoadedOnly =
    "works on a loaded map, from OnPostMapLoaded on";
constexpr std::string_view kFieldMapOnly =
    "takes the name of a town, indoor or dungeon map";
constexpr std::string_view kNotCarried =
    "works on an NPC the player is not carrying";
constexpr std::string_view kModelLoaded =
    "works on a chest once its model has loaded";
constexpr std::string_view kShownNPC = "works on an NPC that is shown";
constexpr std::string_view kSpawned =
    "works once the NPC has appeared on the map";
constexpr std::string_view kSteerable =
    "works on an NPC that is shown and not carried, paired with another "
    "character or in model 60900";

// A block stores each bound one below the game.GetChapter value it tests.
constexpr i64 kChapterLow = 1;
constexpr i64 kChapterHigh = 9999; // no upper end

SceneChapters StoredChapters(lua_Integer from, lua_Integer to) {
  return {static_cast<i32>(from - 1), to >= kChapterHigh
                                          ? kSceneOpenChapterMax
                                          : static_cast<i32>(to - 1)};
}

SceneChapters LuaChapters(SceneChapters stored) {
  return {stored.from + 1, stored.to >= kSceneOpenChapterMax
                               ? static_cast<i32>(kChapterHigh)
                               : stored.to + 1};
}

[[noreturn]] void RaiseEntryType(lua_State *L, const Entity &h,
                                 SceneEntryType type) {
  const u32 value = static_cast<u32>(type);
  const EnumEntry *entry = kEntityTypeSet.Holding(value);
  Raise(L, std::format("{} does not take entry {}, which is {}",
                       LuaFunction::Running(L).Call(), h.id,
                       entry ? kEntityTypeSet.Constant(entry->name)
                             : std::to_string(value)));
}

bool EntryAnswer(lua_State *L, const Entity &h, EntryResult result) {
  switch (result) {
  case EntryResult::kDone:
    return true;
  case EntryResult::kUnchanged:
  case EntryResult::kGone:
    return false;
  case EntryResult::kWrongType:
    if (const std::optional<SceneEntryType> type =
            LiveScript(h).EntryType(h.id))
      RaiseEntryType(L, h, *type);
    return false;
  case EntryResult::kCarried:
    return Refuse(L, kNotCarried, false);
  case EntryResult::kNoModel:
    return Refuse(L, kModelLoaded, false);
  case EntryResult::kHidden:
    return Refuse(L, kShownNPC, false);
  case EntryResult::kSpawning:
    return Refuse(L, kSpawned, false);
  case EntryResult::kNotSteerable:
    return Refuse(L, kSteerable, false);
  }
  return false;
}

bool BuildOnlyRefusal(lua_State *L, const Entity &h) {
  if (LiveScript(h).EntryType(h.id))
    Refuse(L, kBuildOnly);
  return false;
}

sol::object VectorOf(lua_State *L, const Vec3 &v) {
  return sol::make_object(L, LuaVector{v[0], v[1], v[2]});
}

constexpr std::string_view kEntityCall = "map.GetEntity";

sol::object LiveEntityOf(lua_State *L, const sol::object &entity) {
  const Script script = LuaMods::Get().MapScript();
  if (!script)
    return Refuse(L, kLuaNeedsMap, Nil(L));
  const std::optional<u32> id = EntityId(entity, script.SceneStem());
  if (!id)
    Raise(L, LuaField::Is(kEntityCall, "entity", kEntityWhat));
  return *id == kNoEntity ? Nil(L) : LuaMap::MakeLive(L, *id);
}

sol::table LiveEntities(lua_State *L) {
  sol::table out = sol::state_view(L).create_table();
  lua_Integer n = 0;
  for (const u32 id : LuaMods::Get().MapScript().EntryIds()) {
    const sol::object live = LuaMap::MakeLive(L, id);
    if (!IsNil(live))
      out[++n] = live;
  }
  return out;
}

bool RemoveOne(const Script &script, u32 id) {
  return LuaEntries::Get().RemoveEntry(script, id);
}

f32 ReadFacing(lua_State *L, const sol::table &spec, std::string_view call) {
  const sol::object facing = spec.get<sol::object>("facing");
  return IsNil(facing) ? 0.0f : Number(L, facing, call, "facing");
}

u32 ModelFromName(lua_State *L, std::string name) {
  name = rex::string::utf8_lower_ascii(name);
  const bool shaped = name.size() == kModelNameLength &&
                      name.starts_with("ch") && name[kModelSeparatorAt] == '_' &&
                      std::all_of(name.begin() + kModelSeriesAt,
                                  name.begin() + kModelSeparatorAt, IsDigit) &&
                      IsDigit(name[kModelVariantAt]) &&
                      IsDigit(name[kModelVariantAt + 1]);
  if (!shaped)
    Raise(L, "model '" + name + "' is not a chNNN_MM name");
  const u32 series =
      static_cast<u32>(std::stoi(name.substr(kModelSeriesAt, kModelSeriesDigits)));
  const u32 variant = static_cast<u32>(std::stoi(name.substr(kModelVariantAt)));
  const u32 number = series * kModelSeriesScale + variant;
  if (number == 0)
    Raise(L, "model '" + name + "' is not a visible character");
  return number;
}

bool IsModelRow(const sol::object &value) {
  return value.is<MirrorRecord>() &&
         value.as<MirrorRecord &>().Collection() == &GameTables::IdChrTable();
}

u32 ModelNumber(lua_State *L, const sol::object &model,
                std::string_view call) {
  if (IsModelRow(model)) {
    const MirrorRecord &row = model.as<MirrorRecord &>();
    const MirrorField *chrId = GameTables::IdChrTable().Type().Field("chr_id");
    const std::optional<std::string> name =
        chrId ? row.Text(*chrId) : std::nullopt;
    if (!name)
      Raise(L, "the db.id_chr_table row no longer names a character");
    return ModelFromName(L, *name);
  }

  if (model.get_type() == sol::type::number) {
    const double v = model.as<double>();
    if (v != std::floor(v) || v < kModelMin || v > kModelMax)
      Raise(L, LuaField::Is(call, "model", "a whole number from 1 to 99999"));
    return static_cast<u32>(v);
  }

  if (model.get_type() == sol::type::string)
    return ModelFromName(L, model.as<std::string>());

  Raise(L, LuaField::Is(call, "model", kModelWhat));
}

u32 ReadModel(lua_State *L, const sol::table &spec, std::string_view call) {
  const sol::object model = spec.get<sol::object>("model");
  if (IsNil(model))
    Raise(L, LuaField::Is(call, "model", kModelWhat));
  return ModelNumber(L, model, call);
}

std::optional<sol::main_protected_function>
ReadCallback(lua_State *L, const sol::table &spec, const char *field,
             std::string_view call) {
  const sol::object fn = spec.get<sol::object>(field);
  if (IsNil(fn))
    return std::nullopt;
  if (fn.get_type() != sol::type::function)
    Raise(L, LuaField::Is(call, field, "a function"));
  return fn.as<sol::main_protected_function>();
}

// Entry ids and reserved locals sit outside everything a shipped scene uses.
// The highest shipped entry id is 446 and the highest local is 207.
constexpr u32 kFirstEntryId = 1000;
constexpr u32 kFirstReservedLocal = 255;
constexpr u32 kReservedLocalCount = 48;

constexpr u32 kNoLocal = 0;

bool AddDefined(SceneImage &image, const DefinedEntry &e) {
  switch (e.definition.kind) {
  case EntryKind::Npc:
    return image.AddNPC(e);
  case EntryKind::Link:
    return image.AddLink(e);
  case EntryKind::Zone:
    return image.AddZone(e);
  case EntryKind::Enemy:
    return image.AddEnemy(e);
  }
  return false;
}

bool NeedsLocal(EntryKind kind) {
  return kind == EntryKind::Link || kind == EntryKind::Zone;
}

void Discard(const Script &script) {
  LuaEntries::Get().Drop(script);
  LuaMods::Get().DropMap(script);
}

class EditScope {
public:
  EditScope(LuaEntries &entries, const Script &script, SceneImage &image,
            TeamImage &teams)
      : entries_(entries) {
    entries_.BeginEdit(script, image, teams);
  }
  ~EditScope() { entries_.EndEdit(); }
  EditScope(const EditScope &) = delete;
  EditScope &operator=(const EditScope &) = delete;

private:
  LuaEntries &entries_;
};

} // namespace

LuaEntries &LuaEntries::Get() {
  static LuaEntries instance;
  return instance;
}

void LuaEntries::Reset() {
  editing_ = nullptr;
  editingTeams_ = nullptr;
  editingScript_ = 0;
  unedited_.clear();
  scripts_.clear();
}

void LuaEntries::BeginEdit(const Script &script, SceneImage &image,
                           TeamImage &teams) {
  editing_ = &image;
  editingTeams_ = &teams;
  editingScript_ = script.UID();
}

void LuaEntries::EndEdit() {
  editing_ = nullptr;
  editingTeams_ = nullptr;
  editingScript_ = 0;
}

std::optional<u32> LuaEntries::DefineTeam(const Script &script,
                                            std::span<const u32> enemies,
                                            const std::string &owner) {
  if (!editingTeams_ || editingScript_ != script.UID())
    return std::nullopt;
  const u32 index = editingTeams_->AddTeam(enemies);
  scripts_[script.UID()].teams.push_back({index, owner});
  return index;
}

std::span<const DefinedTeam> LuaEntries::Teams(const Script &script) const {
  const auto it = scripts_.find(script.UID());
  if (it == scripts_.end())
    return {};
  return it->second.teams;
}

SceneImage *LuaEntries::Editing(const Script &script) const {
  return editing_ && editingScript_ == script.UID() ? editing_ : nullptr;
}

u32 LuaEntries::Define(const Script &script, const EntryDefinition &definition,
                       const std::string &owner) {
  SceneImage *image = Editing(script);
  if (!image)
    return 0;
  std::vector<DefinedEntry> &list = scripts_[script.UID()].defined;
  DefinedEntry entry;
  entry.owner = owner;
  entry.id = kFirstEntryId +
              static_cast<u32>(std::count_if(
                  list.begin(), list.end(),
                  [](const DefinedEntry &e) { return !e.stock; }));
  entry.definition = definition;
  entry.local = kNoLocal;

  if (NeedsLocal(definition.kind)) {
    const auto reserved = static_cast<u32>(std::count_if(
        list.begin(), list.end(), [](const DefinedEntry &e) {
          return !e.stock && NeedsLocal(e.definition.kind);
        }));
    if (reserved >= kReservedLocalCount)
      return 0;
    entry.local = kFirstReservedLocal - reserved;
  }

  if (!AddDefined(*image, entry))
    return 0;
  list.push_back(entry);
  return entry.id;
}

u32 LuaEntries::DefineLive(const Script &script,
                           const EntryDefinition &definition,
                           const std::string &owner) {
  if (definition.kind != EntryKind::Npc)
    return 0;
  const std::span<const DefinedEntry> defined = Defined(script);
  const std::vector<u32> taken = script.EntryIds();
  DefinedEntry entry;
  entry.id = kFirstEntryId +
             static_cast<u32>(std::count_if(
                 defined.begin(), defined.end(),
                 [](const DefinedEntry &e) { return !e.stock; }));
  while (std::find(taken.begin(), taken.end(), entry.id) != taken.end())
    ++entry.id;
  entry.definition = definition;
  entry.owner = owner;
  entry.runtime = true;
  Script live = script;
  if (!live.AddNPC(entry))
    return 0;
  scripts_[script.UID()].defined.push_back(entry);
  return entry.id;
}

bool LuaEntries::RemoveLive(const Script &script, u32 entryId) {
  DefinedEntry *entry = FindMutable(script, entryId);
  if (!entry || !entry->runtime)
    return false;
  entry->removed = true;
  LuaMods::Get().DropEntry(script, entryId);
  return true;
}

bool LuaEntries::RemoveEntry(const Script &script, u32 entryId) {
  SceneImage *image = Editing(script);
  if (!image || !image->RemoveEntry(entryId))
    return false;
  if (DefinedEntry *entry = FindMutable(script, entryId)) {
    entry->removed = true;
    LuaMods::Get().DropEntry(script, entryId);
  }
  return true;
}

bool LuaEntries::SetPosition(const Script &script, u32 entryId, f32 x, f32 y,
                             f32 z) {
  SceneImage *image = Editing(script);
  if (!image || !image->SetPosition(entryId, x, y, z))
    return false;
  if (DefinedEntry *entry = FindMutable(script, entryId)) {
    entry->definition.x = x;
    entry->definition.y = y;
    entry->definition.z = z;
  }
  return true;
}

bool LuaEntries::SetFacing(const Script &script, u32 entryId, f32 degrees) {
  SceneImage *image = Editing(script);
  if (!image || !image->SetFacing(entryId, degrees))
    return false;
  if (DefinedEntry *entry = FindMutable(script, entryId))
    entry->definition.facing = degrees;
  return true;
}

bool LuaEntries::SetModel(const Script &script, u32 entryId, u32 model) {
  SceneImage *image = Editing(script);
  if (!image || !image->SetModel(entryId, model))
    return false;
  if (DefinedEntry *entry = FindMutable(script, entryId))
    entry->definition.model = model;
  return true;
}

bool LuaEntries::SetRadius(const Script &script, u32 entryId, f32 radius) {
  SceneImage *image = Editing(script);
  if (!image || !image->SetRadius(entryId, radius))
    return false;
  if (DefinedEntry *entry = FindMutable(script, entryId))
    entry->definition.radius = radius;
  return true;
}

bool LuaEntries::SetChapters(const Script &script, u32 entryId,
                             SceneChapters chapters) {
  SceneImage *image = Editing(script);
  return image && image->SetChapters(entryId, chapters);
}

bool LuaEntries::SetName(const Script &script, u32 entryId,
                         const std::string &name) {
  const SceneImage *image = Editing(script);
  if (!image)
    return false;
  const auto entry = image->Entry(entryId);
  if (!entry || entry->type != SceneEntryType::Spawn)
    return false;
  if (DefinedEntry *defined = FindMutable(script, entryId))
    defined->definition.name = name;
  scripts_[script.UID()].stockNames[entryId] = name;
  return true;
}

std::string_view LuaEntries::Name(const Script &script, u32 entryId) const {
  if (const DefinedEntry *entry = Find(script, entryId);
      entry && !entry->definition.name.empty())
    return entry->definition.name;
  const auto it = scripts_.find(script.UID());
  if (it == scripts_.end())
    return {};
  const auto name = it->second.stockNames.find(entryId);
  return name == it->second.stockNames.end() ? std::string_view{}
                                             : name->second;
}

bool LuaEntries::ClaimScript(const Script &script, u32 entryId,
                             const std::string &owner) {
  SceneImage *image = Editing(script);
  if (!image)
    return false;
  const auto entry = image->Entry(entryId);
  if (!entry)
    return false;
  if (DefinedEntry *existing = FindMutable(script, entryId)) {
    if (existing->stock)
      existing->owner = owner;
    return true;
  }

  EntryKind kind = EntryKind::Npc;
  switch (entry->type) {
  case SceneEntryType::Spawn:
    kind = EntryKind::Npc;
    break;
  case SceneEntryType::Link:
    kind = EntryKind::Link;
    break;
  case SceneEntryType::Zone:
    kind = EntryKind::Zone;
    break;
  default:
    return false;
  }

  std::vector<u32> placeholder;
  SceneImage::AppendRecord(placeholder, SceneOp::CloseDialogue,
                           {SceneImage::kNoOperand, SceneImage::kNoOperand});
  if (image->ReplaceScripts(entryId, placeholder) == 0)
    return false;

  DefinedEntry stock;
  stock.id = entryId;
  stock.definition.kind = kind;
  stock.definition.x = entry->x;
  stock.definition.y = entry->y;
  stock.definition.z = entry->z;
  stock.definition.facing = entry->facing;
  stock.definition.radius = entry->radius;
  stock.definition.model = image->Model(entryId).value_or(0);
  stock.definition.name = std::string(Name(script, entryId));
  stock.local = kNoLocal;
  stock.owner = owner;
  stock.stock = true;
  scripts_[script.UID()].defined.push_back(std::move(stock));
  return true;
}

bool LuaEntries::Spent(const Script &script, u32 entryId) const {
  const auto it = scripts_.find(script.UID());
  return it != scripts_.end() && it->second.spent.contains(entryId);
}

void LuaEntries::SetSpent(const Script &script, u32 entryId) {
  scripts_[script.UID()].spent.insert(entryId);
}

bool LuaEntries::IsLuaEntry(const Script &script, u32 entryId) const {
  return Find(script, entryId) != nullptr;
}

DefinedEntry *LuaEntries::FindMutable(const Script &script, u32 entryId) {
  const auto it = scripts_.find(script.UID());
  if (it == scripts_.end())
    return nullptr;
  std::vector<DefinedEntry> &list = it->second.defined;
  const auto found =
      std::find_if(list.begin(), list.end(), [&](const DefinedEntry &e) {
        return e.id == entryId && !e.removed;
      });
  return found == list.end() ? nullptr : &*found;
}

const DefinedEntry *LuaEntries::Find(const Script &script,
                                      u32 entryId) const {
  return const_cast<LuaEntries *>(this)->FindMutable(script, entryId);
}

std::span<const DefinedEntry> LuaEntries::Defined(const Script &script) const {
  const auto it = scripts_.find(script.UID());
  if (it == scripts_.end())
    return {};
  return it->second.defined;
}

void LuaEntries::Drop(const Script &script) {
  if (!script.UID())
    return;
  scripts_.erase(script.UID());
  Script::ClearHidden(script);
}

void LuaEntries::Rebind(const Script &script) {
  const auto it = scripts_.find(script.UID());
  std::optional<SceneImage> scratch;
  if (it != scripts_.end() && !it->second.stock.empty())
    scratch = SceneImage::Parse(it->second.stock);
  if (!scratch) {
    LuaMods::Get().RunMapInit(script, true);
    return;
  }
  TeamImage teams;
  const EditScope scope(*this, script, *scratch, teams);
  LuaMods::Get().RunMapInit(script, true);
}

void LuaEntries::Rewrite(
    const Script &script, std::span<const u8> image,
    const std::function<bool(std::span<const u8>)> &install) {
  const LuaMods &mods = LuaMods::Get();
  const bool sceneScript = mods.HasSceneScript(script);
  if (!sceneScript && !mods.HasMapInit())
    return;
  const std::string stem = script.Name();
  if (!sceneScript) {
    AreaCategory area = AreaCategory::Bg;
    u32 combined = 0;
    if (StageRecord::ParseName(stem, area, combined) != StemResult::Ok)
      return;
  }
  if (!SceneImage::SupportedVersion(image))
    return;

  auto parsed = SceneImage::Parse(image);
  if (!parsed || !parsed->RoundTrips(image)) {
    if (sceneScript)
      REXBD_WARN("lua entries: scene {} does not round trip, left untouched",
                 stem);
    else if (unedited_.insert(stem).second)
      REXBD_WARN("lua entries: scene {} cannot be edited, OnPreMapLoaded "
                 "entries are not added to it",
                 stem);
    return;
  }

  Discard(script);
  scripts_[script.UID()].stock.assign(image.begin(), image.end());
  const size_t stockCount = parsed->EntryCount();
  TeamImage teams(script.EneEmit().Teams());
  const size_t stockTeams = teams.TeamCount();
  {
    const EditScope scope(*this, script, *parsed, teams);
    LuaMods::Get().RunMapInit(script, false);
  }

  if (teams.TeamCount() != stockTeams) {
    if (Script(script).EneEmit().SetTeams(teams.Write()))
      REXBD_DEBUG("lua entries: {} gained {} enemy teams", stem,
                  teams.TeamCount() - stockTeams);
    else
      REXBD_WARN("lua entries: {} could not take its new enemy teams, the "
                 "enemies of those teams will not appear",
                 stem);
  }

  if (parsed->RoundTrips(image))
    return;

  const std::vector<u8> grown = parsed->Write();
  if (!install(grown)) {
    REXBD_WARN("lua entries: scene {} could not allocate {} bytes, left "
               "untouched",
               stem, grown.size());
    Discard(script);
    return;
  }

  const std::span<const DefinedEntry> defined = Defined(script);
  const size_t added = static_cast<size_t>(std::count_if(
      defined.begin(), defined.end(),
      [](const DefinedEntry &e) { return !e.removed && !e.stock; }));
  const size_t removed = stockCount + added - parsed->EntryCount();
  REXBD_DEBUG("lua entries: {} gained {} and lost {} entries, image {} bytes",
              stem, added, removed, grown.size());
}

void LuaEntries::OnSceneFreed(const Script &script) {
  if (Any())
    LuaMods::Get().DropMap(script);
  else
    Drop(script);
}

struct LuaMap::Run {
  Script script;
  bool alive = true;
};

std::shared_ptr<LuaMap::Run> LuaMap::BuildRun() const {
  return run_ && run_->alive ? run_ : nullptr;
}

EntrySpeaker LuaMap::Speaker(lua_State *L, int index, const Script &script) {
  const sol::object value = sol::stack::get<sol::object>(L, index);
  EntrySpeaker speaker;
  if (value.is<Entity>()) {
    const u32 id = EntityId(value, script.SceneStem()).value_or(kNoEntity);
    if (id == kNoEntity)
      Raise(L, "speaker is an entity of another map");
    if (script.EntryType(id) != SceneEntryType::Spawn)
      Raise(L, "speaker entity " + std::to_string(id) +
                   " is not an npc that is up on this map");
    speaker.model = NpcTask(script.FindEntry(id).Runtime()).Chara().SlotId();
    if (speaker.model == 0)
      Raise(L, "speaker entity " + std::to_string(id) + " has no character");
    speaker.name = std::string(LuaEntries::Get().Name(script, id));
    return speaker;
  }
  const sol::type type = value.get_type();
  if (type != sol::type::string && type != sol::type::number &&
      !IsModelRow(value))
    Raise(L, "speaker must be an entity, a chNNN_MM name, a model number or "
             "a db.id_chr_table row");
  speaker.model = ModelNumber(L, value, "speaker");
  return speaker;
}

std::optional<u32> LuaMap::Add(lua_State *L, const Run &run,
                               const EntryDefinition &definition,
                               std::optional<sol::main_protected_function> fn) {
  if (!run.alive)
    Raise(L, std::format("{} {}", LuaFunction::Running(L).Call(), kBuildOnly));
  if (rebind_) {
    if (rebind_->mismatch || rebind_->next >= rebind_->expected.size() ||
        rebind_->expected[rebind_->next].kind != definition.kind) {
      rebind_->mismatch = true;
      return 0;
    }
    const Expected &expected = rebind_->expected[rebind_->next++];
    if (fn && !expected.removed)
      rebind_->bound.emplace_back(expected.id, std::move(*fn));
    return expected.id;
  }
  const u32 id = LuaEntries::Get().Define(run.script, definition, folder_);
  if (id == 0) {
    Refuse(L, kNoRoom);
    return std::nullopt;
  }
  if (fn)
    functions_[{run.script.UID(), id}] = std::move(*fn);
  return id;
}

sol::object LuaMap::AddLive(lua_State *L, const EntryDefinition &definition,
                            std::optional<sol::main_protected_function> fn) {
  const Script script = Game::Get().ScriptManTask().Script();
  const u32 id =
      script ? LuaEntries::Get().DefineLive(script, definition, folder_) : 0;
  if (id == 0)
    return Refuse(L, kLiveAdd, Nil(L));
  if (fn)
    functions_[{script.UID(), id}] = std::move(*fn);
  return sol::make_object(L, Entity{script, id, script.SceneStem(), nullptr});
}

bool LuaMap::RemoveLive(const Script &script, u32 entryId) {
  if (!LuaEntries::Get().RemoveLive(script, entryId))
    return false;
  LuaRunner &runner = LuaRunner::Get();
  if (!runner.HideDeferred(script, entryId) &&
      !runner.DeferHide(script, entryId)) {
    Script live = script;
    live.HideEntry(entryId);
  }
  return true;
}

std::optional<u32> LuaMap::Team(lua_State *L, const Run &run,
                                std::span<const u32> enemies) {
  if (!run.alive)
    Raise(L, std::format("{} {}", LuaFunction::Running(L).Call(), kBuildOnly));
  if (rebind_) {
    if (rebind_->nextTeam >= rebind_->teams.size()) {
      rebind_->mismatch = true;
      return 0;
    }
    return rebind_->teams[rebind_->nextTeam++];
  }
  const std::optional<u32> index =
      LuaEntries::Get().DefineTeam(run.script, enemies, folder_);
  if (!index) {
    Refuse(L, kNoTeamRoom);
    return std::nullopt;
  }
  return *index;
}

u32 LuaMap::EnemyEntry(lua_State *L, int index, const Script &script) {
  const sol::object value = sol::stack::get<sol::object>(L, index);
  const std::optional<u32> id = EntityId(value, script.SceneStem());
  if (!id)
    Raise(L, "battle takes an enemy entity or its entity id");
  if (*id == kNoEntity)
    Raise(L, "battle: the enemy is not an entity of this map");
  if (script.EntryType(*id) != SceneEntryType::Enemy)
    Raise(L, "battle: entity " + std::to_string(*id) + " is not an enemy");
  if (!script.EnemyReady(*id))
    Raise(L, "battle: enemy entity " + std::to_string(*id) +
                 " has no enemies on the field, its team may be missing");
  return *id;
}

void LuaMap::BeginRebind(const Script &script) {
  Rebind rebind;
  for (const DefinedEntry &e : LuaEntries::Get().Defined(script))
    if (e.owner == folder_ && !e.stock && !e.runtime)
      rebind.expected.push_back({e.id, e.definition.kind, e.removed});
  for (const DefinedTeam &team : LuaEntries::Get().Teams(script))
    if (team.owner == folder_)
      rebind.teams.push_back(team.index);
  rebind_ = std::move(rebind);
}

bool LuaMap::EndRebind(const Script &script) {
  if (!rebind_)
    return true;
  Rebind rebind = std::move(*rebind_);
  rebind_.reset();

  Drop(script);
  if (rebind.mismatch || rebind.next != rebind.expected.size())
    return false;
  for (auto &[id, fn] : rebind.bound)
    functions_[{script.UID(), id}] = std::move(fn);
  for (auto &[id, fn] : rebind.assigned) {
    LuaMods::Get().DropEntry(script, id);
    functions_[{script.UID(), id}] = std::move(fn);
  }
  return true;
}

void LuaMap::Replace(const Script &script, u32 entryId,
                     sol::main_protected_function fn) {
  if (rebind_) {
    if (LuaEntries::Get().Find(script, entryId))
      rebind_->assigned.emplace_back(entryId, std::move(fn));
    return;
  }
  if (!LuaEntries::Get().ClaimScript(script, entryId, folder_)) {
    REXBD_WARN("lua [{}] entry {} has no script block to replace, its function "
               "will not run",
               folder_, entryId);
    return;
  }
  LuaMods::Get().DropEntry(script, entryId);
  functions_[{script.UID(), entryId}] = std::move(fn);
}

void LuaMap::Begin(const Script &script) {
  run_ = std::make_shared<Run>();
  run_->script = script;
}

LuaMap &LuaMap::Current(lua_State *L) {
  lua_getfield(L, LUA_REGISTRYINDEX, kLuaMapKey);
  auto *map = static_cast<LuaMap *>(lua_touserdata(L, -1));
  lua_pop(L, 1);
  return *map;
}

sol::object LuaMap::HandleOf(lua_State *L, const std::shared_ptr<Run> &run,
                             u32 id) {
  return sol::make_object(
      L, Entity{run->script, id, run->script.SceneStem(),
                std::shared_ptr<bool>(run, &run->alive)});
}

sol::object LuaMap::LuaAddNPC(sol::this_state ts, sol::table definition) {
  lua_State *L = ts.L;
  LuaMap &self = Current(L);
  RejectUnknown(L, definition, kNpcCall,
                {"position", "facing", "model", "name", "on_talk", "movement"});
  EntryDefinition entry;
  entry.kind = EntryKind::Npc;
  ReadPosition(L, definition, entry, kNpcCall);
  entry.facing = ReadFacing(L, definition, kNpcCall);
  entry.model = ReadModel(L, definition, kNpcCall);
  const sol::object movement = definition.get<sol::object>("movement");
  if (!IsNil(movement))
    entry.movement = ReadMovement(L, movement, kNpcCall);
  const sol::object name = definition.get<sol::object>("name");
  if (!IsNil(name)) {
    if (name.get_type() != sol::type::string)
      Raise(L, LuaField::Is(kNpcCall, "name", "text"));
    entry.name = name.as<std::string>();
  }
  std::optional<sol::main_protected_function> onTalk =
      ReadCallback(L, definition, "on_talk", kNpcCall);
  if (!self.run_ || !self.run_->alive)
    return self.AddLive(L, entry, std::move(onTalk));
  const std::shared_ptr<Run> run = self.run_;
  const std::optional<u32> id = self.Add(L, *run, entry, std::move(onTalk));
  if (!id)
    return Nil(L);
  return HandleOf(L, run, *id);
}

sol::object LuaMap::LuaAddLink(sol::this_state ts, sol::table definition) {
  lua_State *L = ts.L;
  LuaMap &self = Current(L);
  const std::shared_ptr<Run> run = self.BuildRun();
  if (!run)
    return Refuse(L, kBuildOnly, Nil(L));
  RejectUnknown(L, definition, kLinkCall, {"position", "facing", "on_open"});
  EntryDefinition entry;
  entry.kind = EntryKind::Link;
  ReadPosition(L, definition, entry, kLinkCall);
  entry.facing = ReadFacing(L, definition, kLinkCall);
  const std::optional<u32> id = self.Add(
      L, *run, entry, ReadCallback(L, definition, "on_open", kLinkCall));
  if (!id)
    return Nil(L);
  return HandleOf(L, run, *id);
}

sol::object LuaMap::LuaAddZone(sol::this_state ts, sol::table definition) {
  lua_State *L = ts.L;
  LuaMap &self = Current(L);
  const std::shared_ptr<Run> run = self.BuildRun();
  if (!run)
    return Refuse(L, kBuildOnly, Nil(L));
  RejectUnknown(L, definition, kZoneCall, {"position", "radius", "on_enter"});
  EntryDefinition entry;
  entry.kind = EntryKind::Zone;
  ReadPosition(L, definition, entry, kZoneCall);
  entry.radius =
      Number(L, definition.get<sol::object>("radius"), kZoneCall, "radius");
  if (entry.radius <= 0)
    Raise(L, LuaField::Is(kZoneCall, "radius", kAboveZero));
  const std::optional<u32> id = self.Add(
      L, *run, entry, ReadCallback(L, definition, "on_enter", kZoneCall));
  if (!id)
    return Nil(L);
  return HandleOf(L, run, *id);
}

sol::object LuaMap::LuaAddTeam(sol::this_state ts, sol::table definition) {
  lua_State *L = ts.L;
  LuaMap &self = Current(L);
  const std::shared_ptr<Run> run = self.BuildRun();
  if (!run)
    return Refuse(L, kBuildOnly, Nil(L));
  RejectUnknown(L, definition, kTeamCall, {"enemies"});
  const sol::object list = definition.get<sol::object>("enemies");
  if (list.get_type() != sol::type::table)
    Raise(L, LuaField::Is(kTeamCall, "enemies",
                          "a list of " + kEnemySet.Prefix() +
                              " members, enemy ids, enemy rows or zako "
                              "variants"));
  const sol::table members = list.as<sol::table>();
  const size_t count = members.size();
  if (count == 0)
    Raise(L, "a team needs at least one enemy");
  if (count > TeamImage::kMaxEnemies)
    Raise(L, "a team holds at most " + std::to_string(TeamImage::kMaxEnemies) +
                 " enemies, " + std::to_string(count) + " given");
  std::vector<u32> enemies;
  for (size_t i = 1; i <= count; ++i)
    enemies.push_back(EnemyId(L, members.get<sol::object>(i), i));
  const std::optional<u32> index = self.Team(L, *run, enemies);
  if (!index)
    return Nil(L);
  return sol::make_object(L, TeamHandle{run->script, *index});
}

sol::object LuaMap::LuaAddEnemy(sol::this_state ts, sol::table definition) {
  lua_State *L = ts.L;
  LuaMap &self = Current(L);
  const std::shared_ptr<Run> run = self.BuildRun();
  if (!run)
    return Refuse(L, kBuildOnly, Nil(L));
  RejectUnknown(L, definition, kEnemyCall, {"position", "facing", "team"});
  EntryDefinition entry;
  entry.kind = EntryKind::Enemy;
  ReadPosition(L, definition, entry, kEnemyCall);
  entry.facing = ReadFacing(L, definition, kEnemyCall);
  const sol::object team = definition.get<sol::object>("team");
  if (!team.is<TeamHandle>())
    Raise(L, LuaField::Is(kEnemyCall, "team",
                          "a team that map.AddTeam returned"));
  const TeamHandle &handle = team.as<TeamHandle &>();
  if (handle.script.UID() != run->script.UID())
    Raise(L, "team was made for another map");
  entry.team = handle.id;
  const std::optional<u32> id = self.Add(L, *run, entry, std::nullopt);
  if (!id)
    return Nil(L);
  return HandleOf(L, run, *id);
}

bool LuaMap::LuaRemove(sol::this_state ts, sol::object entity) {
  LuaMap &self = Current(ts.L);
  if (!self.run_ || !self.run_->alive) {
    const Script script = Game::Get().ScriptManTask().Script();
    const std::optional<u32> id = EntityId(entity, script.SceneStem());
    if (!id)
      Raise(ts.L, LuaField::Is("map.Remove", "entity", kEntityWhat));
    if (RemoveLive(script, *id))
      return true;
    const std::span<const DefinedEntry> defined =
        LuaEntries::Get().Defined(script);
    const bool added = std::any_of(
        defined.begin(), defined.end(),
        [&](const DefinedEntry &e) { return e.id == *id && e.runtime; });
    if (!added)
      return Refuse(ts.L, kStockRemove, false);
    return false;
  }
  const std::shared_ptr<Run> run = self.BuildRun();
  const std::optional<u32> id =
      EntityId(entity, Script(run->script).SceneStem());
  if (!id)
    Raise(ts.L, LuaField::Is("map.Remove", "entity", kEntityWhat));
  if (self.rebind_)
    return false;
  return RemoveOne(run->script, *id);
}

sol::object LuaMap::LuaGetEntity(sol::this_state ts, sol::object entity) {
  LuaMap &self = Current(ts.L);
  if (!self.run_ || !self.run_->alive)
    return LiveEntityOf(ts.L, entity);
  const std::shared_ptr<Run> run = self.run_;
  const std::optional<u32> id =
      EntityId(entity, Script(run->script).SceneStem());
  if (!id)
    Raise(ts.L, LuaField::Is(kEntityCall, "entity", kEntityWhat));
  const SceneImage *image = LuaEntries::Get().Editing(run->script);
  if (*id == kNoEntity || !image || !image->Entry(*id))
    return Nil(ts.L);
  return HandleOf(ts.L, run, *id);
}

sol::table LuaMap::LuaGetEntities(sol::this_state ts) {
  LuaMap &self = Current(ts.L);
  if (!self.run_ || !self.run_->alive)
    return LiveEntities(ts.L);
  const std::shared_ptr<Run> run = self.run_;
  sol::table out = sol::state_view(ts.L).create_table();
  lua_Integer n = 0;
  if (const SceneImage *image = LuaEntries::Get().Editing(run->script))
    for (const SceneImageEntry &entry : image->Entries())
      out[++n] = HandleOf(ts.L, run, entry.id);
  return out;
}

sol::object LuaMap::LuaGetLocations(sol::this_state ts, sol::object stem) {
  std::vector<ItemLocationKey> locations;
  if (IsNil(stem)) {
    const Script script = LuaMods::Get().MapScript();
    if (!script)
      return Refuse(ts.L, kLuaNeedsMap, Nil(ts.L));
    locations = Gimmicks::Get().Locations(script.Name());
  } else {
    if (stem.get_type() != sol::type::string) {
      const LuaFunction &function = LuaFunction::Running(ts.L);
      Raise(ts.L, function.args[0].Message(function.Call()));
    }
    const std::string name = stem.as<std::string>();
    AreaCategory category = AreaCategory::Gr;
    u32 combinedNum = 0;
    if (StageRecord::ParseName(name, category, combinedNum) != StemResult::Ok)
      return Refuse(ts.L, kFieldMapOnly, Nil(ts.L));
    std::optional<std::vector<ItemLocationKey>> stock =
        Gimmicks::Get().StockLocations(name);
    if (!stock)
      return Refuse(ts.L, std::format("found no scene file for {}", name),
                    Nil(ts.L));
    locations = std::move(*stock);
  }
  sol::table out = sol::state_view(ts.L).create_table();
  lua_Integer n = 0;
  for (const ItemLocationKey &location : locations) {
    PushItemLocation(ts.L, location);
    out[++n] = sol::stack::pop<sol::object>(ts.L);
  }
  return out;
}

sol::table LuaMap::LuaGetNames(sol::this_state ts) {
  sol::table out = sol::state_view(ts.L).create_table();
  lua_Integer n = 0;
  for (const AreaCategory category :
       {AreaCategory::Bg, AreaCategory::Bi, AreaCategory::Dg})
    for (const std::string &name : StageRecord::Names(category))
      if (Gimmicks::Get().StockLocations(name))
        out[++n] = name;
  return out;
}

bool LuaMap::LuaShowMessage(sol::this_state ts, sol::object message,
                            sol::object count) {
  lua_State *L = ts.L;
  const LuaFunction &function = LuaFunction::Running(L);
  if (!LuaMods::Get().MapScript())
    return Refuse(L, kLuaNeedsMap, false);
  GmkWindow &window = GmkWindow::Get();
  const std::string full =
      std::format("holds {} waiting messages at most", GmkWindow::kMaxWaiting);
  if (message.get_type() == sol::type::string) {
    if (!IsNil(count))
      Raise(L, LuaField::Is(function.Call(), "count",
                            "given with an item only"));
    std::vector<std::u16string> pages =
        MessageRecord::TextPages(message.as<std::string>());
    if (pages.empty())
      return Refuse(L, "has no text to show", false);
    if (pages.size() > 1)
      return Refuse(L, "shows one window of three rows at most", false);
    if (!window.ShowText(std::move(pages.front())))
      return Refuse(L, full, false);
    return true;
  }
  message.push(L);
  const std::optional<lua_Integer> id = ItemIdAt(L, -1);
  lua_pop(L, 1);
  if (!id || *id <= 0 || *id > static_cast<lua_Integer>(UINT32_MAX) ||
      !GameTables::ItemTable().Get(static_cast<u32>(*id)))
    Raise(L, function.args[0].Message(function.Call()));
  const u32 n = IsNil(count) ? 1 : static_cast<u32>(count.as<lua_Integer>());
  if (!window.ShowItem(static_cast<u32>(*id), n))
    return Refuse(L, full, false);
  return true;
}

sol::optional<lua_Integer> LuaMap::LuaClear(sol::this_state ts,
                                            sol::object type) {
  lua_State *L = ts.L;
  LuaMap &self = Current(L);
  const std::shared_ptr<Run> run = self.BuildRun();
  if (!run)
    return Refuse(L, kBuildOnly, sol::optional<lua_Integer>{});
  std::optional<SceneEntryType> filter;
  if (!IsNil(type)) {
    filter = TypeFilter(type);
    if (!filter) {
      const LuaFunction &function = LuaFunction::Running(L);
      Raise(L, function.args[0].Message(function.Call()));
    }
  }
  lua_Integer removed = 0;
  const SceneImage *image = LuaEntries::Get().Editing(run->script);
  if (self.rebind_ || !image)
    return removed;
  for (const SceneImageEntry &entry : image->Entries()) {
    const bool match = filter ? entry.type == *filter
                              : entry.type != SceneEntryType::Warp;
    if (match && LuaEntries::Get().RemoveEntry(run->script, entry.id))
      ++removed;
  }
  return removed;
}

namespace {

constexpr std::array<LuaField, 1> kAddNPCArgs{{
    {.name = "definition",
     .type = FieldType::kBlock,
     .required = true,
     .text = "The NPC to add.",
     .table = "NPCDefinition"},
}};
constexpr std::array<LuaField, 1> kAddLinkArgs{{
    {.name = "definition",
     .type = FieldType::kBlock,
     .required = true,
     .text = "The link to add.",
     .table = "LinkDefinition"},
}};
constexpr std::array<LuaField, 1> kAddZoneArgs{{
    {.name = "definition",
     .type = FieldType::kBlock,
     .required = true,
     .text = "The zone to add.",
     .table = "ZoneDefinition"},
}};
constexpr std::array<LuaField, 1> kAddTeamArgs{{
    {.name = "definition",
     .type = FieldType::kBlock,
     .required = true,
     .text = "The enemies of the new team.",
     .table = "TeamDefinition"},
}};
constexpr std::array<LuaField, 1> kAddEnemyArgs{{
    {.name = "definition",
     .type = FieldType::kBlock,
     .required = true,
     .text = "The enemy entry to add.",
     .table = "EnemyDefinition"},
}};
constexpr std::array<LuaField, 1> kEntityArgs{{
    {.name = "entity",
     .type = FieldType::kAny,
     .required = true,
     .text = "The entity. An integer is an entity id.",
     .typeText = kLuaEntityText,
     .luaType = kLuaEntityType},
}};
constexpr std::array<LuaField, 1> kClearArgs{{
    {.name = "type",
     .type = FieldType::kMember,
     .set = &kEntityTypeSet,
     .low = 0,
     .high = std::numeric_limits<u32>::max(),
     .wholeAllowed = true,
     .text = "The type of the entries to remove. nil removes every entry "
             "except ENTITY_TYPE_WARP entries."},
}};

constexpr std::array<LuaReturn, 2> kAddNPCReturns{{
    {"Entity?", "The entity of the added entry, or nil when it was not added."},
    {"string?",
     "The reason when the entry was not added, such as 'map.AddNPC works "
     "inside an OnPreMapLoaded hook, or on a loaded map with no map change "
     "running'."},
}};
constexpr std::array<LuaReturn, 2> kAddLinkReturns{{
    {"Entity?", "The entity of the added entry, or nil when it was not added."},
    {"string?",
     "The reason outside an OnPreMapLoaded hook or a scene script file "
     "function, or when the map has no room for the entry."},
}};
constexpr std::array<LuaReturn, 2> kAddZoneReturns{{
    {"Entity?", "The entity of the added entry, or nil when it was not added."},
    {"string?",
     "The reason outside an OnPreMapLoaded hook or a scene script file "
     "function, or when the map has no room for the entry."},
}};
constexpr std::array<LuaReturn, 2> kAddEnemyReturns{{
    {"Entity?", "The entity of the added entry, or nil when it was not added."},
    {"string?",
     "The reason outside an OnPreMapLoaded hook or a scene script file "
     "function, or when the map has no room for the entry."},
}};
constexpr std::array<LuaReturn, 2> kAddTeamReturns{{
    {"Team?", "The added team, or nil when it was not added."},
    {"string?",
     "The reason outside an OnPreMapLoaded hook or a scene script file "
     "function, or when the map has no room for the team."},
}};
constexpr std::array<LuaReturn, 2> kRemoveReturns{{
    {"boolean", "True when the entry was removed."},
    {"string?",
     "The reason for a stock entry on a loaded map, 'map.Remove works on a "
     "stock entry inside an OnPreMapLoaded hook or a scene script file "
     "function'."},
}};
constexpr std::array<LuaReturn, 2> kGetEntityReturns{{
    {"Entity?", "The entity, or nil when the map has no entry with that id."},
    {"string?",
     "The reason when no map is loaded, 'map.GetEntity works while a map is "
     "loaded'."},
}};
constexpr std::array<LuaField, 2> kShowMessageArgs{{
    {.name = "message",
     .type = FieldType::kAny,
     .required = true,
     .text = "The text, or the item to show as obtained. Text is at most one "
             "window of three rows.",
     .typeText = "string, ITEM_ member, db.item row or integer",
     .luaType = "string|ITEM|DBRow|integer"},
    {.name = "count",
     .low = 1,
     .high = 99,
     .fallback = "1",
     .text = "The number of the item the window names. 1 to 99. Only with an "
             "item."},
}};
constexpr std::array<LuaReturn, 2> kShowMessageReturns{{
    {"boolean", "True when the message waits to show."},
    {"string?",
     "The reason when the message does not wait to show, such as "
     "'map.ShowMessage holds 8 waiting messages at most'."},
}};
constexpr std::array<LuaReturn, 1> kGetEntitiesReturns{{
    {"table", "A list of Entity handles."},
}};
constexpr std::array<LuaField, 1> kGetLocationsArgs{{
    {.name = "stem",
     .type = FieldType::kText,
     .text = "The name of a town, indoor or dungeon map, such as bg01_01. The "
             "map does not have to be loaded. nil reads the loaded map."},
}};
constexpr std::array<LuaReturn, 2> kGetLocationsReturns{{
    {"table?",
     "A list of ItemLocation tables, one per pickup point. A search point "
     "with no flag is excluded."},
    {"string?",
     "The reason when no map is loaded, the name is not a town, indoor or "
     "dungeon map, or the map has no scene file."},
}};
constexpr std::array<LuaReturn, 1> kGetNamesReturns{{
    {"table",
     "A list of the names of every town, indoor and dungeon map, in the order "
     "of the game's map table. A map map.GetLocations refuses is excluded."},
}};
constexpr std::array<LuaReturn, 2> kClearReturns{{
    {"number?", "The number of entries removed."},
    {"string?",
     "The reason outside an OnPreMapLoaded hook or a scene script file "
     "function."},
}};

constexpr LuaField kPositionField{
    .name = "position",
    .type = FieldType::kAny,
    .required = true,
    .text = "Where the entry stands. A Vector, a table with x, y and z, or a "
            "list of three numbers.",
    .typeText = kLuaPositionText,
    .luaType = kLuaPositionType};
constexpr LuaField kFacingField{
    .name = "facing",
    .type = FieldType::kNumber,
    .fallback = "0",
    .text = "The angle the entry faces, in degrees. A finite number."};

constexpr std::array<LuaField, 6> kNPCFields{{
    kPositionField,
    kFacingField,
    {.name = "model",
     .type = FieldType::kAny,
     .required = true,
     .text = "The character model. A chNNN_MM name, a model number from 1 to "
             "99999 or a db.id_chr_table row.",
     .typeText = kLuaModelText,
     .luaType = kLuaModelType},
    {.name = "name",
     .type = FieldType::kText,
     .text = "The speaker name shown on the plate of the NPC's text."},
    {.name = "on_talk",
     .type = FieldType::kFunction,
     .text = "The function that runs when the user talks to the NPC."},
    {.name = "movement",
     .type = FieldType::kBlock,
     .text = "How the NPC wanders. nil makes the NPC stand in place.",
     .table = "MovementDefinition"},
}};
constexpr std::array<LuaField, 3> kLinkFields{{
    kPositionField,
    kFacingField,
    {.name = "on_open",
     .type = FieldType::kFunction,
     .text = "The function that runs when the user opens the link."},
}};
constexpr std::array<LuaField, 3> kZoneFields{{
    kPositionField,
    {.name = "radius",
     .type = FieldType::kNumber,
     .required = true,
     .text = "The radius of the zone. Above 0."},
    {.name = "on_enter",
     .type = FieldType::kFunction,
     .text = "The function that runs when the user enters the zone."},
}};
constexpr std::array<LuaField, 1> kTeamFields{{
    {.name = "enemies",
     .type = FieldType::kList,
     .required = true,
     .text = "The enemies of the team. 1 to 8 entries. An entry is an ENEMY_ "
             "member, an enemy id from 1 to 99999, a db.enemy_zako row or a "
             "db.enemy_boss row."},
}};
constexpr std::array<LuaField, 3> kEnemyFields{{
    kPositionField,
    kFacingField,
    {.name = "team",
     .type = FieldType::kAny,
     .required = true,
     .text = "The team map.AddTeam returned for the same map.",
     .typeText = "Team",
     .luaType = "Team"},
}};
constexpr std::array<LuaField, 3> kMovementFields{{
    {.name = "radius",
     .type = FieldType::kNumber,
     .required = true,
     .text = "The radius in world units of the circle around its position "
             "that the NPC wanders in. Above 0."},
    {.name = "speed",
     .type = FieldType::kNumber,
     .fallback = "1.0",
     .text = "The walking speed. 1.0 to 4.0 in steps of 0.5."},
    {.name = "pause",
     .type = FieldType::kWhole,
     .low = 0,
     .high = SceneMovement::kPauseLevelMax,
     .fallback = "0",
     .text = "The pause level between walks. 0 to 15."},
}};

constexpr std::array<LuaStruct, 6> kMapStructs{{
    {.name = "NPCDefinition",
     .text = "The table map.AddNPC takes.",
     .fields = kNPCFields},
    {.name = "LinkDefinition",
     .text = "The table map.AddLink takes. A link looks like a treasure "
             "chest.",
     .fields = kLinkFields},
    {.name = "ZoneDefinition",
     .text = "The table map.AddZone takes. A zone runs its function once per "
             "visit.",
     .fields = kZoneFields},
    {.name = "TeamDefinition",
     .text = "The table map.AddTeam takes.",
     .fields = kTeamFields},
    {.name = "EnemyDefinition",
     .text = "The table map.AddEnemy takes.",
     .fields = kEnemyFields},
    {.name = "MovementDefinition",
     .text = "How an NPC wanders, as the movement field of NPCDefinition. "
             "Entity:SetMovement takes it and Entity:GetMovement returns it.",
     .fields = kMovementFields},
}};

} // namespace

std::span<const LuaStruct> LuaMap::Structs() { return kMapStructs; }

std::span<const LuaFunction> LuaMap::MapFunctions() {
  static constexpr std::array<LuaFunction, 12> functions{{
      {.owner = "map",
       .name = "AddNPC",
       .args = kAddNPCArgs,
       .call = &LuaBody<&LuaMap::LuaAddNPC>,
       .returns = kAddNPCReturns,
       .text = "Adds an NPC entry. Inside an OnPreMapLoaded hook or a scene "
               "script file function the entry joins the map being built. "
               "Elsewhere it joins the loaded map."},
      {.owner = "map",
       .name = "AddLink",
       .args = kAddLinkArgs,
       .call = &LuaBody<&LuaMap::LuaAddLink>,
       .returns = kAddLinkReturns,
       .text = "Adds a link entry to the map being built."},
      {.owner = "map",
       .name = "AddZone",
       .args = kAddZoneArgs,
       .call = &LuaBody<&LuaMap::LuaAddZone>,
       .returns = kAddZoneReturns,
       .text = "Adds a zone entry to the map being built."},
      {.owner = "map",
       .name = "AddTeam",
       .args = kAddTeamArgs,
       .call = &LuaBody<&LuaMap::LuaAddTeam>,
       .returns = kAddTeamReturns,
       .text = "Adds an enemy team to the map being built."},
      {.owner = "map",
       .name = "AddEnemy",
       .args = kAddEnemyArgs,
       .call = &LuaBody<&LuaMap::LuaAddEnemy>,
       .returns = kAddEnemyReturns,
       .text = "Adds an enemy entry to the map being built."},
      {.owner = "map",
       .name = "Remove",
       .args = kEntityArgs,
       .call = &LuaBody<&LuaMap::LuaRemove>,
       .returns = kRemoveReturns,
       .text = "Removes an entry from the map. On the loaded map it removes "
               "only an NPC that map.AddNPC added."},
      {.owner = "map",
       .name = "GetEntity",
       .args = kEntityArgs,
       .call = &LuaBody<&LuaMap::LuaGetEntity>,
       .returns = kGetEntityReturns,
       .text = "Returns the entity of an entry of the map."},
      {.owner = "map",
       .name = "GetEntities",
       .call = &LuaBody<&LuaMap::LuaGetEntities>,
       .returns = kGetEntitiesReturns,
       .text = "Returns the entities of every entry of the map."},
      {.owner = "map",
       .name = "GetLocations",
       .args = kGetLocationsArgs,
       .call = &LuaBody<&LuaMap::LuaGetLocations>,
       .returns = kGetLocationsReturns,
       .text = "Returns the pickup points of a map."},
      {.owner = "map",
       .name = "GetNames",
       .call = &LuaBody<&LuaMap::LuaGetNames>,
       .returns = kGetNamesReturns,
       .text = "Returns the map names map.GetLocations takes. No map has to "
               "be loaded."},
      {.owner = "map",
       .name = "ShowMessage",
       .args = kShowMessageArgs,
       .call = &LuaBody<&LuaMap::LuaShowMessage>,
       .returns = kShowMessageReturns,
       .text = "Shows text, or an item as obtained, in the message window of "
               "an item pickup. The message waits until the user walks the "
               "field with no script, event or other window running. "
               "Messages show one at a time, and at most eight wait."},
      {.owner = "map",
       .name = "Clear",
       .args = kClearArgs,
       .call = &LuaBody<&LuaMap::LuaClear>,
       .returns = kClearReturns,
       .text = "Removes entries from the map being built."},
  }};
  return functions;
}

void LuaMap::Bind(sol::state_view lua, std::string folder) {
  folder_ = std::move(folder);
  lua_pushlightuserdata(lua.lua_state(), this);
  lua_setfield(lua.lua_state(), LUA_REGISTRYINDEX, kLuaMapKey);
  BindHandle(lua);

  sol::table map = lua["map"];
  LuaFunction::Bind(map, MapFunctions());
}

bool LuaMap::BindFunction(const Entity &h, sol::this_state ts,
                          SceneEntryType type, const sol::object &fn) {
  if (!BuildImage(h))
    return BuildOnlyRefusal(ts.L, h);
  const auto entry = CurrentEntry(h);
  LuaMap &self = Current(ts.L);
  if (!entry && !(self.rebind_ && LuaEntries::Get().Find(h.script, h.id)))
    return false;
  if (entry && entry->type != type)
    RaiseEntryType(ts.L, h, entry->type);
  self.Replace(h.script, h.id, fn.as<sol::main_protected_function>());
  return true;
}

bool LuaMap::LuaEntitySetTalkHandler(const Entity &h, sol::object fn,
                                     sol::this_state ts) {
  return BindFunction(h, ts, SceneEntryType::Spawn, fn);
}

bool LuaMap::LuaEntitySetOpenHandler(const Entity &h, sol::object fn,
                                     sol::this_state ts) {
  return BindFunction(h, ts, SceneEntryType::Link, fn);
}

bool LuaMap::LuaEntitySetEnterHandler(const Entity &h, sol::object fn,
                                      sol::this_state ts) {
  return BindFunction(h, ts, SceneEntryType::Zone, fn);
}

bool LuaMap::LuaEntitySetPos(const Entity &h, sol::object value,
                             sol::this_state ts) {
  const Vec3 at = ReadAxes(ts.L, value, "Entity:SetPos");
  if (!BuildImage(h))
    return EntryAnswer(ts.L, h, LiveScript(h).MoveEntry(h.id, at));
  if (Current(ts.L).rebind_)
    return true;
  return LuaEntries::Get().SetPosition(h.script, h.id, at[0], at[1], at[2]);
}

bool LuaMap::LuaEntitySetFacing(const Entity &h, sol::object value,
                                sol::this_state ts) {
  const f32 degrees = Number(ts.L, value, "Entity:SetFacing", "facing");
  if (!BuildImage(h))
    return EntryAnswer(ts.L, h, LiveScript(h).FaceEntry(h.id, degrees));
  if (Current(ts.L).rebind_)
    return true;
  return LuaEntries::Get().SetFacing(h.script, h.id, degrees);
}

bool LuaMap::LuaEntitySetModel(const Entity &h, sol::object value,
                               sol::this_state ts) {
  const u32 model = ModelNumber(ts.L, value, "Entity:SetModel");
  if (!BuildImage(h))
    return BuildOnlyRefusal(ts.L, h);
  const auto entry = CurrentEntry(h);
  if (!entry)
    return false;
  if (entry->type != SceneEntryType::Spawn)
    RaiseEntryType(ts.L, h, entry->type);
  if (Current(ts.L).rebind_)
    return true;
  return LuaEntries::Get().SetModel(h.script, h.id, model);
}

bool LuaMap::LuaEntitySetRadius(const Entity &h, sol::object value,
                                sol::this_state ts) {
  constexpr std::string_view call = "Entity:SetRadius";
  const f32 radius = Number(ts.L, value, call, "radius");
  if (radius <= 0)
    Raise(ts.L, LuaField::Is(call, "radius", kAboveZero));
  if (!BuildImage(h))
    return BuildOnlyRefusal(ts.L, h);
  const auto entry = CurrentEntry(h);
  if (!entry)
    return false;
  if (entry->type != SceneEntryType::Zone)
    RaiseEntryType(ts.L, h, entry->type);
  if (Current(ts.L).rebind_)
    return true;
  return LuaEntries::Get().SetRadius(h.script, h.id, radius);
}

bool LuaMap::LuaEntitySetChapters(const Entity &h, lua_Integer from,
                                  lua_Integer to, sol::this_state ts) {
  constexpr std::string_view call = "Entity:SetChapters";
  if (to < from)
    Raise(ts.L, LuaField::Is(call, "to",
                             std::format("a whole number from {} to {}", from,
                                         kChapterHigh)));
  if (!BuildImage(h))
    return BuildOnlyRefusal(ts.L, h);
  if (!CurrentEntry(h))
    return false;
  const DefinedEntry *defined = LuaEntries::Get().Find(h.script, h.id);
  if (defined && !defined->stock)
    Raise(ts.L, std::format("{} does not take entry {}, which a mod added",
                            call, h.id));
  if (Current(ts.L).rebind_)
    return true;
  return LuaEntries::Get().SetChapters(h.script, h.id,
                                       StoredChapters(from, to));
}

bool LuaMap::LuaEntityRemove(const Entity &h, sol::this_state ts) {
  if (!BuildImage(h))
    return RemoveLive(LiveScript(h), h.id);
  LuaMap &self = Current(ts.L);
  if (self.rebind_)
    return false;
  return RemoveOne(h.script, h.id);
}

namespace {

bool EntityValid(const Entity &h) {
  if (const SceneImage *image = BuildImage(h))
    return image->Entry(h.id).has_value();
  return LiveScript(h).EntryType(h.id).has_value();
}

lua_Integer EntityID(const Entity &h) { return static_cast<lua_Integer>(h.id); }

sol::object EntityType(const Entity &h, sol::this_state ts) {
  if (BuildImage(h)) {
    const auto entry = CurrentEntry(h);
    if (!entry)
      return Nil(ts.L);
    return TypeObject(ts.L, entry->type);
  }
  const auto type = LiveScript(h).EntryType(h.id);
  if (!type)
    return Nil(ts.L);
  return TypeObject(ts.L, *type);
}

sol::optional<std::string> EntityName(const Entity &h) {
  const std::string_view given = LuaEntries::Get().Name(h.script, h.id);
  if (BuildImage(h)) {
    const auto entry = CurrentEntry(h);
    if (!entry)
      return sol::nullopt;
    return given.empty() ? entry->name : std::string(given);
  }
  if (!LiveScript(h).EntryType(h.id) || given.empty())
    return sol::nullopt;
  return std::string(given);
}

bool EntitySetName(const Entity &h, sol::this_state ts, std::string name) {
  if (!BuildImage(h))
    return BuildOnlyRefusal(ts.L, h);
  const auto entry = CurrentEntry(h);
  if (!entry)
    return false;
  if (entry->type != SceneEntryType::Spawn)
    RaiseEntryType(ts.L, h, entry->type);
  return LuaEntries::Get().SetName(h.script, h.id, name);
}

sol::object EntityPos(const Entity &h, sol::this_state ts) {
  if (BuildImage(h)) {
    const auto entry = CurrentEntry(h);
    return entry ? VectorOf(ts.L, {entry->x, entry->y, entry->z}) : Nil(ts.L);
  }
  const auto at = LiveScript(h).EntryPosition(h.id);
  return at ? VectorOf(ts.L, *at) : Nil(ts.L);
}

sol::optional<f32> EntityFacing(const Entity &h) {
  if (!BuildImage(h)) {
    const auto facing = LiveScript(h).EntryFacing(h.id);
    if (!facing)
      return sol::nullopt;
    return *facing;
  }
  const auto entry = CurrentEntry(h);
  if (!entry)
    return sol::nullopt;
  return entry->facing;
}

sol::optional<lua_Integer> EntityModel(const Entity &h) {
  if (!BuildImage(h)) {
    const auto model = LiveScript(h).EntryModel(h.id);
    if (!model)
      return sol::nullopt;
    return static_cast<lua_Integer>(*model);
  }
  const auto entry = CurrentEntry(h);
  const SceneImage *image = BuildImage(h);
  if (!entry || !image || entry->type != SceneEntryType::Spawn)
    return sol::nullopt;
  const std::optional<u32> model = image->Model(h.id);
  if (!model)
    return sol::nullopt;
  return static_cast<lua_Integer>(*model);
}

sol::optional<f32> EntityRadius(const Entity &h) {
  if (!BuildImage(h)) {
    const auto radius = LiveScript(h).EntryRadius(h.id);
    if (!radius)
      return sol::nullopt;
    return *radius;
  }
  const auto entry = CurrentEntry(h);
  if (!entry || entry->type != SceneEntryType::Zone)
    return sol::nullopt;
  return entry->radius;
}

std::optional<SceneChapters> LiveChapters(const Entity &h) {
  const Script script = LiveScript(h);
  if (!script)
    return std::nullopt;
  const SceneEntry entry = script.FindEntry(h.id);
  if (!entry)
    return std::nullopt;
  SceneBlock block = entry.FirstBlock();
  for (u32 i = 0; i < entry.BlockCount() && block; ++i, block = block.Next())
    if (static_cast<u32>(block.ChapterMin()) != kSceneAllChapters)
      return SceneChapters{block.ChapterMin(), block.ChapterMax()};
  return std::nullopt;
}

std::tuple<sol::object, sol::object> EntityChapters(const Entity &h,
                                                    sol::this_state ts) {
  const SceneImage *image = BuildImage(h);
  const std::optional<SceneChapters> stored =
      image ? image->Chapters(h.id) : LiveChapters(h);
  if (!stored)
    return {Nil(ts.L), Nil(ts.L)};
  const SceneChapters chapters = LuaChapters(*stored);
  return {sol::make_object(ts.L, static_cast<lua_Integer>(chapters.from)),
          sol::make_object(ts.L, static_cast<lua_Integer>(chapters.to))};
}

sol::optional<bool> EntityVisible(const Entity &h, sol::this_state ts) {
  if (BuildImage(h))
    return Refuse(ts.L, kLoadedOnly, sol::optional<bool>{});
  const Script script = LiveScript(h);
  const auto visible = script.EntryVisible(h.id);
  if (!visible)
    return sol::nullopt;
  return *visible && !LuaRunner::Get().HideDeferred(script, h.id);
}

bool EntityHide(const Entity &h, sol::this_state ts) {
  if (BuildImage(h))
    return Refuse(ts.L, kLoadedOnly, false);
  Script script = LiveScript(h);
  LuaRunner &runner = LuaRunner::Get();
  if (runner.HideDeferred(script, h.id))
    return false;
  if (runner.DeferHide(script, h.id))
    return true;
  return EntryAnswer(ts.L, h, script.HideEntry(h.id));
}

bool EntityShow(const Entity &h, sol::this_state ts) {
  if (BuildImage(h))
    return Refuse(ts.L, kLoadedOnly, false);
  Script script = LiveScript(h);
  if (LuaRunner::Get().CancelHide(script, h.id))
    return true;
  return EntryAnswer(ts.L, h, script.ShowEntry(h.id));
}

bool EntitySetMovement(const Entity &h, sol::object spec,
                       sol::this_state ts) {
  constexpr std::string_view call = "Entity:SetMovement";
  SceneMovement movement;
  if (spec.get_type() == sol::type::boolean) {
    if (spec.as<bool>())
      Raise(ts.L, LuaField::Is(call, "movement", "a table or false"));
  } else {
    movement = ReadMovement(ts.L, spec, call);
  }
  if (BuildImage(h))
    return Refuse(ts.L, kLoadedOnly, false);
  return EntryAnswer(ts.L, h, LiveScript(h).MovementEntry(h.id, movement));
}

sol::object EntityMovement(const Entity &h, sol::this_state ts) {
  if (BuildImage(h))
    return Refuse(ts.L, kLoadedOnly, Nil(ts.L));
  const auto movement = LiveScript(h).EntryMovement(h.id);
  if (!movement)
    return Nil(ts.L);
  if (movement->mode == SceneMoveMode::Stand)
    return sol::make_object(ts.L, false);
  sol::table out = sol::state_view(ts.L).create_table();
  out["radius"] = movement->radius;
  out["speed"] = SceneMovement::kSpeedBase +
                 SceneMovement::kSpeedPerStep *
                     static_cast<f32>(movement->speedStep);
  out["pause"] = movement->pauseLevel;
  return out;
}

sol::optional<bool> EntityHasMovement(const Entity &h, sol::this_state ts) {
  if (BuildImage(h))
    return Refuse(ts.L, kLoadedOnly, sol::optional<bool>{});
  const auto wandering = LiveScript(h).EntryWandering(h.id);
  if (!wandering)
    return sol::nullopt;
  return *wandering;
}

sol::optional<bool> EntityMoving(const Entity &h, sol::this_state ts) {
  if (BuildImage(h))
    return Refuse(ts.L, kLoadedOnly, sol::optional<bool>{});
  const Script script = LiveScript(h);
  if (!script.EntryType(h.id))
    return sol::nullopt;
  return script.EntryWalking(h.id);
}

bool EntityMoveTo(const Entity &h, sol::object position,
                         sol::object facing, sol::this_state ts) {
  constexpr std::string_view call = "Entity:MoveTo";
  const Vec3 at = LuaVector::Read(ts.L, position, call, "position");
  std::optional<f32> degrees;
  if (!IsNil(facing))
    degrees = Number(ts.L, facing, call, "facing");
  if (BuildImage(h))
    return Refuse(ts.L, kLoadedOnly, false);
  return EntryAnswer(ts.L, h, LiveScript(h).WalkEntry(h.id, at, degrees));
}

lua_Integer TeamID(const TeamHandle &h) {
  return static_cast<lua_Integer>(h.id);
}

constexpr std::array<LuaField, 1> kSetNameArgs{{
    {.name = "name",
     .type = FieldType::kText,
     .required = true,
     .text = "The speaker name."},
}};
constexpr std::array<LuaField, 1> kSetPosArgs{{
    {.name = "position",
     .type = FieldType::kAny,
     .required = true,
     .text = "The new position. A Vector, a table with x, y and z, or a list "
             "of three numbers.",
     .typeText = kLuaPositionText,
     .luaType = kLuaPositionType},
}};
constexpr std::array<LuaField, 1> kSetFacingArgs{{
    {.name = "facing",
     .type = FieldType::kNumber,
     .required = true,
     .text = "The angle to face, in degrees. A finite number."},
}};
constexpr std::array<LuaField, 1> kSetModelArgs{{
    {.name = "model",
     .type = FieldType::kAny,
     .required = true,
     .text = "The character model. A chNNN_MM name, a model number from 1 to "
             "99999 or a db.id_chr_table row.",
     .typeText = kLuaModelText,
     .luaType = kLuaModelType},
}};
constexpr std::array<LuaField, 1> kSetRadiusArgs{{
    {.name = "radius",
     .type = FieldType::kNumber,
     .required = true,
     .text = "The radius. Above 0."},
}};
constexpr std::array<LuaField, 2> kSetChaptersArgs{{
    {.name = "from",
     .type = FieldType::kWhole,
     .low = kChapterLow,
     .high = kChapterHigh,
     .required = true,
     .text = "The lowest chapter the entity appears in. 1 to 9999."},
    {.name = "to",
     .type = FieldType::kWhole,
     .low = kChapterLow,
     .high = kChapterHigh,
     .required = true,
     .text = "The highest chapter the entity appears in. At least from and at "
             "most 9999. 9999 means no upper end."},
}};
constexpr std::array<LuaField, 1> kTalkHandlerArgs{{
    {.name = "fn",
     .type = FieldType::kFunction,
     .required = true,
     .text = "The function that runs when the user talks to the NPC."},
}};
constexpr std::array<LuaField, 1> kOpenHandlerArgs{{
    {.name = "fn",
     .type = FieldType::kFunction,
     .required = true,
     .text = "The function that runs when the user opens the link."},
}};
constexpr std::array<LuaField, 1> kEnterHandlerArgs{{
    {.name = "fn",
     .type = FieldType::kFunction,
     .required = true,
     .text = "The function that runs when the user enters the zone."},
}};
constexpr std::array<LuaField, 1> kSetMovementArgs{{
    {.name = "movement",
     .type = FieldType::kAny,
     .required = true,
     .text = "How the NPC wanders. false makes the NPC stand in place.",
     .table = "MovementDefinition"},
}};
constexpr std::array<LuaField, 2> kMoveToArgs{{
    {.name = "position",
     .type = FieldType::kAny,
     .required = true,
     .text = "The position to walk to. A Vector, a table with x, y and z, or "
             "a list of three numbers.",
     .typeText = kLuaPositionText,
     .luaType = kLuaPositionType},
    {.name = "facing",
     .type = FieldType::kNumber,
     .text = "The angle the NPC faces on arrival, in degrees. A finite "
             "number."},
}};

constexpr std::array<LuaReturn, 1> kEntityValidReturns{{
    {"boolean", "True while the entity exists."},
}};
constexpr std::array<LuaReturn, 1> kEntityIDReturns{{
    {"number", "The entity id."},
}};
constexpr std::array<LuaReturn, 1> kEntityTypeReturns{{
    {"ENTITY_TYPE?",
     "The type of the entity, or an integer for a type with no ENTITY_TYPE_ "
     "member. nil when the entity does not exist."},
}};
constexpr std::array<LuaReturn, 1> kEntityNameReturns{{
    {"string?",
     "The speaker name, or nil when the entity does not exist or has no "
     "name."},
}};
constexpr std::array<LuaReturn, 1> kEntityPosReturns{{
    {"Vector?", "The position, or nil when the entity does not exist."},
}};
constexpr std::array<LuaReturn, 1> kEntityFacingReturns{{
    {"number?",
     "The angle in degrees, or nil when the entity does not exist."},
}};
constexpr std::array<LuaReturn, 1> kEntityModelReturns{{
    {"number?",
     "The model number, or nil when the entity is not an NPC or does not "
     "exist."},
}};
constexpr std::array<LuaReturn, 1> kEntityRadiusReturns{{
    {"number?",
     "The radius, or nil when the entity is not a zone or does not exist."},
}};
constexpr std::array<LuaReturn, 2> kEntitySetNameReturns{{
    {"boolean",
     "True when the value was set. False when the entity no longer exists."},
    {"string?",
     "The reason on a loaded map, 'Entity:SetName works inside an "
     "OnPreMapLoaded hook or a scene script file function'."},
}};
constexpr std::array<LuaReturn, 2> kEntitySetModelReturns{{
    {"boolean",
     "True when the value was set. False when the entity no longer exists."},
    {"string?",
     "The reason on a loaded map, 'Entity:SetModel works inside an "
     "OnPreMapLoaded hook or a scene script file function'."},
}};
constexpr std::array<LuaReturn, 2> kEntitySetRadiusReturns{{
    {"boolean",
     "True when the value was set. False when the entity no longer exists."},
    {"string?",
     "The reason on a loaded map, 'Entity:SetRadius works inside an "
     "OnPreMapLoaded hook or a scene script file function'."},
}};
constexpr std::array<LuaReturn, 2> kEntityChaptersReturns{{
    {"number?",
     "The lowest chapter, or nil when the entity does not exist or has no "
     "chapter range."},
    {"number?",
     "The highest chapter. 9999 for a range with no upper end."},
}};
constexpr std::array<LuaReturn, 2> kEntitySetChaptersReturns{{
    {"boolean",
     "True when the range was set. False when the entity no longer exists or "
     "has no chapter range."},
    {"string?",
     "The reason on a loaded map, 'Entity:SetChapters works inside an "
     "OnPreMapLoaded hook or a scene script file function'."},
}};
constexpr std::array<LuaReturn, 2> kEntitySetPosReturns{{
    {"boolean",
     "True when the value was set. False when the entity no longer exists."},
    {"string?",
     "The reason for a carried NPC or a chest whose model has not loaded."},
}};
constexpr std::array<LuaReturn, 2> kEntitySetFacingReturns{{
    {"boolean",
     "True when the value was set. False when the entity no longer exists."},
    {"string?",
     "The reason for a carried NPC or a chest whose model has not loaded."},
}};
constexpr std::array<LuaReturn, 2> kEntityTalkHandlerReturns{{
    {"boolean",
     "True when the function was set. False when the entity no longer "
     "exists."},
    {"string?",
     "The reason on a loaded map, 'Entity:SetTalkHandler works inside an "
     "OnPreMapLoaded hook or a scene script file function'."},
}};
constexpr std::array<LuaReturn, 2> kEntityOpenHandlerReturns{{
    {"boolean",
     "True when the function was set. False when the entity no longer "
     "exists."},
    {"string?",
     "The reason on a loaded map, 'Entity:SetOpenHandler works inside an "
     "OnPreMapLoaded hook or a scene script file function'."},
}};
constexpr std::array<LuaReturn, 2> kEntityEnterHandlerReturns{{
    {"boolean",
     "True when the function was set. False when the entity no longer "
     "exists."},
    {"string?",
     "The reason on a loaded map, 'Entity:SetEnterHandler works inside an "
     "OnPreMapLoaded hook or a scene script file function'."},
}};
constexpr std::array<LuaReturn, 2> kEntityHideReturns{{
    {"boolean",
     "True when the entity was hidden. False when the entity is hidden or no "
     "longer exists."},
    {"string?",
     "The reason while the map is built, 'Entity:Hide works on a loaded map, "
     "from OnPostMapLoaded on'."},
}};
constexpr std::array<LuaReturn, 2> kEntityShowReturns{{
    {"boolean",
     "True when the entity was shown. False when the entity is shown or no "
     "longer exists."},
    {"string?",
     "The reason while the map is built, 'Entity:Show works on a loaded map, "
     "from OnPostMapLoaded on'."},
}};
constexpr std::array<LuaReturn, 2> kEntitySetMovementReturns{{
    {"boolean",
     "True when the movement was set. False when the entity no longer exists."},
    {"string?",
     "The reason while the map is built, or when the NPC cannot move."},
}};
constexpr std::array<LuaReturn, 2> kEntityMoveReturns{{
    {"boolean",
     "True when the NPC started walking. False when the entity no longer "
     "exists."},
    {"string?",
     "The reason while the map is built, or when the NPC cannot walk."},
}};
constexpr std::array<LuaReturn, 2> kEntityVisibleReturns{{
    {"boolean?",
     "True while the entity is shown, or nil when it does not exist."},
    {"string?",
     "The reason while the map is built, 'Entity:IsVisible works on a loaded "
     "map, from OnPostMapLoaded on'."},
}};
constexpr std::array<LuaReturn, 2> kEntityMovementReturns{{
    {"table?",
     "How the NPC wanders, false for an NPC that stands in place, or nil "
     "when the entity does not exist.",
     "MovementDefinition"},
    {"string?",
     "The reason while the map is built, 'Entity:GetMovement works on a "
     "loaded map, from OnPostMapLoaded on'."},
}};
constexpr std::array<LuaReturn, 2> kEntityHasMovementReturns{{
    {"boolean?",
     "True while the NPC wanders, or nil when the entity does not exist."},
    {"string?",
     "The reason while the map is built, 'Entity:HasMovement works on a "
     "loaded map, from OnPostMapLoaded on'."},
}};
constexpr std::array<LuaReturn, 2> kEntityMovingReturns{{
    {"boolean?",
     "True while the NPC walks, or nil when the entity does not exist."},
    {"string?",
     "The reason while the map is built, 'Entity:IsMoving works on a loaded "
     "map, from OnPostMapLoaded on'."},
}};
constexpr std::array<LuaReturn, 1> kEntityRemoveReturns{{
    {"boolean", "True when the entity was removed."},
}};

constexpr std::array<LuaReturn, 1> kTeamIDReturns{{
    {"number", "The index of the team on the map."},
}};

constexpr std::array<LuaFunction, 1> kTeamMethods{{
    {.kind = LuaKind::kMethod,
     .owner = "Team",
     .name = "GetID",
     .call = &LuaBody<&TeamID>,
     .returns = kTeamIDReturns,
     .text = "Returns the index of the team on the map."},
}};

} // namespace

std::span<const LuaFunction> LuaMap::EntityMethods() {
  static constexpr std::array<LuaFunction, 27> entityMethods{{
      {.kind = LuaKind::kMethod,
       .owner = "Entity",
       .name = "IsValid",
       .call = &LuaBody<&EntityValid>,
       .returns = kEntityValidReturns,
       .text = "Reports whether the entity exists."},
      {.kind = LuaKind::kMethod,
       .owner = "Entity",
       .name = "GetID",
       .call = &LuaBody<&EntityID>,
       .returns = kEntityIDReturns,
       .text = "Returns the id of the entity."},
      {.kind = LuaKind::kMethod,
       .owner = "Entity",
       .name = "GetType",
       .call = &LuaBody<&EntityType>,
       .returns = kEntityTypeReturns,
       .text = "Returns the type of the entity."},
      {.kind = LuaKind::kMethod,
       .owner = "Entity",
       .name = "GetName",
       .call = &LuaBody<&EntityName>,
       .returns = kEntityNameReturns,
       .text = "Returns the speaker name of the entity."},
      {.kind = LuaKind::kMethod,
       .owner = "Entity",
       .name = "SetName",
       .args = kSetNameArgs,
       .call = &LuaBody<&EntitySetName>,
       .returns = kEntitySetNameReturns,
       .text = "Sets the speaker name of an NPC entity on the map being "
               "built."},
      {.kind = LuaKind::kMethod,
       .owner = "Entity",
       .name = "GetPos",
       .call = &LuaBody<&EntityPos>,
       .returns = kEntityPosReturns,
       .text = "Returns the position of the entity."},
      {.kind = LuaKind::kMethod,
       .owner = "Entity",
       .name = "SetPos",
       .args = kSetPosArgs,
       .call = &LuaBody<&LuaMap::LuaEntitySetPos>,
       .returns = kEntitySetPosReturns,
       .text = "Moves the entity."},
      {.kind = LuaKind::kMethod,
       .owner = "Entity",
       .name = "GetFacing",
       .call = &LuaBody<&EntityFacing>,
       .returns = kEntityFacingReturns,
       .text = "Returns the angle the entity faces."},
      {.kind = LuaKind::kMethod,
       .owner = "Entity",
       .name = "SetFacing",
       .args = kSetFacingArgs,
       .call = &LuaBody<&LuaMap::LuaEntitySetFacing>,
       .returns = kEntitySetFacingReturns,
       .text = "Turns the entity to an angle."},
      {.kind = LuaKind::kMethod,
       .owner = "Entity",
       .name = "GetModel",
       .call = &LuaBody<&EntityModel>,
       .returns = kEntityModelReturns,
       .text = "Returns the model number of an NPC entity."},
      {.kind = LuaKind::kMethod,
       .owner = "Entity",
       .name = "SetModel",
       .args = kSetModelArgs,
       .call = &LuaBody<&LuaMap::LuaEntitySetModel>,
       .returns = kEntitySetModelReturns,
       .text = "Sets the model of an NPC entity on the map being built."},
      {.kind = LuaKind::kMethod,
       .owner = "Entity",
       .name = "GetRadius",
       .call = &LuaBody<&EntityRadius>,
       .returns = kEntityRadiusReturns,
       .text = "Returns the radius of a zone entity."},
      {.kind = LuaKind::kMethod,
       .owner = "Entity",
       .name = "SetRadius",
       .args = kSetRadiusArgs,
       .call = &LuaBody<&LuaMap::LuaEntitySetRadius>,
       .returns = kEntitySetRadiusReturns,
       .text = "Sets the radius of a zone entity on the map being built."},
      {.kind = LuaKind::kMethod,
       .owner = "Entity",
       .name = "GetChapters",
       .call = &LuaBody<&EntityChapters>,
       .returns = kEntityChaptersReturns,
       .text = "Returns the chapter range the entity appears in. The entity "
               "appears while game.GetChapter is within the range."},
      {.kind = LuaKind::kMethod,
       .owner = "Entity",
       .name = "SetChapters",
       .args = kSetChaptersArgs,
       .call = &LuaBody<&LuaMap::LuaEntitySetChapters>,
       .returns = kEntitySetChaptersReturns,
       .text = "Sets the chapter range of a stock entity on the map being "
               "built."},
      {.kind = LuaKind::kMethod,
       .owner = "Entity",
       .name = "SetTalkHandler",
       .args = kTalkHandlerArgs,
       .call = &LuaBody<&LuaMap::LuaEntitySetTalkHandler>,
       .returns = kEntityTalkHandlerReturns,
       .text = "Sets the function that runs when the user talks to an NPC "
               "entity."},
      {.kind = LuaKind::kMethod,
       .owner = "Entity",
       .name = "SetOpenHandler",
       .args = kOpenHandlerArgs,
       .call = &LuaBody<&LuaMap::LuaEntitySetOpenHandler>,
       .returns = kEntityOpenHandlerReturns,
       .text = "Sets the function that runs when the user opens a link "
               "entity."},
      {.kind = LuaKind::kMethod,
       .owner = "Entity",
       .name = "SetEnterHandler",
       .args = kEnterHandlerArgs,
       .call = &LuaBody<&LuaMap::LuaEntitySetEnterHandler>,
       .returns = kEntityEnterHandlerReturns,
       .text = "Sets the function that runs when the user enters a zone "
               "entity."},
      {.kind = LuaKind::kMethod,
       .owner = "Entity",
       .name = "Remove",
       .call = &LuaBody<&LuaMap::LuaEntityRemove>,
       .returns = kEntityRemoveReturns,
       .text = "Removes the entity from the map."},
      {.kind = LuaKind::kMethod,
       .owner = "Entity",
       .name = "IsVisible",
       .call = &LuaBody<&EntityVisible>,
       .returns = kEntityVisibleReturns,
       .text = "Reports whether the entity is shown on the loaded map."},
      {.kind = LuaKind::kMethod,
       .owner = "Entity",
       .name = "Hide",
       .call = &LuaBody<&EntityHide>,
       .returns = kEntityHideReturns,
       .text = "Hides the entity on the loaded map."},
      {.kind = LuaKind::kMethod,
       .owner = "Entity",
       .name = "Show",
       .call = &LuaBody<&EntityShow>,
       .returns = kEntityShowReturns,
       .text = "Shows the entity on the loaded map."},
      {.kind = LuaKind::kMethod,
       .owner = "Entity",
       .name = "SetMovement",
       .args = kSetMovementArgs,
       .call = &LuaBody<&EntitySetMovement>,
       .returns = kEntitySetMovementReturns,
       .text = "Sets how an NPC entity wanders on the loaded map."},
      {.kind = LuaKind::kMethod,
       .owner = "Entity",
       .name = "GetMovement",
       .call = &LuaBody<&EntityMovement>,
       .returns = kEntityMovementReturns,
       .text = "Returns how an NPC entity wanders on the loaded map."},
      {.kind = LuaKind::kMethod,
       .owner = "Entity",
       .name = "HasMovement",
       .call = &LuaBody<&EntityHasMovement>,
       .returns = kEntityHasMovementReturns,
       .text = "Reports whether an NPC entity wanders on the loaded map."},
      {.kind = LuaKind::kMethod,
       .owner = "Entity",
       .name = "IsMoving",
       .call = &LuaBody<&EntityMoving>,
       .returns = kEntityMovingReturns,
       .text = "Reports whether an NPC entity is walking on the loaded "
               "map."},
      {.kind = LuaKind::kMethod,
       .owner = "Entity",
       .name = "MoveTo",
       .args = kMoveToArgs,
       .call = &LuaBody<&EntityMoveTo>,
       .returns = kEntityMoveReturns,
       .text = "Walks an NPC entity to a position on the loaded map."},
  }};
  return entityMethods;
}

std::span<const LuaFunction> LuaMap::Functions() {
  static const std::vector<LuaFunction> all = [] {
    std::vector<LuaFunction> out;
    for (const std::span<const LuaFunction> part :
         {MapFunctions(), std::span<const LuaFunction>(kTeamMethods),
          EntityMethods()})
      out.insert(out.end(), part.begin(), part.end());
    return out;
  }();
  return all;
}

void LuaMap::BindHandle(sol::state_view lua) {
  sol::usertype<TeamHandle> team = lua.new_usertype<TeamHandle>(
      "Team", sol::no_constructor);
  BindMethods(team, kTeamMethods);

  sol::usertype<Entity> entity = lua.new_usertype<Entity>(
      "Entity", sol::no_constructor, sol::meta_function::equal_to,
      [](sol::object a, sol::object b) {
        if (!a.is<Entity>() || !b.is<Entity>())
          return false;
        const Entity &l = a.as<Entity &>();
        const Entity &r = b.as<Entity &>();
        return l.script.UID() == r.script.UID() && l.id == r.id;
      });
  BindMethods(entity, EntityMethods());
}

sol::object LuaMap::MakeLive(lua_State *L, u32 id) {
  const Script current = LuaMods::Get().MapScript();
  if (!current || !current.EntryType(id))
    return Nil(L);
  return sol::make_object(
      L, Entity{current, id, current.SceneStem(), nullptr});
}

void LuaMap::End() {
  if (run_)
    run_->alive = false;
  run_.reset();
}

bool LuaMap::Has(const Script &script, u32 entryId) const {
  return functions_.contains({script.UID(), entryId});
}

const sol::main_protected_function *LuaMap::Function(const Script &script,
                                                     u32 entryId) const {
  const auto it = functions_.find({script.UID(), entryId});
  return it == functions_.end() ? nullptr : &it->second;
}

void LuaMap::Remove(const Script &script, u32 entryId) {
  functions_.erase({script.UID(), entryId});
}

void LuaMap::Drop(const Script &script) {
  const u64 uid = script.UID();
  if (!uid)
    return;
  std::erase_if(functions_,
                [uid](const auto &f) { return f.first.first == uid; });
}

void LuaMap::Clear() {
  functions_.clear();
  rebind_.reset();
  run_.reset();
}

} // namespace bd::engine
