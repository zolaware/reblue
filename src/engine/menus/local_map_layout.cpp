/**
 * @file    engine/menus/local_map_layout.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "engine/menus/local_map_layout.h"

#include <iterator>

#include "engine/d2anime/d2anime.h"
#include "engine/input/glyph_set.h"

namespace bd::engine {

namespace {

// The area view's geometry and style, each group under its source.
struct LocalMapDefaults {
  // Disc, d2anime\wrmap\L_wrmap_ftr.csv over its pos y 606: caps at pos.y+16
  // in 64x64, labels in 27x30 51 right of the RB cap (669 to 720), and the
  // LB and RB caps at 629 and 669, which the area map takes over once it
  // hides them.
  int iconY = 622, iconSize = 64, fontW = 27, fontH = 30;
  int labelGap = 51;
  int zoomIconX = 629, zoomIconX2 = 669;

  // Disc, d2anime\wrmap\L_wrmap_hdr.csv: the underline at pos.y+95, 2 tall
  // at pri 4 and alpha-127. Hiding the stock header takes it with it, so the
  // area view draws the same line itself.
  int headerLineY = 95, headerLineH = 2, headerLinePri = 4;
  const char *headerLineAlpha = "128";

  // Disc, d2anime\wrmap\L_wrmap.csv at posx -160 and alpha 255: the legend
  // labels in 14x18 at 128, the compass at posx+1090,490 in 128x128 at
  // alpha-127, and the graph paper at DispPos.pri+1 and alpha-204.
  int legendLabelFontW = 14, legendLabelFontH = 18, legendLabelAlpha = 128;
  int compassRoseX = 930, compassRoseY = 490;
  int compassRoseSize = 128, compassRoseAlpha = 128;
  int overlayPri = 11, overlayAlpha = 51;
  // The grid at posx+413, the top ticks at posx+453 and the side ticks at
  // posx+418.
  int gridX = 253, gridStartY = 97, gridStepY = 40, gridCount = 13;
  int gridW = 896, gridH = 64;
  int hTickStartX = 293, hTickY = 95, hTickStepX = 40, hTickCount = 19;
  int hTickW = 64, hTickH = 32;
  int vTickX = 258, vTickStartY = 135, vTickStepY = 40, vTickCount = 12;
  int vTickW = 32, vTickH = 64;
  // Disc, d2anime\uv.csv WrpHoganUv, WrpMemoriYokoUv and WrpMemoriTateUv.
  UVRect uvHogan = {0.0f, 0.0f, 0.875f, 0.5f};
  UVRect uvMemoriYoko = {0.0f, 0.75f, 0.0625f, 1.0f};
  UVRect uvMemoriTate = {0.96875f, 0.0f, 1.0f, 0.5f};

  // reblue's own: the footer slots the stock prompts leave free, and the
  // label line.
  int openIconX = 860, backIconX = 400, floorIconX = 900;
  int labelY = 639;
  // The header title's bottom edge sits at 93, two above its underline. Two
  // lines take the same anchor: the count line's bottom at 93, the title's
  // ten above it. The longest name the game ships is 36 characters ("Nene's
  // Fortress - 4F Machine Chamber"), so fontW 26 puts its right edge near x
  // 1120.
  int titleY = 27, titleFontW = 26, titleFontH = 30;
  int countY = 67, countFontW = 22, countFontH = 26;
  int legendLabelYOffset = 9;
};
constexpr LocalMapDefaults kMap{};

constexpr HostFtrTask::Band kBand = {.iconY = kMap.iconY,
                                     .iconSize = kMap.iconSize,
                                     .labelY = kMap.labelY,
                                     .fontW = kMap.fontW,
                                     .fontH = kMap.fontH};

// This layout lives a whole field scene, past any rebind or device switch, so
// its caps sit in its own vars rather than a uv. snapshot. The zoom pair shares
// the label after its second cap.
constexpr HostFtrTask::Prompt kPrompts[] = {
    {{BD_UV_VAR("OpenUv"), Action::AreaMap},
     "OpenLabel",
     kMap.openIconX,
     kMap.openIconX + kMap.labelGap},
    {{BD_UV_VAR("BackUv"), Action::AreaMap},
     "BackLabel",
     kMap.backIconX,
     kMap.backIconX + kMap.labelGap},
    {{BD_UV_VAR("ZoomOutUv"), Action::ZoomOut}, nullptr, kMap.zoomIconX, 0},
    {{BD_UV_VAR("ZoomInUv"), Action::ZoomIn},
     "ZoomLabel",
     kMap.zoomIconX2,
     kMap.zoomIconX2 + kMap.labelGap},
    {{BD_UV_VAR("FloorUv"), Action::Count},
     "FloorLabel",
     kMap.floorIconX,
     kMap.floorIconX + kMap.labelGap},
};
static_assert(std::size(kPrompts) == kPromptFloor + 1);

constexpr const char *kCompassTex = ":d2anime\\res\\wrp_direct";
constexpr const char *kBackdropTex = ":d2anime\\res\\wrp_sozai";

void Icon(CsvBuilder &b, const char *flag, size_t prompt) {
  const HostFtrTask::Prompt &p = kPrompts[prompt];
  Glyphs::EmitChordCap(b,
                       TexOrg{.frameStart = flag,
                              .x = p.iconX,
                              .y = kBand.iconY,
                              .w = kBand.iconSize,
                              .h = kBand.iconSize,
                              .priority = 0,
                              .file = kHelpSheetTex,
                              .helpUv = &p.glyph.uv},
                       p.glyph.posVar);
}

void LegendRow(CsvBuilder &b, int row) {
  // No .font, so the row keeps the engine's own shadowed one.
  b.message(MsgOrg{.frameStart = kPromptLegendFlg[row],
                   .x = kLegendLabelX,
                   .y = LegendRowY(row) + kMap.legendLabelYOffset,
                   .fontW = kMap.legendLabelFontW,
                   .fontH = kMap.legendLabelFontH,
                   .priority = 0,
                   .alpha = kMap.legendLabelAlpha,
                   .r = 255,
                   .g = 255,
                   .b = 255,
                   .contentVar = kPromptLegendLabel[row]});
}

void Label(CsvBuilder &b, const char *flag, size_t prompt) {
  const HostFtrTask::Prompt &p = kPrompts[prompt];
  b.message(MsgOrg{.frameStart = flag,
                   .x = p.labelX,
                   .y = kBand.labelY,
                   .fontW = kBand.fontW,
                   .fontH = kBand.fontH,
                   .priority = 0,
                   .contentVar = p.label,
                   .posType = "left",
                   .font = "meiryo"});
}

void BuildGridAndTicks(CsvBuilder &b) {
  for (int i = 0; i < kMap.gridCount; ++i) {
    b.tex(TexOrg{.frameStart = kPromptAreaFlg,
                 .x = kMap.gridX,
                 .y = kMap.gridStartY + i * kMap.gridStepY,
                 .w = kMap.gridW,
                 .h = kMap.gridH,
                 .priority = kMap.overlayPri,
                 .alpha = kMap.overlayAlpha,
                 .uv = kMap.uvHogan,
                 .file = kBackdropTex});
  }
  b.blank();

  for (int i = 0; i < kMap.hTickCount; ++i) {
    b.tex(TexOrg{.frameStart = kPromptAreaFlg,
                 .x = kMap.hTickStartX + i * kMap.hTickStepX,
                 .y = kMap.hTickY,
                 .w = kMap.hTickW,
                 .h = kMap.hTickH,
                 .priority = kMap.overlayPri,
                 .alpha = kMap.overlayAlpha,
                 .uv = kMap.uvMemoriYoko,
                 .file = kBackdropTex});
  }
  b.blank();

  for (int i = 0; i < kMap.vTickCount; ++i) {
    b.tex(TexOrg{.frameStart = kPromptAreaFlg,
                 .x = kMap.vTickX,
                 .y = kMap.vTickStartY + i * kMap.vTickStepY,
                 .w = kMap.vTickW,
                 .h = kMap.vTickH,
                 .priority = kMap.overlayPri,
                 .alpha = kMap.overlayAlpha,
                 .uv = kMap.uvMemoriTate,
                 .file = kBackdropTex});
  }
  b.blank();
}

} // namespace

LocalMapLayout::LocalMapLayout()
    : footer({kPrompts[0], kPrompts[1], kPrompts[2], kPrompts[3], kPrompts[4]},
             kBand) {}

LocalMapLayout &LocalMapLayout::Get() {
  static LocalMapLayout s;
  return s;
}

void LocalMapLayout::build(CsvBuilder &b) {
  b.comment("re:Blue - area map prompts and marker legend over the world map "
            "screen.");
  // Both start hidden: the layout loads with the field scene, well before the
  // map screen has anything to say.
  b.var(vFloat{kPromptOpenFlg, -1.0});
  b.var(vFloat{kPromptAreaFlg, -1.0});
  b.var(vString{kPrompts[kPromptOpen].label, "Area Map"});
  b.var(vString{kPrompts[kPromptBack].label, "World Map"});
  b.var(vString{kPrompts[kPromptZoomIn].label, "Zoom"});
  b.var(vFloat{kPromptFloorFlg, -1.0});
  b.var(vString{kPrompts[kPromptFloor].label, "Floor"});
  b.var(vString{kPromptTitleLabel, "Area Map"});
  b.var(vString{kPromptCountLabel, ""});
  for (int row = 0; row < kLegendRows; ++row) {
    b.var(vFloat{kPromptLegendFlg[row], -1.0});
    b.var(vString{kPromptLegendLabel[row], ""});
  }
  // The cap rects, which footer.Update writes before the layout ever shows.
  for (const HostFtrTask::Prompt &p : footer.Prompts()) {
    b.pos(vPos{p.glyph.posVar, 0, 0, 0, 0});
    Glyphs::DeclareChordCap(b, p.glyph.posVar);
  }
  b.blank();

  Icon(b, kPromptOpenFlg, kPromptOpen);
  Label(b, kPromptOpenFlg, kPromptOpen);
  b.blank();

  BuildGridAndTicks(b);

  b.tex(TexOrg{.frameStart = kPromptAreaFlg,
               .x = kMap.compassRoseX,
               .y = kMap.compassRoseY,
               .w = kMap.compassRoseSize,
               .h = kMap.compassRoseSize,
               .priority = 0,
               .alpha = kMap.compassRoseAlpha,
               .file = kCompassTex});
  b.blank();

  Icon(b, kPromptAreaFlg, kPromptBack);
  Label(b, kPromptAreaFlg, kPromptBack);
  Icon(b, kPromptAreaFlg, kPromptZoomOut);
  Icon(b, kPromptAreaFlg, kPromptZoomIn);
  Label(b, kPromptAreaFlg, kPromptZoomIn);
  Icon(b, kPromptFloorFlg, kPromptFloor);
  Label(b, kPromptFloorFlg, kPromptFloor);
  b.blank();

  for (int row = 0; row < kLegendRows; ++row)
    LegendRow(b, row);
  b.blank();

  // Stands in for the stock header title, which the area map hides.
  b.frame(FrameOrg{.frameStart = kPromptAreaFlg,
                   .y = kMap.headerLineY,
                   .h = kMap.headerLineH,
                   .priority = kMap.headerLinePri,
                   .alphaRef = kMap.headerLineAlpha});
  b.message(MsgOrg{.frameStart = kPromptAreaFlg,
                   .x = AnimeLayout::kCampTitleX,
                   .y = kMap.titleY,
                   .fontW = kMap.titleFontW,
                   .fontH = kMap.titleFontH,
                   .priority = 0,
                   .contentVar = kPromptTitleLabel});
  b.message(MsgOrg{.frameStart = kPromptAreaFlg,
                   .x = AnimeLayout::kCampTitleX,
                   .y = kMap.countY,
                   .fontW = kMap.countFontW,
                   .fontH = kMap.countFontH,
                   .priority = 0,
                   .contentVar = kPromptCountLabel,
                   .font = "meiryo"});
}

} // namespace bd::engine
