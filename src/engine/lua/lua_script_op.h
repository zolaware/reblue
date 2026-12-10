/**
 * @file    engine/lua/lua_script_op.h
 * @brief   The OnPreScriptOpRun event: a scene script opcode about to run.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#pragma once

#include <span>
#include <string_view>

#include <rex/types.h>

#include "engine/mirror.h"

namespace bd::engine {

inline constexpr const char *kLuaPreScriptOpRunEvent = "OnPreScriptOpRun";

// The payload an OnPreScriptOpRun handler receives.
std::span<const LuaStruct> ScriptOpStructs();

struct ScriptOpCall {
  u32 opcode = 0;
  std::string_view scene; // the .rpj stem
  u32 entry = 0;
  std::span<u32> args; // host copies of the argument words
  bool skip = false;
};

// Engine thread. Offers the instruction to every mod and leaves each
// handler's changes to args and skip in call. Does nothing when no mod
// handles OnPreScriptOpRun.
void RunScriptOp(ScriptOpCall &call);

// The top of the engine's dispatch loop, for the instruction record about to
// run on the script task. Offers it to Lua and applies what a handler changed.
void OnScriptOpDispatch(u32 script, u32 record);

// After the stock dispatcher returns, puts the original words back once the
// script has moved off the instruction.
void AfterScriptExecute();

// Forgets the instruction the hook was tracking, putting back any argument a
// handler changed. The runner reuses one record address, so it calls this
// before it writes each new instruction there.
void ReleaseTrackedScriptOp();

// Whether a handler skipped the instruction at record since the last release.
bool TakeSkippedScriptOp(u32 record);

// After the title unloaded. Clears the tracked instruction and the skip
// without putting any word back.
void ResetScriptOp();

} // namespace bd::engine
