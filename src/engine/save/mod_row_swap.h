/**
 * @file    engine/save/mod_row_swap.h
 * @brief   Takes the rows a mod added out of a save block and puts them back.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <map>
#include <string>
#include <string_view>

#include <rex/types.h>
#include <toml++/toml.h>

#include "engine/db/game_tables.h"
#include "engine/mirror.h"
#include "engine/save/save_manager.h"

namespace bd::engine {

class ModRowSwap {
public:
  static ModRowSwap &Get();
  static bool Lists(const MirrorCollection &table);

  void Extract();
  void Inject(const SaveSession &session);
  void Clean();
  void Place(const ModRowKey &row);
  void Hold(std::string_view folder);

  // After the title unloaded. Clears the held rows.
  void Reset() {
    held_.clear();
    restored_ = 0;
  }

private:
  std::map<std::string, toml::array, std::less<>> held_;
  u32 restored_ = 0;
};

} // namespace bd::engine
