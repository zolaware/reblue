/**
 * @file    engine/cheats_commands.cpp
 * @brief   Console commands over the cheat toggles. The toggles are settings in
 *          bd::cvars::Table, so setting one by its setting name works too;
 *          these read as verbs beside the existing game_set_ setters.
 *
 * @license BSD 3-Clause License
 */
#include <cctype>
#include <string>
#include <string_view>

#include <rex/result.h>

#include "core/cvar_table.h"
#include "core/logging.h"
#include "engine/cheats.h"
#include "engine/db/game_tables.h"

namespace {

// Accepts the spellings a player reaches for, so a toggle is not a guess.
// Empty input means "flip it", which is what a bare command should do.
bool ParseToggle(std::string_view a, bool current, bool &out) {
  size_t i = 0, j = a.size();
  while (i < j && std::isspace(static_cast<unsigned char>(a[i])))
    ++i;
  while (j > i && std::isspace(static_cast<unsigned char>(a[j - 1])))
    --j;
  const std::string_view t = a.substr(i, j - i);
  if (t.empty()) {
    out = !current;
    return true;
  }
  if (t == "1" || t == "on" || t == "true") {
    out = true;
    return true;
  }
  if (t == "0" || t == "off" || t == "false") {
    out = false;
    return true;
  }
  return false;
}

void DumpItemAndSkillTable(std::string_view args) {
  u32 first = 1;
  u32 last = 900;
  {
    // Two optional bounds, whitespace separated. Anything unparsable
    // leaves the default range in place rather than failing the command.
    const char *p = args.data();
    const char *end = p + args.size();
    auto next = [&](u32 &out) {
      while (p < end && std::isspace(static_cast<unsigned char>(*p)))
        ++p;
      const char *start = p;
      u32 val = 0;
      while (p < end && std::isdigit(static_cast<unsigned char>(*p)))
        val = val * 10 + static_cast<u32>(*p++ - '0');
      if (p != start)
        out = val;
    };
    next(first);
    next(last);
  }
  auto &t = bd::engine::GameTables::Get();
  const auto &itemTable = bd::engine::GameTables::ItemTable();
  u32 items = 0;
  u32 skills = 0;
  for (u32 id = first; id <= last; ++id) {
    const bool hasItem = static_cast<bool>(itemTable.Get(id));
    const bool hasSkill = t.SkillRecord(id) != 0;
    if (!hasItem && !hasSkill)
      continue;
    if (hasItem)
      ++items;
    if (hasSkill)
      ++skills;
    REXBD_INFO("[table] {:4} {:5} {:5} | item='{}' skill='{}'", id,
               hasItem ? "ITEM" : "", hasSkill ? "SKILL" : "",
               hasItem ? t.ItemName(id) : std::string(),
               hasSkill ? t.SkillName(id) : std::string());
  }
  REXBD_INFO("[table] ids {}..{}: {} item record(s), {} skill record(s)", first,
             last, items, skills);
}

} // namespace

rex::Result<void> bd::commands::GameCheats(std::string_view) {
  const auto &c = bd::engine::Cheats::Get();
  REXBD_INFO("[cheats] invincible={} infinite_mp={} infinite_gold={} "
             "status_immune={} unlock_classes={} one_hit_kill={}",
             c.Invincible(), c.InfiniteMP(), c.InfiniteGold(),
             c.StatusImmune(), c.UnlockClasses(), c.OneHitKill());
  REXBD_INFO("[cheats] attack=x{} magic_attack=x{} defence=x{} "
             "magic_defence=x{} agility=x{} stat_bonus=+{}",
             c.AttackMult(), c.MagicAttackMult(), c.DefenceMult(),
             c.MagicDefenceMult(), c.AgilityMult(), c.StatBonus());
  REXBD_INFO("[cheats] per fight: exp=x{} sp=x{} gold=x{} medals=x{}",
             c.ExpMult(), c.SpMult(), c.GoldMult(), c.MedalsMult());
  REXBD_INFO("[cheats] infinite_medals={} infinite_items={}",
             c.InfiniteMedals(), c.InfiniteItems());
  REXBD_INFO("[cheats] give_all_items={} (an action; clears itself)",
             c.GiveAllItems());
  REXBD_INFO("[cheats] toggles take on|off or nothing to flip; the "
             "multipliers are the bd.cheat_* settings");
  return rex::Ok();
}

