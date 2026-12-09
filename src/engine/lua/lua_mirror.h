/**
 * @file    engine/lua/lua_mirror.h
 * @brief   db: the mirror collections served to Lua.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#pragma once

#include <span>

#include <rex/types.h>

#include "engine/lua/lua_state.h"
#include "engine/mirror.h"

struct lua_State;

namespace bd::engine {

class LuaDB {
public:
  enum class Mode { kRun, kCapture };

  struct Addable {
    const MirrorCollection *collection = nullptr;
    std::span<const LuaField> args;
    void (*run)(lua_State *L, int definition) = nullptr;
    void (*capture)(lua_State *L, int definition) = nullptr;
  };

  static std::span<const Addable> Addables();

  static void Bind(lua_State *L,
                   std::span<const MirrorCollection *const> collections,
                   Mode mode);

  // The methods of db.<name> for one collection. Engine thread.
  static std::span<const LuaFunction> Methods(const MirrorCollection &rows);

  // The methods of DBRow.
  static std::span<const LuaFunction> RowMethods();
};

} // namespace bd::engine
