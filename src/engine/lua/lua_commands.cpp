/**
 * @file    engine/lua/lua_commands.cpp
 * @brief   Console commands (category "GameState") over the Lua mods.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#include <cstddef>
#include <string_view>

#include <rex/string/text.h>

#include "core/cvar_table.h"

#include "core/logging.h"
#include "engine/lua/lua_mods.h"

namespace {

constexpr size_t kBytesPerKB = 1024;

} // namespace

rex::Result<void> bd::commands::LuaReload(std::string_view args) {
  const std::string_view folder = rex::string::Trim(args);
  bd::engine::LuaMods::Get().RequestReload(folder);
  if (folder.empty())
    REXBD_INFO("lua reload requested for every mod");
  else
    REXBD_INFO("lua reload requested for '{}'", folder);
  return rex::Ok();
}

rex::Result<void> bd::commands::LuaRun(std::string_view args) {
  if (!bd::cvars::Get().devmode.Get()) {
    REXBD_WARN("lua_run needs devmode");
    return rex::Ok();
  }
  std::string_view path = rex::string::Trim(args);
  if (path.size() >= 2 && path.front() == '"' && path.back() == '"')
    path = path.substr(1, path.size() - 2);
  if (path.empty()) {
    REXBD_WARN("usage: lua_run <path>");
    return rex::Ok();
  }
  bd::engine::LuaMods::Get().RequestScratchRun(path);
  return rex::Ok();
}

rex::Result<void> bd::commands::LuaStop(std::string_view args) {
  if (!bd::cvars::Get().devmode.Get()) {
    REXBD_WARN("lua_stop needs devmode");
    return rex::Ok();
  }
  std::string_view path = rex::string::Trim(args);
  if (path.size() >= 2 && path.front() == '"' && path.back() == '"')
    path = path.substr(1, path.size() - 2);
  if (path.empty()) {
    REXBD_WARN("usage: lua_stop <path>");
    return rex::Ok();
  }
  bd::engine::LuaMods::Get().RequestScratchStop(path);
  return rex::Ok();
}

rex::Result<void> bd::commands::LuaExec(std::string_view args) {
  if (!bd::cvars::Get().devmode.Get()) {
    REXBD_WARN("lua_exec needs devmode");
    return rex::Ok();
  }
  const std::string_view code = rex::string::Trim(args);
  if (code.empty()) {
    REXBD_WARN("usage: lua_exec <code>");
    return rex::Ok();
  }
  bd::engine::LuaMods::Get().RequestScratchExec(code);
  return rex::Ok();
}

rex::Result<void> bd::commands::LuaScratchReset(std::string_view) {
  if (!bd::cvars::Get().devmode.Get()) {
    REXBD_WARN("lua_scratch_reset needs devmode");
    return rex::Ok();
  }
  bd::engine::LuaMods::Get().RequestScratchReset();
  return rex::Ok();
}

rex::Result<void> bd::commands::LuaDocs(std::string_view args) {
  if (!bd::cvars::Get().devmode.Get()) {
    REXBD_WARN("lua_docs needs devmode");
    return rex::Ok();
  }
  std::string_view folder = rex::string::Trim(args);
  if (folder.size() >= 2 && folder.front() == '"' && folder.back() == '"')
    folder = folder.substr(1, folder.size() - 2);
  bd::engine::LuaMods::Get().RequestDocs(folder);
  return rex::Ok();
}

rex::Result<void> bd::commands::LuaStatus(std::string_view) {
  const auto status = bd::engine::LuaMods::Get().Status();
  if (status.empty()) {
    REXBD_INFO("lua no mods with scripts");
    return rex::Ok();
  }
  for (const auto &mod : status) {
    REXBD_INFO("lua {:<24} {:<6} {} KB", mod.folder,
               mod.failed ? "failed" : "ok", mod.memoryBytes / kBytesPerKB);
    for (const auto &[event, count] : mod.handlers)
      REXBD_INFO("lua   {:<20} {} handler(s)", event, count);
  }
  return rex::Ok();
}
