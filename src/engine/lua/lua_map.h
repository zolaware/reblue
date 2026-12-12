/**
 * @file    engine/lua/lua_map.h
 * @brief   One mod's map building: the map calls an OnPreMapLoaded hook makes,
 *          and the Lua functions of the entries it added.
 *          LuaEntries holds what every mod defined for each loaded map.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#pragma once

#include <cstddef>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <sol/sol.hpp>

#include <rex/types.h>

#include "engine/mirror.h"
#include "engine/script/scene_file.h"
#include "engine/script/script.h"

namespace bd::engine {

struct LuaFunction;

struct DefinedTeam {
  u32 index = 0;
  std::string owner; // folder of the mod that defined it
};

// Who speaks a line of host text: the character number the message record
// carries, and the plate name, which is the game's own when empty.
struct EntrySpeaker {
  u32 model = 0;
  std::string name;
};

// Engine thread only, like the Lua that fills it.
class LuaEntries {
public:
  static LuaEntries &Get();

  // The parsed scene image of the map being loaded, which every map
  // function edits in call order, and the map's teams. Define,
  // DefineTeam, RemoveEntry, the setters and ClaimScript act on them.
  // Between BeginEdit and EndEdit only.
  void BeginEdit(const Script &script, SceneImage &image, TeamImage &teams);
  void EndEdit();

  // Null unless script is the one being edited.
  SceneImage *Editing(const Script &script) const;

  // Adds the entry to the image. Zero when the map has no reserved local
  // left for a link or zone, or the image refuses the entry.
  u32 Define(const Script &script, const EntryDefinition &definition,
             const std::string &owner);

  // Adds an NPC entry to the map that is up through Script::AddNPC. Zero
  // when the definition is not an NPC or the script refuses it.
  u32 DefineLive(const Script &script, const EntryDefinition &definition,
                 const std::string &owner);

  // Marks an entry DefineLive added as removed and forgets its function.
  // False for any other entry.
  bool RemoveLive(const Script &script, u32 entryId);

  // Adds a team of these enemies after the teams the map has and returns
  // its index. Empty when script is not the one being edited.
  std::optional<u32> DefineTeam(const Script &script,
                                std::span<const u32> enemies,
                                const std::string &owner);

  // Every team defined for the script task, in index order.
  std::span<const DefinedTeam> Teams(const Script &script) const;

  // Drops the entry from the image, and the function and record of a defined
  // one. False when the image holds no entry with the id.
  bool RemoveEntry(const Script &script, u32 entryId);
  bool SetPosition(const Script &script, u32 entryId, f32 x, f32 y, f32 z);
  bool SetFacing(const Script &script, u32 entryId, f32 degrees);

  // The model of an NPC entry and the radius of a zone entry, defined or from
  // the scene. False when the entry is gone or has none to change.
  bool SetModel(const Script &script, u32 entryId, u32 model);
  bool SetRadius(const Script &script, u32 entryId, f32 radius);

  // Sets the range of every block of the entry that has a chapter test.
  bool SetChapters(const Script &script, u32 entryId, SceneChapters chapters);

  // The name Lua gave an NPC entry, defined or stock, which the message plate
  // and the name over its head show. SetName is false when the entry is gone
  // or is no NPC. Name is empty when Lua gave none.
  bool SetName(const Script &script, u32 entryId, const std::string &name);
  std::string_view Name(const Script &script, u32 entryId) const;

  // Makes the entry run a Lua function, which a stock entry needs its script
  // blocks replaced for. False when the entry is gone, is not an NPC, link or
  // zone, or holds no script block to replace.
  bool ClaimScript(const Script &script, u32 entryId,
                   const std::string &owner);

  // A stock link or zone entry has no reserved local to remember that it
  // fired, so the runner records it here until the map unloads.
  bool Spent(const Script &script, u32 entryId) const;
  void SetSpent(const Script &script, u32 entryId);

  // False for an entry that was removed.
  bool IsLuaEntry(const Script &script, u32 entryId) const;

  // Whether any script task has bookkeeping, which is one test for the code
  // that runs on every instruction batch.
  bool Any() const { return !scripts_.empty(); }
  // Null for an entry that was removed.
  const DefinedEntry *Find(const Script &script, u32 entryId) const;

  // Every entry defined for the script task, the removed ones included.
  std::span<const DefinedEntry> Defined(const Script &script) const;

  // Everything bound to one script task. Found by its UID, so it works on a
  // task that is already dead.
  void Drop(const Script &script);

  // The reload path. Runs every mod's map functions again against a parsed
  // copy of the stock scene, so a handle reads what the first load saw and the
  // edits go to a scratch image that is thrown away.
  void Rebind(const Script &script);

  // The scene image the load step copied, as the engine is about to link it.
  // When a mod hooks OnPreMapLoaded, its hooks edit a parsed copy and
  // the grown file goes to install, which swaps it in for the engine's own and
  // reports whether it could. Anything that cannot be parsed, rebuilt byte for
  // byte or installed leaves the stock image alone.
  void Rewrite(const Script &script, std::span<const u8> image,
               const std::function<bool(std::span<const u8>)> &install);

  // The scene buffer of the script task is about to be freed.
  void OnSceneFreed(const Script &script);

  // After the title unloaded. Clears every script task's bookkeeping.
  void Reset();

private:
  // What Lua defined and recorded for one script task.
  struct ScriptEntries {
    std::vector<DefinedEntry> defined;
    std::vector<DefinedTeam> teams;
    std::vector<u8> stock; // the scene before edits
    std::unordered_set<u32> spent;
    std::unordered_map<u32, std::string> stockNames; // by entry id
  };

  DefinedEntry *FindMutable(const Script &script, u32 entryId);

  SceneImage *editing_ = nullptr;
  TeamImage *editingTeams_ = nullptr;
  u64 editingScript_ = 0; // UID
  std::set<std::string, std::less<>> unedited_;
  std::unordered_map<u64, ScriptEntries> scripts_; // by script task UID
};

struct Entity {
  Script script;
  u32 id = 0;
  std::string stem;
  std::shared_ptr<bool> building;
};

// Engine thread only, like the state it lives in.
class LuaMap {
public:
  static sol::object MakeLive(lua_State *L, u32 id);

  // The tables the map building calls take.
  static std::span<const LuaStruct> Structs();

  // The map building calls and the Team and Entity methods.
  static std::span<const LuaFunction> Functions();

  // Adds the map building calls and the entity lookups to map. folder names
  // the mod on every entry it adds.
  void Bind(sol::state_view lua, std::string folder);

  // The speaker the value at index names on the map script is running: an
  // entity, which must be an NPC that is up, or a model
  // as map.AddNPC takes one. Anything else raises a Lua error.
  static EntrySpeaker Speaker(lua_State *L, int index, const Script &script);

  // The entry id of the enemy the value at index names on the map script is
  // running: an entity or an entry id. Raises a Lua
  // error unless the engine has that enemy's party built.
  static u32 EnemyEntry(lua_State *L, int index, const Script &script);

  // The reload path. Between the two, the map methods add nothing and match
  // each definition by order to an entry of this mod already on the script
  // task. EndRebind swaps the functions in and is false when the count or a
  // kind differs, in which case every function of the script is dropped.
  void BeginRebind(const Script &script);
  bool EndRebind(const Script &script);

  // Until End, the map building calls add entries to the scene image being
  // loaded and remove, read and edit its entries. While rebinding the removals
  // and edits do nothing.
  void Begin(const Script &script);
  void End();

  bool Has(const Script &script, u32 entryId) const;

  // Null when no function is bound to the entry.
  const sol::main_protected_function *Function(const Script &script,
                                               u32 entryId) const;
  void Remove(const Script &script, u32 entryId);

  // Everything bound to one script task.
  void Drop(const Script &script);

  // Releases every Lua reference. Must run before the state closes.
  void Clear();

private:
  struct Run;
  using Key = std::pair<u64, u32>; // script task UID, entry id

  std::optional<u32> Add(lua_State *L, const Run &run,
                         const EntryDefinition &definition,
                         std::optional<sol::main_protected_function> fn);

  // The map.AddNPC of a map that is up, which returns a live entity.
  sol::object AddLive(lua_State *L, const EntryDefinition &definition,
                      std::optional<sol::main_protected_function> fn);

  // Hides an entry AddLive added and marks it removed. False for any other
  // entry.
  static bool RemoveLive(const Script &script, u32 entryId);

  // The index of the team a map.AddTeam call defines, or while
  // rebinding the index its call of the first load got.
  std::optional<u32> Team(lua_State *L, const Run &run,
                          std::span<const u32> enemies);

  std::shared_ptr<Run> BuildRun() const;

  // The LuaMap Bind bound to the state.
  static LuaMap &Current(lua_State *L);
  static sol::object HandleOf(lua_State *L, const std::shared_ptr<Run> &run,
                              u32 id);

  // The Lua functions of the map library, which find their LuaMap through
  // Current.
  static sol::object LuaAddNPC(sol::this_state ts, sol::table definition);
  static sol::object LuaAddLink(sol::this_state ts, sol::table definition);
  static sol::object LuaAddZone(sol::this_state ts, sol::table definition);
  static sol::object LuaAddTeam(sol::this_state ts, sol::table definition);
  static sol::object LuaAddEnemy(sol::this_state ts, sol::table definition);
  static bool LuaRemove(sol::this_state ts, sol::object entity);
  static sol::object LuaGetEntity(sol::this_state ts, sol::object entity);
  static sol::table LuaGetEntities(sol::this_state ts);
  static sol::object LuaGetLocations(sol::this_state ts, sol::object stem);
  static sol::table LuaGetNames(sol::this_state ts);
  static bool LuaShowMessage(sol::this_state ts, sol::object message,
                             sol::object count);
  static sol::optional<lua_Integer> LuaClear(sol::this_state ts,
                                             sol::object type);

  // The methods of Entity that change an entry or bind a function to it, which
  // find their LuaMap through Current.
  static bool LuaEntitySetPos(const Entity &h, sol::object value,
                              sol::this_state ts);
  static bool LuaEntitySetFacing(const Entity &h, sol::object value,
                                 sol::this_state ts);
  static bool LuaEntitySetModel(const Entity &h, sol::object value,
                                sol::this_state ts);
  static bool LuaEntitySetRadius(const Entity &h, sol::object value,
                                 sol::this_state ts);
  static bool LuaEntitySetChapters(const Entity &h, lua_Integer from,
                                   lua_Integer to, sol::this_state ts);
  static bool LuaEntityRemove(const Entity &h, sol::this_state ts);
  static bool LuaEntitySetTalkHandler(const Entity &h, sol::object fn,
                                      sol::this_state ts);
  static bool LuaEntitySetOpenHandler(const Entity &h, sol::object fn,
                                      sol::this_state ts);
  static bool LuaEntitySetEnterHandler(const Entity &h, sol::object fn,
                                       sol::this_state ts);
  static bool BindFunction(const Entity &h, sol::this_state ts,
                           SceneEntryType type, const sol::object &fn);

  // Binds fn to an entry the scene already holds, or one a mod added, in place
  // of the function it had.
  void Replace(const Script &script, u32 entryId,
               sol::main_protected_function fn);

  // Registers the type of the handles the map building calls return.
  void BindHandle(sol::state_view lua);

  static std::span<const LuaFunction> MapFunctions();
  static std::span<const LuaFunction> EntityMethods();

  struct Expected {
    u32 id = 0;
    EntryKind kind = EntryKind::Npc;
    bool removed = false;
  };

  struct Rebind {
    std::vector<Expected> expected; // in definition order
    size_t next = 0;
    std::vector<u32> teams; // the indexes this mod's teams got, in order
    size_t nextTeam = 0;
    bool mismatch = false;
    std::vector<std::pair<u32, sol::main_protected_function>> bound;
    std::vector<std::pair<u32, sol::main_protected_function>> assigned;
  };

  std::string folder_;
  std::map<Key, sol::main_protected_function> functions_;
  std::shared_ptr<Run> run_;
  std::optional<Rebind> rebind_;
};

} // namespace bd::engine
