/**
 * @file    engine/d2anime/host_ftr_task.h
 * @brief   The prompt band along the bottom of a host screen.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause - see LICENSE
 */
#pragma once

#include <cstddef>
#include <initializer_list>
#include <string_view>
#include <vector>

#include <rex/types.h>

#include "engine/d2anime/anime_data.h"
#include "engine/d2anime/anime_layout.h"
#include "engine/d2anime/d2anime_task.h"

namespace bd::engine {

// The host counterpart of Camp::FtrTask, which bdCampMainTaskConstruct and
// bdShopTaskConstruct load over d2anime\L_ftr.csv. It draws a button cap and a
// label per prompt into the layout of the screen that holds it. The caps live
// in the layout's own element vars, rewritten whenever the glyph set changes.
class HostFtrTask {
public:
  struct Prompt {
    PromptGlyph glyph;
    const char *label; // the string var the label draws
    int iconX, labelX;
    // The float var that shows the prompt, or null for "start".
    const char *visVar = nullptr;
    // A float var the host sets to move the prompt that far right of iconX and
    // labelX, or null for a fixed place.
    const char *xVar = nullptr;
  };

  struct Band {
    int iconY, iconSize;
    int labelY, fontW, fontH;
    // Labels placed as the stock footer places its own (MsgOrg::ruby).
    bool ruby = true;
  };

  HostFtrTask(std::initializer_list<Prompt> prompts, const Band &band)
      : prompts_(prompts), band_(band) {}

  const std::vector<Prompt> &Prompts() const { return prompts_; }

  // The label var rows, for the layout's variable block.
  void DeclareVars(CsvBuilder &b) const;

  // The cap rects, the caps and the labels.
  void Build(CsvBuilder &b) const;

  // Rewrites the caps in layout when the glyph set changed since the last
  // call.
  void Update(D2AnimeTask layout);

  // The next Update rewrites the caps whatever the glyph set.
  void Invalidate() { generation_ = kNoGeneration; }

  // Points a prompt's cap at another action. A change resets the footer, so
  // the next Update rewrites the caps.
  void SetAction(size_t prompt, Action action);

  void Reset() { generation_ = 0; }

  void SetLabel(AnimeData bag, size_t prompt, std::u16string_view text) const;
  void SetLabel(AnimeData bag, size_t prompt, std::string_view utf8) const;

private:
  static constexpr u32 kNoGeneration = 0xFFFFFFFFu;

  std::vector<Prompt> prompts_;
  Band band_;
  u32 generation_ = 0;
};

} // namespace bd::engine
