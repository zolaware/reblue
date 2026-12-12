/**
 * @file    engine/lua/lua_models.cpp
 * @brief   map.AddModel: models a script spawns into the loaded
 *          field map.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#include "engine/lua/lua_models.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include <sol/sol.hpp>

#include "core/logging.h"
#include "engine/events.h"
#include "engine/game/game.h"
#include "engine/lua/lua_state.h"
#include "engine/map/map_task.h"
#include "engine/script/script.h"
#include "engine/script/script_man_task.h"

namespace bd::engine {

namespace {

using Int = lua_Integer;

constexpr f32 kUnitScale = 1.0f;
constexpr u32 kLoadGiveUpSteps = 3600;
constexpr std::string_view kNamePrefix = "lua_model_";

struct MapRef {
  MapTask task;
  u64 script = 0; // UID
  explicit operator bool() const { return static_cast<bool>(task); }
};

MapRef CurrentMap() {
  const Script script = Game::Get().ScriptManTask().Script();
  if (!script)
    return {};
  const MapTask map = script.Map();
  if (!map || map.IsDead())
    return {};
  return {map, script.UID()};
}

bool OnMap(const MapRef &current, const MapTask &map) {
  return current && current.task.UID() == map.UID();
}

bool IsNil(const sol::object &o) {
  const sol::type t = o.get_type();
  return t == sol::type::none || t == sol::type::lua_nil;
}

f32 Number(lua_State *L, const sol::object &o, const std::string &what) {
  if (o.get_type() != sol::type::number)
    Raise(L, what + " must be a number");
  const double v = o.as<double>();
  if (!std::isfinite(v))
    Raise(L, what + " must be a finite number");
  return static_cast<f32>(v);
}

constexpr std::string_view kAddCall = "map.AddModel";
constexpr std::string_view kModelCall = "Model";

Vec3 ReadPosition(lua_State *L, const sol::object &o, std::string_view call) {
  return LuaVector::Read(L, o, call, "position");
}

Vec3 ReadScale(lua_State *L, const sol::object &o, std::string_view call) {
  if (o.get_type() == sol::type::number) {
    const f32 s = Number(L, o, "scale");
    return {s, s, s};
  }
  return LuaVector::Read(L, o, call, "scale");
}

sol::object VectorOf(lua_State *L, const std::optional<Vec3> &v) {
  if (!v)
    return Nil(L);
  return sol::make_object(L, LuaVector{(*v)[0], (*v)[1], (*v)[2]});
}

std::string RunOwner(lua_State *L) {
  lua_getfield(L, LUA_REGISTRYINDEX, kLuaRunOwnerKey);
  const auto *owner = static_cast<const std::string *>(lua_touserdata(L, -1));
  lua_pop(L, 1);
  return owner ? *owner : std::string();
}

sol::object SpawnHandle(sol::this_state ts, std::string path,
                        sol::object options) {
  lua_State *L = ts.L;

  Vec3 position{0, 0, 0};
  Vec3 rotation{0, 0, 0};
  Vec3 scale{kUnitScale, kUnitScale, kUnitScale};
  if (!IsNil(options)) {
    const sol::table spec = options.as<sol::table>();
    for (const auto &field : spec) {
      const sol::object key = field.first;
      const std::string name =
          key.get_type() == sol::type::string ? key.as<std::string>() : "";
      if (name != "position" && name != "rotation" && name != "scale")
        Raise(L, "unknown field '" + name + "'");
    }
    const sol::object p = spec.get<sol::object>("position");
    const sol::object r = spec.get<sol::object>("rotation");
    const sol::object s = spec.get<sol::object>("scale");
    if (!IsNil(p))
      position = ReadPosition(L, p, kAddCall);
    if (!IsNil(r))
      rotation = LuaVector::Read(L, r, kAddCall, "rotation");
    if (!IsNil(s))
      scale = ReadScale(L, s, kAddCall);
  }

  std::string why;
  std::string enginePath;
  if (!MapTask::ModelPath(path, enginePath, why))
    Raise(L, why);
  const u32 id = LuaModels::Get().Spawn(LuaFolder(L), RunOwner(L), path,
                                        position, rotation, scale, why);
  if (!id)
    return Refuse(L, why, Nil(L));
  return sol::make_object(L, ModelHandle{id});
}

sol::table GetModels(sol::this_state ts) {
  sol::table out = sol::state_view(ts.L).create_table();
  Int n = 0;
  for (const u32 id : LuaModels::Get().Ids())
    out[++n] = ModelHandle{id};
  return out;
}

constexpr std::array<LuaField, 2> kAddModelArgs{{
    {.name = "path",
     .type = FieldType::kText,
     .required = true,
     .text = "The model path."},
    {.name = "options",
     .type = FieldType::kBlock,
     .text = "A table with position, rotation and scale. position and "
             "rotation are Vectors that default to 0. scale is a number or a "
             "Vector and defaults to 1."},
}};

constexpr std::array<LuaReturn, 2> kAddModelReturns{{
    {"Model?",
     "The handle of the added model, or nil when the map cannot take it."},
    {"string?",
     "The reason when no field map is loaded, the map is loading, or the "
     "game could not add the model."},
}};
constexpr std::array<LuaReturn, 1> kGetModelsReturns{{
    {"table", "A list of Model handles."},
}};

constexpr std::array<LuaFunction, 2> kModelFunctions{{
    {.owner = "map",
     .name = "AddModel",
     .args = kAddModelArgs,
     .call = &LuaBody<&SpawnHandle>,
     .returns = kAddModelReturns,
     .text = "Adds a model to the loaded field map."},
    {.owner = "map",
     .name = "GetModels",
     .call = &LuaBody<&GetModels>,
     .returns = kGetModelsReturns,
     .text = "Returns every model that map.AddModel added."},
}};

bool ModelValid(const ModelHandle &h) {
  return LuaModels::Get().Info(h.id).has_value();
}

Int ModelID(const ModelHandle &h) { return static_cast<Int>(h.id); }

sol::optional<std::string> ModelPath(const ModelHandle &h) {
  const auto model = LuaModels::Get().Info(h.id);
  if (!model)
    return sol::nullopt;
  return model->path;
}

sol::optional<bool> ModelLoaded(const ModelHandle &h) {
  const auto model = LuaModels::Get().Info(h.id);
  if (!model)
    return sol::nullopt;
  return model->ready;
}

sol::object ModelPos(const ModelHandle &h, sol::this_state ts) {
  const auto model = LuaModels::Get().Info(h.id);
  return VectorOf(ts.L, model ? std::optional<Vec3>(model->position)
                              : std::nullopt);
}

bool ModelSetPos(const ModelHandle &h, sol::object value,
                 sol::this_state ts) {
  return LuaModels::Get().SetPosition(h.id,
                                      ReadPosition(ts.L, value, kModelCall));
}

sol::object ModelRotation(const ModelHandle &h, sol::this_state ts) {
  const auto model = LuaModels::Get().Info(h.id);
  return VectorOf(ts.L, model ? std::optional<Vec3>(model->rotation)
                              : std::nullopt);
}

bool ModelSetRotation(const ModelHandle &h, sol::object value,
                      sol::this_state ts) {
  return LuaModels::Get().SetRotation(
      h.id, LuaVector::Read(ts.L, value, kModelCall, "rotation"));
}

sol::object ModelScale(const ModelHandle &h, sol::this_state ts) {
  const auto model = LuaModels::Get().Info(h.id);
  return VectorOf(ts.L, model ? std::optional<Vec3>(model->scale)
                              : std::nullopt);
}

bool ModelSetScale(const ModelHandle &h, sol::object value,
                   sol::this_state ts) {
  return LuaModels::Get().SetScale(h.id, ReadScale(ts.L, value, kModelCall));
}

bool ModelRemove(const ModelHandle &h) {
  return LuaModels::Get().Remove(h.id);
}

constexpr std::array<LuaField, 1> kModelSetPosArgs{{
    {.name = "position",
     .type = FieldType::kAny,
     .text = "The new position. A Vector, a table with x, y and z, or a list "
             "of three numbers.",
     .typeText = kLuaPositionText,
     .luaType = kLuaPositionType},
}};
constexpr std::array<LuaField, 1> kModelSetRotationArgs{{
    {.name = "rotation",
     .type = FieldType::kAny,
     .text = "The new rotation. A Vector, a table with x, y and z, or a list "
             "of three numbers.",
     .typeText = kLuaPositionText,
     .luaType = kLuaPositionType},
}};
constexpr std::array<LuaField, 1> kModelSetScaleArgs{{
    {.name = "scale",
     .type = FieldType::kAny,
     .text = "The new scale. A finite number sets the same scale on every "
             "axis. A Vector, a table with x, y and z, or a list of three "
             "numbers sets each axis.",
     .typeText = "number, Vector or table",
     .luaType = "number|Vector|number[]|{x:number,y:number,z:number}"},
}};

constexpr std::array<LuaReturn, 1> kModelValidReturns{{
    {"boolean", "True while the model exists."},
}};
constexpr std::array<LuaReturn, 1> kModelIDReturns{{
    {"number", "The id of the model."},
}};
constexpr std::array<LuaReturn, 1> kModelPathReturns{{
    {"string?", "The path the model was added from, or nil when the model "
               "does not exist."},
}};
constexpr std::array<LuaReturn, 1> kModelLoadedReturns{{
    {"boolean?",
     "True once the model has loaded, or nil when the model does not exist."},
}};
constexpr std::array<LuaReturn, 1> kModelVectorReturns{{
    {"Vector?", "The value, or nil when the model does not exist."},
}};
constexpr std::array<LuaReturn, 1> kModelSetReturns{{
    {"boolean", "True when the value was set. False when the model does not "
                "exist."},
}};
constexpr std::array<LuaReturn, 1> kModelRemoveReturns{{
    {"boolean", "True when the model was removed. False when the model does "
                "not exist."},
}};

constexpr std::array<LuaFunction, 11> kModelMethods{{
    {.kind = LuaKind::kMethod,
     .owner = "Model",
     .name = "IsValid",
     .call = &LuaBody<&ModelValid>,
     .returns = kModelValidReturns,
     .text = "Reports whether the model exists. A model exists until its "
             "map unloads or Model:Remove removes it."},
    {.kind = LuaKind::kMethod,
     .owner = "Model",
     .name = "GetID",
     .call = &LuaBody<&ModelID>,
     .returns = kModelIDReturns,
     .text = "Returns the id of the model."},
    {.kind = LuaKind::kMethod,
     .owner = "Model",
     .name = "GetPath",
     .call = &LuaBody<&ModelPath>,
     .returns = kModelPathReturns,
     .text = "Returns the path the model was added from."},
    {.kind = LuaKind::kMethod,
     .owner = "Model",
     .name = "IsLoaded",
     .call = &LuaBody<&ModelLoaded>,
     .returns = kModelLoadedReturns,
     .text = "Reports whether the model has loaded."},
    {.kind = LuaKind::kMethod,
     .owner = "Model",
     .name = "GetPos",
     .call = &LuaBody<&ModelPos>,
     .returns = kModelVectorReturns,
     .text = "Returns the position of the model."},
    {.kind = LuaKind::kMethod,
     .owner = "Model",
     .name = "SetPos",
     .args = kModelSetPosArgs,
     .call = &LuaBody<&ModelSetPos>,
     .returns = kModelSetReturns,
     .text = "Moves the model."},
    {.kind = LuaKind::kMethod,
     .owner = "Model",
     .name = "GetRotation",
     .call = &LuaBody<&ModelRotation>,
     .returns = kModelVectorReturns,
     .text = "Returns the rotation of the model."},
    {.kind = LuaKind::kMethod,
     .owner = "Model",
     .name = "SetRotation",
     .args = kModelSetRotationArgs,
     .call = &LuaBody<&ModelSetRotation>,
     .returns = kModelSetReturns,
     .text = "Rotates the model."},
    {.kind = LuaKind::kMethod,
     .owner = "Model",
     .name = "GetScale",
     .call = &LuaBody<&ModelScale>,
     .returns = kModelVectorReturns,
     .text = "Returns the scale of the model."},
    {.kind = LuaKind::kMethod,
     .owner = "Model",
     .name = "SetScale",
     .args = kModelSetScaleArgs,
     .call = &LuaBody<&ModelSetScale>,
     .returns = kModelSetReturns,
     .text = "Scales the model."},
    {.kind = LuaKind::kMethod,
     .owner = "Model",
     .name = "Remove",
     .call = &LuaBody<&ModelRemove>,
     .returns = kModelRemoveReturns,
     .text = "Removes the model from the map."},
}};

void BindHandle(sol::state_view lua) {
  sol::usertype<ModelHandle> model = lua.new_usertype<ModelHandle>(
      "Model", sol::no_constructor, sol::meta_function::equal_to,
      [](sol::object a, sol::object b) {
        return a.is<ModelHandle>() && b.is<ModelHandle>() &&
               a.as<ModelHandle &>().id == b.as<ModelHandle &>().id;
      });
  BindMethods(model, kModelMethods);
}

} // namespace

LuaModels &LuaModels::Get() {
  static LuaModels instance;
  return instance;
}

void LuaModels::Init() {
  Events::Subscribe<PreMapUnloaded>([this](const PreMapUnloaded &e) {
    const u64 script = e.script.UID();
    if (!script)
      return;
    std::erase_if(records_, [script](const auto &entry) {
      return entry.second.script == script;
    });
  });
  Events::Subscribe<PreModUnloaded>(
      [this](const PreModUnloaded &e) { RemoveOwned(e.folder, e.owner); });
}

u32 LuaModels::Spawn(const std::string &state, const std::string &owner,
                     const std::string &path, const Vec3 &position,
                     const Vec3 &rotation, const Vec3 &scale,
                     std::string &why) {
  std::string enginePath;
  if (!MapTask::ModelPath(path, enginePath, why))
    return 0;

  MapRef map = CurrentMap();
  if (!map) {
    why = "works while a field map is loaded";
    return 0;
  }
  if (!map.task.IsLoaded()) {
    why = "works once the field map has finished loading";
    return 0;
  }

  const std::string name = std::string(kNamePrefix) + std::to_string(nextId_);
  const PartsLocate part = map.task.AddModel(enginePath, name, why);
  if (!part) {
    why = std::format("could not add '{}', {}", path, why);
    return 0;
  }

  Record record;
  record.state = state;
  record.owner = owner;
  record.path = path;
  record.part = part;
  record.map = map.task;
  record.script = map.script;
  record.position = position;
  record.rotation = rotation;
  record.scale = scale;
  const u32 id = nextId_++;
  records_.emplace(id, std::move(record));
  REXBD_DEBUG("lua models: model {} added from '{}'", id, path);
  return id;
}

bool LuaModels::SetPosition(u32 id, const Vec3 &position) {
  Record *record = Find(id);
  if (!record)
    return false;
  record->position = position;
  record->dirty = true;
  return true;
}

bool LuaModels::SetRotation(u32 id, const Vec3 &rotation) {
  Record *record = Find(id);
  if (!record)
    return false;
  record->rotation = rotation;
  record->dirty = true;
  return true;
}

bool LuaModels::SetScale(u32 id, const Vec3 &scale) {
  Record *record = Find(id);
  if (!record)
    return false;
  record->scale = scale;
  record->dirty = true;
  return true;
}

bool LuaModels::Remove(u32 id) {
  const auto it = records_.find(id);
  if (it == records_.end())
    return false;
  const MapRef map = CurrentMap();
  Record &record = it->second;
  if (OnMap(map, record.map))
    Retire(record);
  records_.erase(it);
  REXBD_DEBUG("lua models: model {} removed", id);
  return true;
}

void LuaModels::RemoveOwned(std::string_view state,
                            std::optional<std::string_view> owner) {
  std::vector<u32> ids;
  for (const auto &[id, record] : records_)
    if (record.state == state && (!owner || record.owner == *owner))
      ids.push_back(id);
  for (const u32 id : ids)
    Remove(id);
}

std::optional<LuaModels::ModelInfo> LuaModels::Info(u32 id) const {
  const auto it = records_.find(id);
  if (it == records_.end())
    return std::nullopt;
  ModelInfo info;
  info.path = it->second.path;
  info.position = it->second.position;
  info.rotation = it->second.rotation;
  info.scale = it->second.scale;
  info.ready = it->second.status == ModelState::Ready;
  return info;
}

std::vector<u32> LuaModels::Ids() const {
  std::vector<u32> ids;
  ids.reserve(records_.size());
  for (const auto &entry : records_)
    ids.push_back(entry.first);
  return ids;
}

void LuaModels::Step() {
  if (records_.empty())
    return;

  const MapRef map = CurrentMap();
  std::vector<u32> forgotten;
  std::vector<u32> abandoned;
  for (auto &[id, record] : records_) {
    if (!OnMap(map, record.map) || !map.task.Lists(record.part) ||
        record.part.IsDead()) {
      forgotten.push_back(id);
      continue;
    }

    if (record.status == ModelState::Loading) {
      if (record.part.IsReady()) {
        record.status = ModelState::Ready;
        REXBD_DEBUG("lua models: model {} loaded", id);
      } else if (++record.waitedSteps > kLoadGiveUpSteps) {
        REXBD_WARN("lua models: model {} '{}' never loaded, removed", id,
                   record.path);
        abandoned.push_back(id);
        continue;
      } else {
        continue;
      }
    }

    if (record.dirty && PartsLocate::BuildTransform(
                            record.position, record.rotation, record.scale,
                            record.matrix))
      record.dirty = false;
    if (!record.dirty)
      record.part.SetTransform(record.matrix);
  }

  for (const u32 id : abandoned) {
    Retire(records_.at(id));
    records_.erase(id);
  }
  if (!forgotten.empty())
    REXBD_DEBUG("lua models: {} model(s) went with their map",
                forgotten.size());
  for (const u32 id : forgotten)
    records_.erase(id);
}

LuaModels::Record *LuaModels::Find(u32 id) {
  const auto it = records_.find(id);
  return it == records_.end() ? nullptr : &it->second;
}

void LuaModels::Retire(Record &record) { record.map.RemovePart(record.part); }

void LuaModels::Bind(lua_State *L) {
  sol::state_view lua(L);
  BindHandle(lua);

  sol::table map = lua["map"];
  LuaFunction::Bind(map, kModelFunctions);
}

std::span<const LuaFunction> LuaModels::Functions() {
  static const std::vector<LuaFunction> all = [] {
    std::vector<LuaFunction> out(kModelFunctions.begin(),
                                 kModelFunctions.end());
    out.insert(out.end(), kModelMethods.begin(), kModelMethods.end());
    return out;
  }();
  return all;
}

} // namespace bd::engine
