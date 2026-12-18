/**
 * @file    engine/lua/lua_mod.h
 * @brief   One mod's Lua scripts: a sandboxed state, the libraries it sees,
 *          and the event handlers it registered.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#pragma once

#include <cstddef>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <rex/types.h>
#include <toml++/toml.h>

struct lua_State;

namespace bd::engine {

class LuaMod;
class Script;
struct LuaFunction;
struct SkillCapture;

enum class ResumeResult { Yielded, Finished, Failed };

// What one run of Lua may spend. A call into a mod and a dialog's
// frame each carry their own, so one never charges the other.
struct LuaBudget {
  u64 instructions = 0;
  const char *tripped = nullptr; // the limit that was spent, if one was
};

// The only value an opcode wrapper may yield with. A yield with anything else
// is the mod calling coroutine.yield, which an entry function cannot do.
const void *LuaYieldMarker();

// One entry function running as a coroutine on its mod's state. The thread
// is closed when it finishes, fails, or the dialog is ended.
class Dialog {
public:
  ~Dialog();
  Dialog(const Dialog &) = delete;
  Dialog &operator=(const Dialog &) = delete;

  lua_State *Thread() const { return thread_; }
  bool IsOpen() const { return thread_ != nullptr; }
  LuaMod *Owner() const { return owner_; }

  // Starts the budget over, once per game frame.
  void NewFrame() { budget_ = LuaBudget{}; }

private:
  friend class LuaMod;
  Dialog() = default;

  LuaMod *owner_ = nullptr;
  lua_State *thread_ = nullptr;
  int ref_ = 0;
  LuaBudget budget_;
};

// A script\<folder>\<stem>.lua of a mod, found by scanning its folder. Both
// names are lowercase.
struct SceneScriptFile {
  std::string folder;
  std::string stem;
  std::filesystem::path path;
};

struct LuaModInfo {
  std::string folder;  // mod folder name, and the prefix on every log line
  std::string id;
  std::string name;    // from mod.toml, falling back to the folder
  std::string version; // may be empty
  std::filesystem::path luaRoot; // <mod folder>/lua
  std::vector<SceneScriptFile> sceneScripts;
};

// Engine thread only, like everything that calls into Lua.
class LuaMod {
public:
  explicit LuaMod(LuaModInfo info);
  ~LuaMod();

  // The scene script files under <mod folder>/script, found without running
  // any Lua.
  static std::vector<SceneScriptFile>
  FindSceneScripts(const std::filesystem::path &modFolder);
  // The text of a mod file's bytes, without a leading UTF-8 byte order mark.
  static std::string ModText(std::span<const u8> bytes);
  LuaMod(const LuaMod &) = delete;
  LuaMod &operator=(const LuaMod &) = delete;

  // Opens the state and runs lua/main.lua when the mod has one. False when
  // that errored, in which case the state is closed and Failed() holds.
  bool Load(const toml::table &saveData);

  // After the title unloaded. Closes the state without publishing
  // PreModUnloaded, so no subscriber writes to game memory.
  void Discard();

  std::optional<toml::table> SaveData(std::string &error) const;
  void SetSaveData(const toml::table &data);

  // Opens the state and binds its libraries without running anything. Run
  // and RunPath then execute chunks in it, as the scratch state does.
  bool Init();

  // Opens a capture state for one skill file: the sandbox and limits of a mod
  // state, with only db, log, print and the enum constants bound. Each
  // db.skill:Add call appends its definition to calls instead of adding it,
  // and every other library raises naming the call. Nothing
  // it runs reaches the tables or the events, and closing it publishes no
  // PreModUnloaded. calls must outlive the state.
  bool InitCapture(std::vector<SkillCapture> &calls);

  // Runs a chunk once in a capture state. False with the error, its traceback
  // left out, when the chunk does not load or raises.
  bool Capture(const std::string &text, const std::string &chunk,
               std::string &error);

  // Runs a chunk once. An error logs its traceback and leaves the state
  // usable, and only a state that cannot be used at all is closed and Failed.
  // Every handler and model the chunk creates is recorded under owner, and a
  // handler keeps its owner when it runs later.
  bool Run(const std::string &text, const std::string &chunk,
           const std::string &owner = {});
  bool RunPath(const std::filesystem::path &path,
               const std::string &owner = {});

  // Removes the handlers, map hooks, models and defined rows that runs under
  // owner created.
  void RemoveOwned(std::string_view owner);

  const LuaModInfo &Info() const { return info_; }
  bool Failed() const { return failed_; }
  size_t HandlerCount(std::string_view event) const;
  size_t MemoryBytes() const { return used_; }

  // Calls every handler registered for event. fill pushes the arguments and
  // returns how many, and runs once per handler, so no handler sees another's
  // edits. after, when set, runs after each handler that returned without
  // error with the first argument fill pushed on top of the stack, and leaves
  // the stack as it found it.
  bool Dispatch(
      std::string_view event, const std::function<i32(lua_State *)> &fill,
      const std::function<void(lua_State *)> &after = {},
      const std::function<std::optional<std::string>(lua_State *)> &result =
          {});

  void StepTimers();

  static void AddInternalHandler(lua_State *L, std::string_view event);

  // The global functions and the log, mod, hook and timer libraries.
  static std::span<const LuaFunction> Functions();

  // Opens the standard libraries a mod state has and removes the functions
  // the sandbox withholds.
  static void OpenSandbox(lua_State *L);

  // Whether the mod ships a script file for the scene with this folder and
  // stem, which are compared ignoring case.
  bool HasSceneScript(std::string_view folder, std::string_view stem) const;

  // Runs this mod's OnPreMapLoaded hooks in the order added, then its script
  // file for the scene. The file runs once per load of the mod, when its scene
  // first loads. rebind is the reload path: nothing is added, and the
  // definitions are matched by order to the entries this mod already has on
  // the script task, which only get their functions replaced.
  void RunMapInit(const Script &script, std::string_view folder,
                  std::string_view stem, bool rebind);

  // Forgets the entry functions bound to one script task.
  void DropEntries(const Script &script);

  bool HasEntry(const Script &script, u32 entryId) const;
  void RemoveEntry(const Script &script, u32 entryId);

  // Starts the entry's function as a coroutine. pushArg pushes the one
  // argument it receives onto the state's stack. Null when the mod has no such
  // function or the state is closed.
  std::unique_ptr<Dialog>
  StartDialog(const Script &script, u32 entryId,
              const std::function<void(lua_State *)> &pushArg);

  // Resumes with nargs values already pushed on the dialog's thread, the
  // function and its argument on the first call. Anything but Yielded closes
  // the thread, and Failed fills error.
  ResumeResult Resume(Dialog &c, int nargs, std::string &error);

  void EndDialog(Dialog &c);

  // Frees a registry reference a request kept. Does nothing once the state is
  // closed.
  void Release(int ref);

  // Calls description(item, index) of the table kept at ref, which holds the
  // function and the items, under a budget of its own. index is one based. A
  // result of nil is empty text.
  bool CallDescription(int ref, int index, std::string &text,
                       std::string &error);

private:
  struct State;

  static void *Alloc(void *ud, void *ptr, size_t osize, size_t nsize);

  static std::span<const LuaFunction> RequireFunctions();
  static std::span<const LuaFunction> ModFunctions();
  static std::span<const LuaFunction> HookFunctions();
  static std::span<const LuaFunction> TimerFunctions();

  bool Open(const std::function<void()> &bind);
  void BindBase();
  void Bind();
  void BindCapture(std::vector<SkillCapture> &calls);
  bool RunChunk(const std::string &text, const std::string &chunk);
  bool LoadSceneScript(size_t index);
  bool RunFile(const std::filesystem::path &path, const std::string &chunk);
  void Fail(std::string_view why);
  void Close();

  LuaModInfo info_;
  std::unique_ptr<State> state_;
  size_t used_ = 0;
  bool failed_ = false;
  bool capture_ = false;
};

} // namespace bd::engine
