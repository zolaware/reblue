/**
 * @file    engine/d2anime/anime_var_step.h
 * @brief   Layout variables that code, not the timeline, moves once per tick.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <vector>

#include <rex/types.h>

namespace bd::engine {

// Notes that this tick moves one float of a layout variable, to blend it while
// the layout draws. Leave a jump out, and it shows at once. anime is the
// AnimeData the variable is drawn with, var its AnimeVar_t. component picks the
// float of an element or color variable, and is 0 for a float variable. Game
// thread.
void RecordVarStep(u32 anime, u32 var, u32 component, f32 before, f32 after);

// Shows the blended variables of one AnimeData for the length of its draw.
class VarStepScope {
public:
  explicit VarStepScope(u32 anime);
  ~VarStepScope();
  VarStepScope(const VarStepScope &) = delete;
  VarStepScope &operator=(const VarStepScope &) = delete;

private:
  struct Loan {
    u32 var;
    u32 component;
    f32 held;
    f32 lent;
  };
  std::vector<Loan> loans_;
};

} // namespace bd::engine
