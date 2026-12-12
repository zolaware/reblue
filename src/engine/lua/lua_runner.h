/**
 * @file    engine/lua/lua_runner.h
 * @brief   Runs an entry's Lua function through the stock script dispatcher,
 *          one instruction at a time, from inside the bdScriptExecute detour.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#pragma once

#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <rex/types.h>

#include "engine/lua/lua_mod.h"
#include "engine/lua/lua_map.h"
#include "engine/menus/list_menu.h"
#include "engine/script/message_record.h"
#include "engine/script/script.h"

struct lua_State;

namespace bd::engine {

struct LuaFunction;

// Engine thread only, like the Lua it drives.
class LuaRunner {
public:
  enum class Phase { Idle, Running, Finishing };

  // A list the request opens, and the registry reference to the table that
  // holds its items and description function. The reference is freed with the
  // last owner.
  struct ListRequest {
    ListRequest() = default;
    ListRequest(const ListRequest &) = delete;
    ListRequest &operator=(const ListRequest &) = delete;
    ~ListRequest();

    ListMenu::Spec spec;
    LuaMod *mod = nullptr;
    int ref = 0;
  };

  // One instruction as the opcode wrappers stage it, back to back with the
  // records that belong to it.
  struct Request {
    std::vector<u32> words;
    u32 doneOffset = 0;   // bytes in where the counter means it is finished
    u32 choiceOffset = 0; // bytes in of the choice record, when there is one
    u32 choiceCount = 0;
    MessageRecord::Text text; // host text the records name by reserved id
    std::optional<EntrySpeaker> speaker; // of the host text, when one is named
    bool blankPlate = false; // speaker = false, a plate with no name
    std::shared_ptr<ListRequest> list; // set when a list is the wait
    std::optional<u32> battleReturns; // of a battle, the count when it was asked
  };

  static LuaRunner &Get();

  // After the title unloaded, once the mod states are closed. Ends the run
  // without writing to game memory.
  void ResetHostState();

  // Builds the Dialog methods in a state, once, before the mod's own
  // code runs.
  static void BindMenu(lua_State *L);

  // The table Dialog:List takes.
  static std::span<const LuaStruct> Structs();

  // The Dialog methods.
  static std::span<const LuaFunction> Functions();

  // True when it handled the call and left the result in result. Every handled
  // call runs the stock dispatcher at least once.
  bool Execute(const Script &script, u32 mode, u32 &result);

  // Logs that a string of the running dialog's mod had characters the
  // message window cannot draw.
  void WarnAlteredText() const;

  // True only while Running, and only for the script whose dialog it is.
  bool HoldsTeardown(const Script &script) const;

  bool OwnsRecord(u32 record) const;

  // Ends the running dialog the way an error does, without logging one.
  void End(std::string_view reason);

  // Subscribes to PreModUnloaded, once.
  void Init();

  // End, for a dialog running in the given mod's state.
  void EndOwnedBy(std::string_view folder, std::string_view reason);

  // The script task went away. Nothing is written to it, and it is matched by
  // UID, so a task that is already dead still resets the runner.
  void OnScriptGone(const Script &script);

  // Hiding the NPC a dialog runs on stops its Chara update, and the
  // message window waits on that update for the head turn the talk started. So
  // the hide of that one entry is held until the dialog has closed.
  // DeferHide is true when it took the hide, CancelHide when it dropped one.
  bool DeferHide(const Script &script, u32 entryId);
  bool CancelHide(const Script &script, u32 entryId);
  bool HideDeferred(const Script &script, u32 entryId) const;

  // The speaker argument of a text call at index, empty when it is absent or
  // nil. Raises a Lua error for one that names nobody on the running map.
  std::optional<EntrySpeaker> Speaker(lua_State *L, int index) const;

  // The entry id of the enemy argument of s:Battle at index. Raises a Lua
  // error for anything the battle opcode could not start a fight with.
  u32 Enemy(lua_State *L, int index) const;

  // The yield side, for the opcode wrappers.
  bool Accepts(lua_State *L) const;
  void Stage(Request request);

  // The request s:List stages, built from the call's table on the running
  // thread. Raises a Lua error for bad options.
  Request BuildList(lua_State *L) const;

private:
  enum class Reply { None, Done, Nil, Index, Won, Lost };
  enum class Outcome { Waiting, Continue, Gone };

  struct Active {
    Script script;
    u32 entryId = 0;
    EntryKind kind = EntryKind::Npc;
    u32 local = 0;
    bool spendOnce = false; // a stock link or zone, with no local to set
    // defined with map.AddLink, so it plays the open step
    bool opensLink = false;
    std::string folder;
    std::string map;
    std::string speaker; // the NPC's name, shown on the plate of host text
    bool gameNamed = false; // an NPC Lua gave no name, so the game's shows
    u32 speakerModel = 0;
    u32 codeStart = 0; // the entry's own block
    u32 codeSize = 0;
    std::unique_ptr<Dialog> dialog;
    bool started = false;
    bool pending = false;
    bool openStep = false;
    bool opened = false; // a link's open step has been issued
    bool hideOnClose = false;
    Request request;
    ListMenu::State listState = ListMenu::State::Idle;
    Reply reply = Reply::None;
    i64 replyIndex = 0;
  };

  bool Start(const Script &script);
  bool PrepareBuffer();
  u32 RunFrame(u32 mode);
  bool Advance();
  bool Write(const Request &request);
  Outcome Collect();
  bool Finish();
  bool BeginOpenStep();
  void Fail(const std::string &error);
  void Conclude();
  void SetReservedLocal();
  void Reset();
  void Close();
  void BeginList();
  bool TickList();
  void EndList();
  std::string Describe(int index);
  LuaMod *Owner() const;

  Phase phase_ = Phase::Idle;
  Active active_;
  std::optional<Request> staged_;
  u32 buffer_ = 0;
  std::string listError_;
};

} // namespace bd::engine
