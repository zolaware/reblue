/**
 * @file    engine/lua/lua_models.h
 * @brief   map.AddModel: models a script spawns into the loaded field map,
 *          and the record of which script owns each one.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#pragma once

#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <rex/types.h>

#include "engine/map/map_task.h"

struct lua_State;

namespace bd::engine {

struct LuaFunction;

struct ModelHandle {
  u32 id = 0;
};

// Engine thread only. Every record belongs to one loaded map task, and the
// engine frees the parts with that task, so a map change forgets the records
// without touching engine memory.
class LuaModels {
public:
  static LuaModels &Get();

  // Subscribes to the map unload, once.
  void Init();

  // After the title unloaded. Clears the records without retiring their
  // parts.
  void Reset() { records_.clear(); }

  // Before the stock game step: checks the map, publishes each ready model's
  // matrix and its bones.
  void Step();

  // Removes the models a state spawned, all of them or only those its owner
  // spawned. The owner is the file a scratch run came from, empty for a mod.
  void RemoveOwned(std::string_view state,
                   std::optional<std::string_view> owner = std::nullopt);

  // Adds map.AddModel, map.GetModels and the model handle type. map must
  // exist already. Models the script spawns belong to the mod folder and to the
  // run owner at the time of the call.
  static void Bind(lua_State *L);

  // map.AddModel, map.GetModels and the Model methods.
  static std::span<const LuaFunction> Functions();

  struct ModelInfo {
    std::string path;
    Vec3 position{};
    Vec3 rotation{};
    Vec3 scale{};
    bool ready = false;
  };

  u32 Spawn(const std::string &state, const std::string &owner,
            const std::string &path, const Vec3 &position,
            const Vec3 &rotation, const Vec3 &scale, std::string &why);
  bool SetPosition(u32 id, const Vec3 &position);
  bool SetRotation(u32 id, const Vec3 &rotation);
  bool SetScale(u32 id, const Vec3 &scale);
  bool Remove(u32 id);
  std::optional<ModelInfo> Info(u32 id) const;
  std::vector<u32> Ids() const;

private:
  LuaModels() = default;

  enum class ModelState { Loading, Ready };

  struct Record {
    std::string state;
    std::string owner;
    std::string path;
    PartsLocate part;
    MapTask map;
    u64 script = 0; // UID
    Vec3 position{};
    Vec3 rotation{};
    Vec3 scale{};
    ModelState status = ModelState::Loading;
    u32 waitedSteps = 0;
    bool dirty = true;
    ModelMatrix matrix{};
  };

  Record *Find(u32 id);
  static void Retire(Record &record);

  std::map<u32, Record> records_;
  u32 nextId_ = 1;
};

} // namespace bd::engine
