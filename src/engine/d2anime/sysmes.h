/**
 * @file    engine/d2anime/sysmes.h
 * @brief   The engine's notice popup and the variables both popups read.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause - see LICENSE
 */
#pragma once

#include "engine/d2anime/anime_layout.h"
#include "engine/d2anime/sel_mes_win_task.h"
#include "engine/task.h"

#include <string>
#include <string_view>

#include <rex/types.h>

namespace bd::engine {

// Both popups read these out of their parent's AnimeVarBag, so a screen that
// raises one declares this block in its CSV. Past the text they are the
// popups' whole appearance: the engine's defaults leave them unsized.
struct SysMesVars {
  // SelMesWinConfig_LoadStrings("RBDEL").
  vString sq1{"RBDEL_SQ1", ""};
  vString sq2{"RBDEL_SQ2", ""};
  vString sq3{"RBDEL_SQ3", ""};
  vString sa1{"RBDEL_SA1", ""};
  vString sa2{"RBDEL_SA2", ""};
  vFloat fs{"RBDEL_FS", 32.0};
  vFloat ln{"RBDEL_LN", 2.0};
  vPos ps{"RBDEL_PS", -1, 260, 870, 305, -100, true};
  vPos ofs{"RBDEL_OFS", 230, 185, 0, 0};
  vColor wcl{"RBDEL_WCL", 0, 0, 0, 192};       // window
  vColor ecl{"RBDEL_ECL", 192, 192, 192, 255}; // edge
  vColor fcl{"RBDEL_FCL", 240, 240, 240, 255}; // frame

  // NormMesWinConfig_LoadStrings("RBNOT").
  vString s1{"RBNOT_S1", ""};
  vString s2{"RBNOT_S2", ""};
  vString s3{"RBNOT_S3", ""};
  static constexpr int kNoticeFontW = 32;
  static constexpr f32 kNoticeTextW = 800.0f;
  vFloat noticeFs{"RBNOT_FS", kNoticeFontW};
  vFloat noticeLn{"RBNOT_LN", 2.0};
  vPos noticePs{"RBNOT_PS", -1, 300, 870, 150, -100, true};
  vColor noticeWcl{"RBNOT_WCL", 0, 0, 0, 192};
  vColor noticeEcl{"RBNOT_ECL", 192, 192, 192, 255};
  vColor noticeFcl{"RBNOT_FCL", 240, 240, 240, 255};

  void Emit(CsvBuilder &b);
};

// The engine's NormMesWinTask, the same window as SelMesWinTask with no
// answers and no input, so the owner decides when it goes away.
class NormMesWinTask : public Task {
public:
  NormMesWinTask() = default;

  // The engine copies the strings in at create, so changed text is a new
  // window. Text it already shows costs nothing.
  bool Show(const Task &parent, std::string_view line1,
            std::string_view line2 = {}, std::string_view line3 = {});

  void Kill();

  // Releases the handle without touching engine memory. When the popup's
  // parent task dies, the engine frees the child too, and a later Kill() would
  // write DEAD flags into a freed, possibly reused, engine heap block.
  void Reset();

private:
  std::string shown1_, shown2_, shown3_;
};

} // namespace bd::engine
