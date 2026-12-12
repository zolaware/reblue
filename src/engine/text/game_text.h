/**
 * @file    engine/text/game_text.h
 * @brief   Resolves "@game:" catalog values against Blue Dragon's own message
 *          tables, so our menus can borrow the terms it already ships.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#pragma once

#include <rex/utility.h>

namespace bd::engine {

class GameText : public rex::NonCopyable {
public:
  static GameText &Get();

  // Sets the I18N locale to the one the guest latched from bd_boot.ini, else
  // the bd.language cvar, else the OS. Safe before the guest exists. The
  // installer picks its locale this way. The first call hands I18N a resolver
  // over the installed packs. Its lookups fail until the game data root is
  // known.
  void SyncLocale();

  // Clears the cached tables. The next lookup reads the installed packs again.
  void Reload();

private:
  GameText() = default;

  bool resolverInstalled_ = false;
};

} // namespace bd::engine
