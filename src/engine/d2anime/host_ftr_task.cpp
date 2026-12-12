/**
 * @file    engine/d2anime/host_ftr_task.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause - see LICENSE
 */
#include "engine/d2anime/host_ftr_task.h"

#include "engine/glyph_set.h"

namespace bd::engine {

void HostFtrTask::DeclareVars(CsvBuilder &b) const {
  for (const Prompt &p : prompts_)
    b.var(vString{p.label, ""});
}

void HostFtrTask::Build(CsvBuilder &b) const {
  b.comment("footer cap rects, written by HostFtrTask");
  for (const Prompt &p : prompts_) {
    b.pos(vPos{p.glyph.posVar, 0, 0, 0, 0});
    Glyphs::DeclareChordCap(b, p.glyph.posVar);
  }

  b.blank().comment("footer button icons").comment(kColsTex);
  for (const Prompt &p : prompts_)
    Glyphs::EmitChordCap(b,
                         AnimeTexAbs{.frameStart = "start",
                                     .x = p.iconX,
                                     .y = band_.iconY,
                                     .w = band_.iconSize,
                                     .h = band_.iconSize,
                                     .priority = 0,
                                     .alpha = 255,
                                     .uv = {},
                                     .file = kHelpSheetTex,
                                     .helpUv = &p.glyph.uv},
                         p.glyph.posVar);

  b.blank().comment("footer labels").comment(kColsMessage);
  for (const Prompt &p : prompts_)
    b.message(AnimeMessageAbs{.frameStart = "start",
                              .x = p.labelX,
                              .y = band_.labelY,
                              .fontW = band_.fontW,
                              .fontH = band_.fontH,
                              .contentVar = p.label,
                              .ruby = true});
}

void HostFtrTask::Update(D2AnimeTask layout) {
  const u32 generation = Glyphs::Get().Generation();
  if (generation == generation_)
    return;
  generation_ = generation;
  for (const Prompt &p : prompts_)
    Glyphs::Get().PushChordCap(layout, p.glyph.posVar, p.glyph.uv,
                               p.glyph.action);
}

void HostFtrTask::SetLabel(AnimeData bag, size_t prompt,
                           std::u16string_view text) const {
  if (prompt < prompts_.size())
    bag.SetTextU16(prompts_[prompt].label, text);
}

void HostFtrTask::SetLabel(AnimeData bag, size_t prompt,
                           std::string_view utf8) const {
  if (prompt < prompts_.size())
    bag.SetText(prompts_[prompt].label, utf8);
}

} // namespace bd::engine