rex::Result<void> bd::commands::GameItemTable(std::string_view args) {
  DumpItemAndSkillTable(args);
  return rex::Ok();
}

rex::Result<void> bd::commands::GameItems(std::string_view args) {
  DumpItemAndSkillTable(args);
  return rex::Ok();
}

rex::Result<void> bd::commands::GameOneHitKill(std::string_view args) {
  auto &c = bd::engine::Cheats::Get();
  bool want = false;
  if (!ParseToggle(args, c.OneHitKill(), want)) {
    REXBD_WARN("[cheats] usage: game_one_hit_kill [on|off]");
    return rex::Ok();
  }
  if (!c.SetOneHitKill(want)) {
    REXBD_WARN("[cheats] write failed");
    return rex::Ok();
  }
  REXBD_INFO("[cheats] one_hit_kill={}", c.OneHitKill());
  return rex::Ok();
}

rex::Result<void> bd::commands::GameCheatDiag(std::string_view args) {
  const bool now = bd::engine::CheatDiagEnabled();
  bool want = false;
  if (!ParseToggle(args, now, want)) {
    REXBD_WARN("[cheats] usage: game_cheat_diag [on|off]");
    return rex::Ok();
  }
  if (!bd::cvars::Get().cheat_diag.Set(want).has_value()) {
    REXBD_WARN("[cheats] write failed");
    return rex::Ok();
  }
  REXBD_INFO("[cheats] cheat_diag={} (logs a line whenever a cheat acts)",
             bd::engine::CheatDiagEnabled());
  return rex::Ok();
}

rex::Result<void> bd::commands::GameStatusImmune(std::string_view args) {
  auto &c = bd::engine::Cheats::Get();
  bool want = false;
  if (!ParseToggle(args, c.StatusImmune(), want)) {
    REXBD_WARN("[cheats] usage: game_status_immune [on|off]");
    return rex::Ok();
  }
  if (!c.SetStatusImmune(want)) {
    REXBD_WARN("[cheats] write failed");
    return rex::Ok();
  }
  REXBD_INFO("[cheats] status_immune={}", c.StatusImmune());
  return rex::Ok();
}

rex::Result<void> bd::commands::GameUnlockClasses(std::string_view args) {
  auto &c = bd::engine::Cheats::Get();
  bool want = false;
  if (!ParseToggle(args, c.UnlockClasses(), want)) {
    REXBD_WARN("[cheats] usage: game_unlock_classes [on|off]");
    return rex::Ok();
  }
  if (!c.SetUnlockClasses(want)) {
    REXBD_WARN("[cheats] write failed");
    return rex::Ok();
  }
  REXBD_INFO("[cheats] unlock_classes={}", c.UnlockClasses());
  return rex::Ok();
}

rex::Result<void> bd::commands::GameInvincible(std::string_view args) {
  auto &c = bd::engine::Cheats::Get();
  bool want = false;
  if (!ParseToggle(args, c.Invincible(), want)) {
    REXBD_WARN("[cheats] usage: game_invincible [on|off]");
    return rex::Ok();
  }
  if (!c.SetInvincible(want)) {
    REXBD_WARN("[cheats] write failed");
    return rex::Ok();
  }
  REXBD_INFO("[cheats] invincible={}", c.Invincible());
  return rex::Ok();
}

rex::Result<void> bd::commands::GameInfiniteMP(std::string_view args) {
  auto &c = bd::engine::Cheats::Get();
  bool want = false;
  if (!ParseToggle(args, c.InfiniteMP(), want)) {
    REXBD_WARN("[cheats] usage: game_infinite_mp [on|off]");
    return rex::Ok();
  }
  if (!c.SetInfiniteMP(want)) {
    REXBD_WARN("[cheats] write failed");
    return rex::Ok();
  }
  REXBD_INFO("[cheats] infinite_mp={}", c.InfiniteMP());
  return rex::Ok();
}

rex::Result<void> bd::commands::GameInfiniteGold(std::string_view args) {
  auto &c = bd::engine::Cheats::Get();
  bool want = false;
  if (!ParseToggle(args, c.InfiniteGold(), want)) {
    REXBD_WARN("[cheats] usage: game_infinite_gold [on|off]");
    return rex::Ok();
  }
  if (!c.SetInfiniteGold(want)) {
    REXBD_WARN("[cheats] write failed");
    return rex::Ok();
  }
  REXBD_INFO("[cheats] infinite_gold={}", c.InfiniteGold());
  return rex::Ok();
}
