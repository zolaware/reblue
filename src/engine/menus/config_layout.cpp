/**
 * @file    engine/menus/config_layout.cpp
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */
#include "engine/menus/config_layout.h"

#include <algorithm>
#include <format>
#include <string>

#include "core/build_info.h"
#include "engine/glyph_set.h"
#include "gpu/gpu.h"

namespace bd::engine {

namespace {

// Bottom right, below the camp footer's prompt icons (which end at y=684) and
// right of the Config page's last footer label (which ends near x=1100).
// Smaller and dimmer than the Config row descriptions (DescLine), in their
// gray.
constexpr int kFootnoteFontW = 14, kFootnoteFontH = 18;
constexpr int kFootnoteRightX = kScreenW - VersionFootnote::kMargin;
constexpr int kFootnoteY = kScreenH - VersionFootnote::kMargin - kFootnoteFontH;
constexpr int kFootnotePri = 0;
constexpr int kFootnoteGray = 190;
constexpr int kFootnoteAlpha = 150;

constexpr const char *kFootnoteMount = "ui:version-footnote";
constexpr const char *kFootnoteDir = "d2anime\\reblue\\";
constexpr const char *kFootnoteCsv = "l_verfoot.csv";

// Header line above each of the three columns.
constexpr int kHeaderY = 110, kHeaderFontW = 18, kHeaderFontH = 22;
constexpr int kHeaderPri = 4;

constexpr int kSectionFontW = 19, kSectionFontH = 25;

constexpr int kBindPanelPri = 4;

static_assert(kScreenW == int(gpu::kDesignCanvasWidth) &&
              kScreenH == int(gpu::kDesignCanvasHeight));

constexpr int kBindTabPri = 3;
constexpr int kBindTabFontW = 14, kBindTabFontH = 18;

// Longest list a settings page may carry before its rows run past the
// row description line.
constexpr size_t kMaxSettingsRows = 12;

constexpr ColorFields kLabelColor = BD_VAR_COLOR("LabelColor");
constexpr ColorFields kLblCol = BD_VAR_COLOR("LblCol");

// One line of a detail panel's metadata block, and the thin rule closing it.
AnimeMessage PanelLine(int y, const char *var) {
  return {.frameStart = "start",
          .posRef = "pos",
          .offsetX = 10,
          .offsetY = y,
          .fontW = kPanelTextFontW,
          .fontH = 20,
          .alphaRef = kLabelColor.a,
          .colorR = kLabelColor.r,
          .colorG = kLabelColor.g,
          .colorB = kLabelColor.b,
          .contentVar = var};
}

void PanelDivider(CsvBuilder &b, int y) {
  b.blank().comment("divider").comment(kColsFrame).frame(
      AnimeFrameRel{.frameStart = "start",
                    .posRef = "pos",
                    .offsetX = 10,
                    .offsetY = y,
                    .w = kPanelTextW,
                    .h = 1,
                    .priority = 3,
                    .alphaRef = "alpha-127"});
}

static_assert(static_cast<int>(std::size(kKeybindSlotVars)) ==
              KeybindItemTemplate::kChipCount);

constexpr int kKeybindBoxH = kKeybindRowH - 2;
constexpr int kChipY = 1, kChipH = kKeybindRowH - 4;
constexpr int kChipFontW = 13, kChipFontH = 17;

constexpr int kKeyCapW = 16;
constexpr int kKeyCapH = 17;
constexpr int kKeyCapY = 3;
constexpr int kKeyModCapW = 24;
constexpr int kKeyPairGap = 2;

constexpr int kPadCapW = 19;
constexpr int kPadCapH = 20;

} // namespace

SectionTemplate::SectionTemplate()
    : RowTemplate(kRowTemplateX, kRowTemplateY, 150, kSectionRowH) {
  name.set("Section");
  wndType.set(kWndBtnOff);
}

// Always drawn, unlike the content rows which fade with their list.
AnimeWindow SectionTemplate::rowWindow() const {
  AnimeWindow w = RowTemplate::rowWindow();
  w.frameStart = "1";
  return w;
}

AnimeMessage SectionTemplate::rowLabel() const {
  AnimeMessage m = RowTemplate::rowLabel();
  m.offsetX = 75;
  m.priority = 1;
  m.font = "meiryo";
  m.posType = "center";
  return m;
}

ListItemTemplate::ListItemTemplate(const char *defaultName, int rowWidth,
                                   int checkX)
    : ToggleRowTemplate(kRowTemplateX, kRowTemplateY, rowWidth, kConfigRowH),
      checkX_(checkX) {
  name.set(defaultName);
  wndType.set(kWndBtnOff);
  chkOn.set(1.0);
}

// The two states of the checkbox: the same cell size out of mark_config, one
// lit and one dimmed.
void ListItemTemplate::buildValue(CsvBuilder &b) {
  constexpr UVRect kMarkUv[] = {{0.5f, 0.25f, 1.0f, 0.5f},
                                {0.0f, 0.25f, 0.5f, 0.5f}};
  static_assert(std::size(kMarkUv) == std::size(kCheckStates));

  b.comment(kColsTex);
  for (size_t i = 0; i < std::size(kCheckStates); ++i)
    b.tex(AnimeTex{.frameStart = kCheckStates[i].gate,
                   .posRef = "pos",
                   .offsetX = checkX_,
                   .offsetY = 8,
                   .w = 28,
                   .h = 28,
                   .priority = 2,
                   .uv = kMarkUv[i],
                   .file = kMarkConfigTex,
                   .tag = kCheckStates[i].tag});
}

void DetailPaneTemplate::EmitPane(CsvBuilder &b) {
  b.vars(labelColor).blank().comment(kColsPos).pos(pos_).blank();
}

void DlcDetailTemplate::build(CsvBuilder &b) {
  b.comment("variable definitions").vars(start, alpha).blank();
  for (const auto &line : descLines)
    b.var(line);
  b.blank();
  EmitPane(b);
  b.comment("metadata").comment(kColsMessage);
  for (int i = 0; i < kDescLines; ++i)
    b.message(PanelLine(10 + 20 * i, descLines[i].name()));
  PanelDivider(b, 75);
}

AnimeMessage NodataTemplate::rowLabel() const {
  AnimeMessage m = RowTemplate::rowLabel();
  m.offsetX = 100;
  m.fontW = 24;
  m.fontH = 30;
  m.offsetY = CenterY(m.fontH);
  m.colorR = m.colorG = m.colorB = "150";
  return m;
}

void DetailTemplate::build(CsvBuilder &b) {
  const StringV *const fields[] = {&author, &version, &created};

  b.comment("variable definitions")
      .vars(start, alpha, hasPreview, previewFile)
      .blank()
      .vars(author, version, created)
      .blank();
  for (const auto &line : descLines)
    b.var(line);
  b.blank();
  EmitPane(b);
  b.comment("preview image")
      .comment(kColsTex)
      .tex(AnimeTex{.frameStart = hasPreview.name(),
                    .posRef = "pos",
                    .offsetX = 10,
                    .offsetY = 10,
                    .w = 380,
                    .h = 200,
                    .priority = 2,
                    .uv = {0.0f, 0.0f, 1.0f, 1.0f},
                    .file = previewFile.name()})
      .blank()
      .comment("metadata")
      .comment(kColsMessage);
  for (size_t i = 0; i < std::size(fields); ++i)
    b.message(PanelLine(10 + 25 * static_cast<int>(i), fields[i]->name()));
  PanelDivider(b, 85);
  b.blank().comment("description").comment(kColsMessage);
  for (int i = 0; i < kDescLines; ++i)
    b.message(PanelLine(95 + 22 * i, descLines[i].name()));
}

void SettingItemTemplate::declareVars(CsvBuilder &b) {
    b.vars(FloatV{"RowW", 700.0}, FloatV{"Dim", 255.0},
        ColorV{"LblCol", 255, 255, 255, 255}, FloatV{"RowVis", 1.0},
        FloatV{"HdrVis", -1.0}, StringV{"Hdr", ""},
        FloatV{"LblFW", kLabelFontW});
    for (const auto &opt : kSettingOptVars)
        b.vars(FloatV{opt.vis, -1.0}, StringV{opt.name, ""},
            StringV{opt.wnd, kWndBtnOff}, FloatV{opt.dim, 255.0},
            FloatV{opt.fontW, kValueFontW});
    b.vars(FloatV{"SldVis", -1.0}, FloatV{"SldFill", 0.0},
        FloatV{"SldRate", 0.0}, FloatV{ "SldThumbTravel", 0.0 }, StringV{"SldVal", ""},
        FloatV{"SldValFW", kValueFontW});
}

// The highlight stops at the row's last value element rather than running the
// full cell width, which RefreshSettingsVisuals drives through RowW. A section
// title carries no highlight at all, which RowVis takes away: the engine owns
// WndType and would light the cell the cursor passed over.
AnimeWindow SettingItemTemplate::rowWindow() const {
  AnimeWindow w = RowTemplate::rowWindow();
  w.frameStart = "RowVis";
  w.relWExpr = "RowW";
  return w;
}

AnimeMessage SettingItemTemplate::rowLabel() const {
  AnimeMessage m = RowTemplate::rowLabel();
  m.frameStart = "RowVis";
  m.offsetX = kLabelX;
  m.fontW = kLabelFontW;
  m.fontWExpr = "LblFW";
  m.fontH = 24;
  m.offsetY = CenterY(m.fontH);
  m.priority = 1;
  m.alphaRef = "Dim";
  m.colorR = kLblCol.r;
  m.colorG = kLblCol.g;
  m.colorB = kLblCol.b;
  return m;
}

void SettingItemTemplate::buildValue(CsvBuilder &b) {
  b.comment("camp-style divider line under the row")
      .frame(AnimeFrameRel{.frameStart = "RowVis",
                           .posRef = "pos",
                           .offsetX = 4,
                           .offsetY = kSettingRowH - 1,
                           .w = kRowContentW,
                           .h = 1,
                           .priority = 4,
                           .alphaRef = "alpha-191"})
      .blank();

  b.comment("section title, in place of the row on a header slot")
      .message(AnimeMessage{.frameStart = "HdrVis",
                            .posRef = "pos",
                            .offsetX = 6,
                            .offsetY = kSettingRowH - kSectionFontH - 2,
                            .fontW = kSectionFontW,
                            .fontH = kSectionFontH,
                            .priority = 1,
                            .alphaRef = "alpha",
                            .colorR = "255",
                            .colorG = "255",
                            .colorB = "255",
                            .contentVar = "Hdr"})
      .frame(AnimeFrameRel{.frameStart = "HdrVis",
                           .posRef = "pos",
                           .offsetX = 4,
                           .offsetY = kSettingRowH - 1,
                           .w = kRowContentW,
                           .h = 2,
                           .priority = 4,
                           .alphaRef = "alpha-127"})
      .blank();

  b.comment("value buttons (discrete settings / action rows)");
  for (int k = 0; k < kMaxOpts; ++k) {
    const auto &opt = kSettingOptVars[k];
    const int bx = kBtnX0 + k * kBtnStride;
    b.window(AnimeWindow{.frameStart = opt.vis,
                         .posRef = "pos",
                         .wndTypeVar = opt.wnd,
                         .alpha = 128,
                         .offsetX = bx,
                         .offsetY = kBtnY,
                         .relW = kBtnW,
                         .relH = kBtnH});
    b.message(AnimeMessage{.frameStart = opt.vis,
                           .posRef = "pos",
                           .offsetX = bx + kBtnW / 2,
                           .offsetY = 5,
                           .fontW = kValueFontW,
                           .fontH = 22,
                           .priority = 1,
                           .alphaRef = opt.dim,
                           .colorR = "255",
                           .colorG = "255",
                           .colorB = "255",
                           .contentVar = opt.name,
                           .font = "meiryo",
                           .posType = "center",
                           .fontWExpr = opt.fontW});
  }
  b.blank();

  b.comment("slider: background window + camp bar track + rate-scaled fill + thumb + value text")
      .window(AnimeWindow{.frameStart = "SldVis",
                          .posRef = "pos",
                          .wndTypeLiteral = kWndBtnOn,
                          .alpha = 128,
                          .offsetX = kSldX,
                          .offsetY = kSldY,
                          .relW = kSldW,
                          .relH = kSldH })
      .tex(AnimeTex{.frameStart = "SldVis",
                    .posRef = "pos",
                    .offsetX = kTrackX,
                    .offsetY = kSldY,
                    .w = kTrackW,
                    .h = kSldH,
                    .priority = 2,
                    .alpha = 255,
                    .uv = {0, 0, 0, 0},
                    .file = kBarConfig01Tex })
      .tex(AnimeTex{.frameStart = "SldVis",
                    .posRef = "pos",
                    .offsetX = kTrackX + 2,
                    .offsetY = kSldY,
                    .h = kSldH,
                    .priority = 1,
                    .alpha = 255,
                    .uv = {0, 0, 0, 0},
                    .file = kBarConfig02Tex,
                    .wExpr = "SldFill",
                    .u1Expr = "SldRate" })
      .tex(AnimeTexAbs{.frameStart = "SldVis",
                       .x = 0,
                       .y = 0,
                       .w = 32,
                       .h = 32,
                       .priority = 0,
                       .alpha = 255,
                       .uv = {0, 0, 0, 0},
                       .file = kSlideConfigTex,
                       .xExpr = "SldThumbTravel+708",
                       .yExpr = "pos.y+6" })
      .message(AnimeMessage{.frameStart = "SldVis",
                            .posRef = "pos",
                            .offsetX = kSldValX,
                            .offsetY = 6,
                            .fontW = kValueFontW,
                            .fontH = 22,
                            .priority = 1,
                            .alphaRef = "Dim",
                            .colorR = "255",
                            .colorG = "255",
                            .colorB = "255",
                            .contentVar = "SldVal",
                            .fontWExpr = "SldValFW" });
}

int SettingItemTemplate::RowWidth(bool slider, int optCount) {
  if (slider)
    return kRowContentW;
  optCount = std::max(optCount, 1);
  const int w = kBtnX0 + (optCount - 1) * kBtnStride + kBtnW + 18;
  return std::min(w, kRowContentW + 6);
}

int SettingItemTemplate::ButtonAt(f32 x, int optCount) {
  for (int k = 0; k < std::min(optCount, kMaxOpts); ++k) {
    const f32 bx = static_cast<f32>(kBtnX0 + k * kBtnStride);
    if (x >= bx && x <= bx + static_cast<f32>(kBtnW))
      return k;
  }
  return -1;
}

bool SettingItemTemplate::SliderFractionAt(f32 x, bool dragging,
                                           double& fraction) {
    const f32 trackStart = static_cast<f32>(kTrackX + 2);
    const f32 trackEnd = trackStart + static_cast<f32>(kSliderWidth);
    if (!dragging && (x < trackStart || x > trackEnd))
        return false;
    const double f =
        (static_cast<double>(x) - trackStart) / static_cast<double>(kSliderWidth);
    fraction = std::clamp(f, 0.0, 1.0);
    return true;
}

int KeybindItemTemplate::ChipAt(f32 x) {
  for (int k = 0; k < kChipCount; ++k) {
    const f32 bx = static_cast<f32>(ChipX(k));
    if (x >= bx && x <= bx + static_cast<f32>(kChipW))
      return k;
  }
  return -1;
}

void KeybindItemTemplate::declareVars(CsvBuilder &b) {
  b.vars(FloatV{"Dim", 255.0}, FloatV{"RowVis", 1.0}, FloatV{"HdrVis", -1.0},
         StringV{"Hdr", ""}, StringV{"HdrKeys", ""}, StringV{"HdrPad", ""});
  for (const KeybindSlotVars &slot : kKeybindSlotVars) {
    b.vars(StringV{slot.textVar, ""}, StringV{slot.wndVar, slot.wndDefault},
           ColorV{slot.colorVar, 255, 255, 255});
    b.vars(FloatV{slot.capVar, -1.0}, FloatV{slot.pairVar, -1.0});
    b.pos(AnimePos{slot.uvVar, 0, 0, 0, 0});
    b.pos(AnimePos{slot.modUvVar, 0, 0, 0, 0});
  }
  b.vars(FloatV{kKeybindPadCapVar, -1.0});
  b.pos(AnimePos{kKeybindPadUv.posVar, 0, 0, 0, 0});
}

AnimeWindow KeybindItemTemplate::rowWindow() const {
  AnimeWindow w = RowTemplate::rowWindow();
  w.frameStart = "RowVis";
  w.relW = RowWidth();
  w.relH = kKeybindBoxH;
  return w;
}

AnimeMessage KeybindItemTemplate::rowLabel() const {
  AnimeMessage m = RowTemplate::rowLabel();
  m.frameStart = "RowVis";
  m.offsetX = 14;
  m.fontW = 15;
  m.fontH = 20;
  m.offsetY = CenterY(m.fontH) - 1;
  m.priority = 1;
  m.alphaRef = "Dim";
  return m;
}

void KeybindItemTemplate::buildValue(CsvBuilder &b) {
  const int keysCaptionX = (ChipX(0) + ChipX(kBindKeyChips - 1) + kChipW) / 2;
  const int padCaptionX = ChipX(kBindPadChip) + kChipW / 2;
  const auto caption = [](int x, const char *var) {
    return AnimeMessage{.frameStart = "HdrVis",
                        .posRef = "pos",
                        .offsetX = x,
                        .offsetY = 7,
                        .fontW = 12,
                        .fontH = 15,
                        .priority = 1,
                        .alphaRef = "alpha-55",
                        .colorR = "190",
                        .colorG = "190",
                        .colorB = "190",
                        .contentVar = var,
                        .font = "meiryo",
                        .posType = "center"};
  };
  b.comment("section title, in place of the row on a header cell")
      .message(AnimeMessage{.frameStart = "HdrVis",
                            .posRef = "pos",
                            .offsetX = 6,
                            .offsetY = kKeybindRowH - 22 - 2,
                            .fontW = 17,
                            .fontH = 22,
                            .priority = 1,
                            .alphaRef = "alpha",
                            .colorR = "255",
                            .colorG = "220",
                            .colorB = "0",
                            .contentVar = "Hdr"})
      .message(caption(keysCaptionX, "HdrKeys"))
      .message(caption(padCaptionX, "HdrPad"))
      .frame(AnimeFrameRel{.frameStart = "HdrVis",
                           .posRef = "pos",
                           .offsetX = 4,
                           .offsetY = kKeybindRowH - 2,
                           .w = RowWidth() - 4,
                           .h = 1,
                           .priority = 3,
                           .alphaRef = "alpha-127"})
      .blank();

  const int padCapX = ChipX(kBindPadChip) + (kChipW - kPadCapW) / 2;
  b.comment("controller glyph, in place of the text on the controller chip")
      .tex(AnimeTex{.frameStart = kKeybindPadCapVar,
                    .posRef = "pos",
                    .offsetX = padCapX,
                    .offsetY = kChipY + (kChipH - kPadCapH) / 2,
                    .w = kPadCapW,
                    .h = kPadCapH,
                    .priority = 1,
                    .file = kHelpSheetTex,
                    .u0Expr = kKeybindPadUv.uv.u0,
                    .v0Expr = kKeybindPadUv.uv.v0,
                    .u1Expr = kKeybindPadUv.uv.u1,
                    .v1Expr = kKeybindPadUv.uv.v1,
                    .alphaExpr = "Dim"})
      .blank();

  for (int k = 0; k < kChipCount; ++k) {
    const KeybindSlotVars &slot = kKeybindSlotVars[k];
    const int x = ChipX(k);
    // A bare cap centers alone, a modifier pair centers as a unit.
    const int capX = x + kChipW / 2 - kKeyCapW / 2;
    const int modX = x + (kChipW - kKeyModCapW - kKeyPairGap - kKeyCapW) / 2;
    const int pairKeyX = modX + kKeyModCapW + kKeyPairGap;
    b.comment(slot.comment)
        .window(AnimeWindow{.frameStart = "start",
                            .posRef = "pos",
                            .wndTypeVar = slot.wndVar,
                            .alpha = 128,
                            .offsetX = x,
                            .offsetY = kChipY,
                            .relW = kChipW,
                            .relH = kChipH})
        // The centered text carries only what a cap cannot: the capture
        .message(AnimeMessage{.frameStart = "start",
                              .posRef = "pos",
                              .offsetX = x + kChipW / 2,
                              .offsetY = kChipY + (kChipH - kChipFontH) / 2,
                              .fontW = kChipFontW,
                              .fontH = kChipFontH,
                              .priority = 1,
                              .alphaRef = "Dim",
                              .colorR = slot.colorFields.r,
                              .colorG = slot.colorFields.g,
                              .colorB = slot.colorFields.b,
                              .contentVar = slot.textVar,
                              .font = "meiryo",
                              .posType = "center"})
        .tex(AnimeTex{.frameStart = slot.capVar,
                      .posRef = "pos",
                      .offsetX = capX,
                      .offsetY = kKeyCapY,
                      .w = kKeyCapW,
                      .h = kKeyCapH,
                      .priority = 1,
                      .file = kHelpSheetTex,
                      .u0Expr = slot.uvFields.u0,
                      .v0Expr = slot.uvFields.v0,
                      .u1Expr = slot.uvFields.u1,
                      .v1Expr = slot.uvFields.v1,
                      .alphaExpr = "Dim"})
        .tex(AnimeTex{.frameStart = slot.pairVar,
                      .posRef = "pos",
                      .offsetX = modX,
                      .offsetY = kKeyCapY,
                      .w = kKeyModCapW,
                      .h = kKeyCapH,
                      .priority = 1,
                      .file = kHelpSheetTex,
                      .u0Expr = slot.modUvFields.u0,
                      .v0Expr = slot.modUvFields.v0,
                      .u1Expr = slot.modUvFields.u1,
                      .v1Expr = slot.modUvFields.v1,
                      .alphaExpr = "Dim"})
        .tex(AnimeTex{.frameStart = slot.pairVar,
                      .posRef = "pos",
                      .offsetX = pairKeyX,
                      .offsetY = kKeyCapY,
                      .w = kKeyCapW,
                      .h = kKeyCapH,
                      .priority = 1,
                      .file = kHelpSheetTex,
                      .u0Expr = slot.uvFields.u0,
                      .v0Expr = slot.uvFields.v0,
                      .u1Expr = slot.uvFields.u1,
                      .v1Expr = slot.uvFields.v1,
                      .alphaExpr = "Dim"});
  }
}

ConfigLayout::ConfigLayout() {
  for (int p = 0; p < kSettingsPageCount; ++p)
    settingsList[p] = PageList(kSettingsListNames[p], "l_modmgr_setting.csv");
}

int ConfigLayout::BindTabAt(f32 x, f32 y) {
  if (y < kKeybindTabY || y > kKeybindTabY + kKeybindTabH)
    return -1;
  for (int tab = 0; tab < kBindPageCount; ++tab) {
    const f32 tx = static_cast<f32>(KeybindTabX(tab));
    if (x >= tx && x <= tx + static_cast<f32>(kKeybindTabW))
      return tab;
  }
  return -1;
}

void ConfigLayout::SetSectionCount(int count) {
  sectionCount_ = std::clamp(count, 1, kSectionCount);
  sectionMenu.rows = sectionCount_;
  sectionMenu.defaultItem = sectionCount_;
  sectionMenu.h =
      sectionCount_ * kSectionRowH + (sectionCount_ - 1) * kSectionRowGap;
}

void ConfigLayout::SetListCount(AnimeMenuWidget &list, size_t count,
                                const char *tpl) {
  if (count == 0) {
    list.h = 65;
    list.rows = 1;
    list.defaultItem = 1;
    list.itemOnType = "NOFRAME03";
    list.itemOffType = "NOFRAME03";
    list.templateCSV = "l_modmgr_nodata.csv";
    return;
  }

  const int rows = static_cast<int>(std::min(count, kMaxVisibleRows));
  list.h = rows * kConfigRowH + kConfigListPad;
  list.rows = rows;
  list.defaultItem = 0;
  list.itemOnType = "FRAME01";
  list.itemOffType = kWndBtnOff;
  list.templateCSV = tpl;
}

void ConfigLayout::SetModCount(size_t count) {
  SetListCount(modList, count, "l_modmgr_info.csv");
}

void ConfigLayout::SetDLCCount(size_t count) {
  SetListCount(dlcList, count, "l_modmgr_dlcinfo.csv");
}

void ConfigLayout::SetLanguageCount(size_t count) {
  SetListCount(langList, count, "l_modmgr_langinfo.csv");
}

// The catalog is never empty (the title's XDBF ships 43), so unlike the mod and
// DLC lists there is no no-data branch. The rows are a settings page's, not a
// mod list's, so the list runs to the same depth a settings page does.
void ConfigLayout::SetAchievementCount(size_t count) {
  const int rows = static_cast<int>(std::min(count, kMaxSettingsRows));
  achvList.h = rows * achvList.itemH + kConfigListPad;
  achvList.rows = rows;
  achvList.defaultItem = 0;
}

void ConfigLayout::SetSettingsCounts(
    const size_t (&pageCounts)[kSettingsPageCount], int bindRows) {
  for (int p = 0; p < kSettingsPageCount; ++p) {
    const int n = static_cast<int>(std::min(pageCounts[p], kMaxSettingsRows));
    settingsList[p].h = n * kSettingRowH + kConfigListPad;
    settingsList[p].rows = n;
    // Entry data is added per row at discovery, so a page longer than the
    // window scrolls the way the mod list does.
    settingsList[p].defaultItem = 0;
  }

  const int rows = std::clamp(bindRows, 1, kKeybindMaxRows);
  bindList.h = rows * kKeybindRowH;
  bindList.rows = rows;
  bindList.defaultItem = rows * kBindGridCols;
}

void ConfigLayout::build(CsvBuilder &b) {
  // Column headers, one per pane. Names are pushed every frame by
  // PopulateNames rather than baked, which a CSV cannot do without routing the
  // text through the ASCII CSV path.
  const struct {
    int x;
    const char *var;
  } kHeaders[] = {{105, hdrSections.name()},
                  {kConfigListX, hdrMods.name()},
                  {815, hdrDetails.name()}};

  // The two rules bracketing the content area.
  constexpr int kRuleY[] = {kHeaderRuleY, kFooterRuleY};



  // One footer prompt: its icon cell in res\cmn_help_menue and the two vars
  // driving its visibility and label.
  const struct {
    const char *visVar, *labelVar;
    int iconX, labelX;
    const FooterCap &cap;
  } kFooter[] = {
      {ftrAVis.name(), ftrA.name(), 115, 160, kFooterGlyphs[0]},
      {ftrBVis.name(), ftrB.name(), 335, 381, kFooterGlyphs[1]},
      {ftrXVis.name(), ftrX.name(), 555, 601, kFooterGlyphs[2]},
      {ftrYVis.name(), ftrY.name(), 755, 801, kFooterGlyphs[3]},
      {ftrBackVis.name(), ftrBack.name(), 955, 1004, kFooterGlyphs[4]},
  };

  const auto rowDesc = [](int y, const char *var) {
    AnimeMessageAbs m = DescLine(kScreenW / 2, y, var);
    m.priority = 4;
    m.posType = "center";
    return m;
  };

  // Each content list, in the order the CSV declares them. The sidebar closes
  // the block it shares with no other list, hence the second gap.
  const struct {
    const char *comment;
    const AnimeMenuWidget *menu;
    int gap;
  } kLists[] = {
      {"section sidebar", &sectionMenu, 2},
      {"mod list", &modList, 1},
      {"achievement list", &achvList, 1},
      {"dlc list", &dlcList, 1},
      {"language list", &langList, 1},
  };

  b.panel(cfgIcon).blank();
  b.panel(detail).blank();
  b.panel(dlcDetail).blank();

  b.comment("variable definitions").vars(start, alpha);
  Declare(b, title, hdrSections, hdrMods, hdrDetails, ftrA, ftrB, ftrX, ftrY,
          ftrBack, ftrAVis, ftrBVis, ftrXVis, ftrYVis, ftrBackVis, restartVis,
          restartNote, rowDesc0, rowDesc1, rowDescC, kbHint, kbNotice,
          kbChromeVis);
  for (int tab = 0; tab < kBindPageCount; ++tab)
    Declare(b, kbTabLabel[tab], kbTabWnd[tab]);
  b.blank();

  if (standalone_)
    b.comment(kColsWindow)
        .window(AnimeWindow{.frameStart = "start",
                            .x = -100,
                            .y = -100,
                            .w = 2000,
                            .h = 2000,
                            .priority = 5,
                            .wndTypeVar = nullptr,
                            .wndTypeLiteral = kWndBtnOff,
                            .alpha = 255,
                            .r = 40,
                            .g = 0,
                            .b = 145})
        .blank();

  b.comment(kColsMessage);
  for (const auto &h : kHeaders)
    b.message(AnimeMessageAbs{.frameStart = "start",
                              .x = h.x,
                              .y = kHeaderY,
                              .fontW = kHeaderFontW,
                              .fontH = kHeaderFontH,
                              .priority = kHeaderPri,
                              .contentVar = h.var});

  b.blank().comment("binding screen column panels").comment(kColsFrame);
  for (int c = 0; c < kBindGridCols; ++c)
    b.frame(AnimeFrame{.frameStart = kbChromeVis.name(),
                       .x = kKeybindGridX + c * kKeybindColStride -
                            kKeybindPanelPad,
                       .y = kKeybindGridY - kKeybindPanelPad,
                       .w = kKeybindCellW + 2 * kKeybindPanelPad,
                       .h = bindList.rows * kKeybindRowH +
                            2 * kKeybindPanelPad,
                       .priority = kBindPanelPri,
                       .alphaRef = "alpha-200",
                       .r = 0,
                       .g = 0,
                       .b = 0,
                       .tag = "#panel"});

  b.blank().comment(kColsMessage);
  const auto keybindLine = [this](int y, const char *var) {
    return AnimeMessageAbs{.frameStart = kbChromeVis.name(),
                           .x = kKeybindHintX,
                           .y = y,
                           .fontW = kKeybindHintFontW,
                           .fontH = kKeybindHintFontH,
                           .alpha = 200,
                           .r = 190,
                           .g = 190,
                           .b = 190,
                           .contentVar = var,
                           .posType = "center"};
  };
  b.message(keybindLine(kKeybindNoticeY, kbNotice.name()));
  b.message(keybindLine(kKeybindCaptureY, kbHint.name()));

  constexpr int capY =
      kKeybindTabY + (kKeybindTabH - kKeybindTabCapSize) / 2;
  constexpr int capX[] = {
      KeybindTabX(0) - kKeybindTabCapGap - kKeybindTabCapSize,
      KeybindTabX(kBindPageCount - 1) + kKeybindTabW + kKeybindTabCapGap};
  static_assert(std::size(capX) == std::size(kTabGlyphs));

  b.blank().comment("binding page tabs").comment(kColsWindow);
  for (int tab = 0; tab < kBindPageCount; ++tab)
    b.window(AnimeWindow{.frameStart = kbChromeVis.name(),
                         .x = KeybindTabX(tab),
                         .y = kKeybindTabY,
                         .w = kKeybindTabW,
                         .h = kKeybindTabH,
                         .priority = kBindTabPri,
                         .wndTypeVar = kbTabWnd[tab].name(),
                         .alpha = 128});
  b.comment(kColsMessage);
  for (int tab = 0; tab < kBindPageCount; ++tab)
    b.message(AnimeMessageAbs{
        .frameStart = kbChromeVis.name(),
        .x = KeybindTabX(tab) + kKeybindTabW / 2,
        .y = kKeybindTabY + (kKeybindTabH - kBindTabFontH) / 2,
        .fontW = kBindTabFontW,
        .fontH = kBindTabFontH,
        .priority = 1,
        .contentVar = kbTabLabel[tab].name(),
        .posType = "center",
        .font = "meiryo"});
  b.comment("binding page tab cap rects, written by ConfigMenu");
  for (const PromptGlyph &g : kTabGlyphs) {
    b.pos(AnimePos{g.posVar, 0, 0, 0, 0});
    Glyphs::DeclareChordCap(b, g.posVar);
  }
  b.comment(kColsTex);
  for (size_t i = 0; i < std::size(kTabGlyphs); ++i)
    Glyphs::EmitChordCap(b,
                         AnimeTexAbs{.frameStart = kbChromeVis.name(),
                                     .x = capX[i],
                                     .y = capY,
                                     .w = kKeybindTabCapSize,
                                     .h = kKeybindTabCapSize,
                                     .priority = 1,
                                     .alpha = 255,
                                     .uv = {},
                                     .file = kHelpSheetTex,
                                     .helpUv = &kTabGlyphs[i].uv},
                         kTabGlyphs[i].posVar);
  b.blank().blank();

  for (const auto &l : kLists) {
    b.comment(l.comment).comment(kColsMenu).menu(*l.menu);
    for (int i = 0; i < l.gap; ++i)
      b.blank();
  }

  b.comment("settings lists (one per page)").comment(kColsMenu);
  for (const auto &list : settingsList)
    b.menu(list);
  b.comment("binding grid").comment(kColsMenu).menu(bindList).blank();

  // The two rules close the header and prompt bands. In camp both bands are
  // the game's own and already carry theirs.
  if (standalone_) {
    b.comment(kColsFrame);
    for (int y : kRuleY)
      b.frame(AnimeFrame{.frameStart = "start",
                         .x = 0,
                         .y = y,
                         .w = kScreenW,
                         .h = kRuleH,
                         .priority = 4,
                         .alphaRef = "alpha-127",
                         .tag = "#line"});
  }
  b.blank();

  b.comment(kColsMessage)
      // Where the game rests its own screen title, in L_cfg01 and at the end
      // of M_top_cfg's fly-in alike: clear of the icon at 115,35.
      .message(AnimeMessageAbs{.frameStart = "start",
                               .x = kCampTitleX,
                               .y = kCampTitleY,
                               .fontW = 43,
                               .fontH = 48,
                               .priority = 0,
                               .contentVar = title.name()})
      .message(AnimeMessageAbs{.frameStart = restartVis.name(),
                               .x = 1010,
                               .y = 588,
                               .fontW = 15,
                               .fontH = 19,
                               .priority = 4,
                               .alpha = 200,
                               .r = 255,
                               .g = 220,
                               .b = 0,
                               .contentVar = restartNote.name()})
      .message(rowDesc(568, rowDesc0.name()))
      .message(rowDesc(590, rowDesc1.name()))
      .message(rowDesc(583, rowDescC.name()))
      .blank()
      .setVal("cfg_icon.pos", std::format("{},{},{},{},0", kCampIconX,
                                          kCampIconY, kCampIconSize,
                                          kCampIconSize))
      .blank();

  // Both surfaces draw the same five prompts. The camp screen's own band
  // (d2anime\L_ftr.csv) has slots for two, so CampSettings blanks them and
  // this takes over the band it already ruled off.
  b.blank().comment("footer cap rects, written by ConfigMenu");
  for (const FooterCap &g : kFooterGlyphs) {
    b.pos(AnimePos{g.posVar, 0, 0, 0, 0});
    Glyphs::DeclareChordCap(b, g.posVar);
  }
  b.blank().comment("footer button icons").comment(kColsTex);
  for (const auto &f : kFooter)
    Glyphs::EmitChordCap(b,
                         AnimeTexAbs{.frameStart = f.visVar,
                                     .x = f.iconX,
                                     .y = kFooterIconY,
                                     .w = kFooterIconSize,
                                     .h = kFooterIconSize,
                                     .priority = 0,
                                     .alpha = 255,
                                     .uv = {},
                                     .file = kHelpSheetTex,
                                     .helpUv = &f.cap.uv},
                         f.cap.posVar);
  b.blank();

  b.comment("footer labels").comment(kColsMessage);
  for (const auto &f : kFooter)
    b.message(AnimeMessageAbs{.frameStart = f.visVar,
                              .x = f.labelX,
                              .y = kFooterLabelY,
                              .fontW = kFooterFontW,
                              .fontH = kFooterFontH,
                              .contentVar = f.labelVar});
  b.blank();

  // start=-1 hides panels until a row is selected.
  b.set(detail, "start", "-1");
  b.set(dlcDetail, "start", "-1");

  footnote.Emit(*this, b);
  sysmes.Emit(b);
}

VersionFootnote::VersionFootnote() { text.set(Text()); }

const char *VersionFootnote::Text() {
  return "re:Blue v" REBLUE_VERSION_STRING;
}

void VersionFootnote::Emit(AnimeLayout &owner, CsvBuilder &b) {
  b.blank().comment("version footnote");
  owner.Declare(b, text);
  b.comment(kColsMessage)
      .message(AnimeMessageAbs{.frameStart = "1",
                               .x = kFootnoteRightX,
                               .y = kFootnoteY,
                               .fontW = kFootnoteFontW,
                               .fontH = kFootnoteFontH,
                               .priority = kFootnotePri,
                               .alpha = kFootnoteAlpha,
                               .r = kFootnoteGray,
                               .g = kFootnoteGray,
                               .b = kFootnoteGray,
                               .contentVar = text.name(),
                               .posType = "right"});
}

void VersionFootnote::Load(const Task &parent) {
  LayoutMount(kFootnoteDir)
      .Add(kFootnoteCsv, [] { return VersionFootnote().ToCSV(); })
      .Publish(kFootnoteMount);
  const std::string csv = std::string(kFootnoteDir) + kFootnoteCsv;
  task_ = D2AnimeTask::Load(parent, csv.c_str(), D2AnimeTask::Reveal::Held);
  played_ = false;
}

void VersionFootnote::Show(bool show) {
  if (!task_.IsReady())
    return;
  if (!played_) {
    if (!show)
      return;
    task_.SetText(text.name(), text.value());
    task_.SetVisibleAndPlay(true);
    played_ = true;
    return;
  }
  task_.SetVisible(show);
}

} // namespace bd::engine
