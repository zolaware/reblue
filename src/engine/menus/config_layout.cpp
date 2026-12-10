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
#include "engine/achievements/achievements.h"
#include "engine/glyph_set.h"
#include "gpu/gpu.h"

namespace bd::engine {

namespace {

// Bottom right, below the camp footer's prompt icons, which end at y=684.
// ConfigMenu::PlaceFooter keeps the footer labels clear of it.
constexpr int kFootnoteFontW = VersionFootnote::kFontW;
constexpr int kFootnoteFontH = VersionFootnote::kFontH;
constexpr int kFootnoteRightX = kScreenW - VersionFootnote::kMargin;
constexpr int kFootnoteY = kScreenH - VersionFootnote::kMargin - kFootnoteFontH;
constexpr int kFootnotePri = 0;
constexpr int kFootnoteGray = 190;
constexpr int kFootnoteAlpha = 150;

constexpr const char *kFootnoteMount = "ui:version-footnote";
constexpr const char *kFootnoteDir = "d2anime\\reblue\\";
constexpr const char *kFootnoteCsv = "l_verfoot.csv";

constexpr int kHeaderPri = 4;

// The breadcrumb's warm white, the parent part and the separator at a lower
// alpha than the screen part.
constexpr int kCrumbR = 232, kCrumbG = 226, kCrumbB = 214;
constexpr int kCrumbScreenAlpha = 255;
constexpr int kCrumbParentAlpha = 140;

// An Extras tile's backing sits behind its text, as a list row's does.
constexpr int kTilePri = 4;
constexpr int kTileTextPri = 1;
// The yellow of a tile's second line, a step warmer than the restart yellow.
constexpr int kTileNoteR = 245, kTileNoteG = 197, kTileNoteB = 24;

constexpr int kSectionFontW = 19, kSectionFontH = 25;
// A section title's inset and height above the row's bottom, and its rule's
// inset and layer.
constexpr int kSectionTitleX = 6, kSectionTitleLiftY = 2;
constexpr int kSectionRuleX = 4, kSectionRulePri = 4;
// The light blue of a section title, near the camp slider fill art, as text
// for a row template's color fields.
constexpr const char *kSectionTitleRText = "150", *kSectionTitleGText = "200",
                     *kSectionTitleBText = "240";
// The yellow of the restart line and of restart-bound labels.
constexpr int kRestartR = 255, kRestartG = 220, kRestartB = 0;
constexpr int kDescGray = 210;
constexpr int kPendingR = 73, kPendingG = 201, kPendingB = 214;
constexpr int kNoteAlpha = 200;
// The countdown under the display prompt, centered in the footer band.
constexpr int kPromptNoteFontW = 18, kPromptNoteFontH = 22;
constexpr int kPromptNoteY =
    kFooterBandY + (kScreenH - kFooterBandY - kPromptNoteFontH) / 2;

static_assert(kScreenW == int(gpu::kDesignCanvasWidth) &&
              kScreenH == int(gpu::kDesignCanvasHeight));

constexpr int kBindChromePri = 3;

constexpr ColorFields kLblCol = BD_VAR_COLOR("LblCol");

// The detail panel draws its name in yellow, its text in warm white, and its
// facts and the list captions in a dim lilac.
constexpr int kPanelHeadR = 245, kPanelHeadG = 197, kPanelHeadB = 24;
constexpr int kPanelTextR = 232, kPanelTextG = 226, kPanelTextB = 214;
constexpr int kPanelInfoR = 189, kPanelInfoG = 183, kPanelInfoB = 214;
// A panel window sits behind the rows and rules drawn in it, as an Extras
// tile's backing does. The rules are the camp screens' thin lines
// (d2anime\camp\eqp\L_eqp_slt.csv).
constexpr int kPanelPri = 4, kPanelRulePri = 3;
constexpr int kPanelTextPri = 1, kPanelImagePri = 2;
constexpr const char *kPanelRuleAlpha = "alpha-127";

constexpr int kTableTextPri = 1;
constexpr int kTableLightPri = 2;
constexpr ColorFields kTableStateColor = BD_VAR_COLOR("StCol");
// The lit and the dark sun of mark_config.
constexpr UVRect kLightOnUV = {0.5f, 0.25f, 1.0f, 0.5f};
constexpr UVRect kLightOffUV = {0.0f, 0.25f, 0.5f, 0.5f};
constexpr int kFeatureTextX =
    kPanelTextX + kTableLightSize + DlcDetailTemplate::kFeatureGap;

// A binding chip and the glyphs inside it, sized for a settings row.
constexpr int kChipY = 3, kChipH = kKeybindRowH - 2 * kChipY;
constexpr int kChipFontW = 17, kChipFontH = 22;

constexpr int kKeyCapW = 26;
constexpr int kKeyCapH = 28;
constexpr int kKeyCapY = kChipY + (kChipH - kKeyCapH) / 2;
constexpr int kKeyModCapW = 40;
constexpr int kKeyPairGap = 3;

constexpr int kPadCapW = 28;
constexpr int kPadCapH = 30;

constexpr int kKeybindLabelX = KeybindItemTemplate::kLabelX;
// The sidebar's label font (RowTemplate::rowLabel) and window alpha.
constexpr int kGroupFontW = 20, kGroupFontH = 26;
constexpr int kSideListAlpha = 128;
constexpr int kCaptionGray = 190;

// The section title a list row shows in place of itself on a header slot, and
// the rule under it.
void EmitSectionTitle(CsvBuilder &b, int rowH, int ruleY, int ruleW) {
  b.comment("section title, in place of the row on a header slot")
      .message(AnimeMessage{.frameStart = kTableHdrVisVar,
                            .posRef = "pos",
                            .offsetX = kSectionTitleX,
                            .offsetY =
                                rowH - kSectionFontH - kSectionTitleLiftY,
                            .fontW = kSectionFontW,
                            .fontH = kSectionFontH,
                            .priority = kTableTextPri,
                            .alphaRef = "alpha",
                            .colorR = kSectionTitleRText,
                            .colorG = kSectionTitleGText,
                            .colorB = kSectionTitleBText,
                            .contentVar = kTableHdrVar})
      .frame(AnimeFrameRel{.frameStart = kTableHdrVisVar,
                           .posRef = "pos",
                           .offsetX = kSectionRuleX,
                           .offsetY = ruleY,
                           .w = ruleW,
                           .h = kRuleH,
                           .priority = kSectionRulePri,
                           .alphaRef = kPanelRuleAlpha})
      .blank();
}

} // namespace

SectionTemplate::SectionTemplate()
    : RowTemplate(kRowTemplateX, kRowTemplateY, kSideListW, kSectionRowH) {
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
  m.offsetX = kSideListW / 2;
  m.priority = 1;
  m.font = "meiryo";
  m.posType = "center";
  return m;
}

TableItemTemplate::TableItemTemplate()
    : ToggleRowTemplate(kRowTemplateX, kRowTemplateY, kExtrasListW,
                        kSettingRowH) {
  wndType.set(kWndBtnOff);
  // An enabled row reads white, the same as a row with no toggle.
  enableColor.set(255, 255, 255);
}

void TableItemTemplate::declareVars(CsvBuilder &b) {
  ToggleRowTemplate::declareVars(b);
  b.vars(FloatV{kTableLabelFontWVar, SettingItemTemplate::kLabelFontW},
         ColorV{kTableStateColorVar, 255, 255, 255},
         FloatV{kTableRowVisVar, 1.0}, FloatV{kTableHdrVisVar, -1.0},
         StringV{kTableHdrVar, ""});
  for (const char *col : kTableColVars)
    b.vars(StringV{col, ""});
}

AnimeWindow TableItemTemplate::rowWindow() const {
  AnimeWindow w = ToggleRowTemplate::rowWindow();
  w.frameStart = kTableRowVisVar;
  return w;
}

AnimeMessage TableItemTemplate::rowLabel() const {
  AnimeMessage m = ToggleRowTemplate::rowLabel();
  m.offsetX = kTableLabelX;
  m.fontW = SettingItemTemplate::kLabelFontW;
  m.fontWExpr = kTableLabelFontWVar;
  m.fontH = SettingItemTemplate::kLabelFontH;
  m.offsetY = CenterY(m.fontH);
  return m;
}

void TableItemTemplate::buildValue(CsvBuilder &b) {
  constexpr int kFontW = SettingItemTemplate::kValueFontW;
  constexpr int kFontH = SettingItemTemplate::kValueFontH;
  EmitSectionTitle(b, kSettingRowH, kSettingRowH - kRuleH,
                   kExtrasListW - 2 * kSectionRuleX);

  b.comment("columns, the last the state in its own color")
      .comment(kColsMessage);
  for (int col = 0; col < kTableColumns; ++col) {
    const bool state = col == kTableStateColumn;
    b.message(AnimeMessage{.frameStart = "start",
                           .posRef = "pos",
                           .offsetX = kTableColCenter[col],
                           .offsetY = CenterY(kFontH),
                           .fontW = kFontW,
                           .fontH = kFontH,
                           .priority = kTableTextPri,
                           .alphaRef = state ? kTableStateColor.a : "alpha",
                           .colorR = state ? kTableStateColor.r : "255",
                           .colorG = state ? kTableStateColor.g : "255",
                           .colorB = state ? kTableStateColor.b : "255",
                           .contentVar = kTableColVars[col],
                           .posType = "center"});
  }

  // In the state column of a row that is on or off.
  constexpr UVRect kLightUV[] = {kLightOnUV, kLightOffUV};
  static_assert(std::size(kLightUV) == std::size(kCheckStates));
  b.blank().comment("state light").comment(kColsTex);
  for (size_t i = 0; i < std::size(kCheckStates); ++i)
    b.tex(AnimeTex{.frameStart = kCheckStates[i].gate,
                   .posRef = "pos",
                   .offsetX = kTableColCenter[kTableStateColumn] -
                              kTableLightSize / 2,
                   .offsetY = CenterY(kTableLightSize),
                   .w = kTableLightSize,
                   .h = kTableLightSize,
                   .priority = kTableLightPri,
                   .uv = kLightUV[i],
                   .file = kMarkConfigTex,
                   .tag = kCheckStates[i].tag});
}

void AchievementTableTemplate::declareVars(CsvBuilder &b) {
  TableItemTemplate::declareVars(b);
  b.vars(iconU0, iconV0, iconU1, iconV1, iconAlpha);
}

AnimeMessage AchievementTableTemplate::rowLabel() const {
  AnimeMessage m = TableItemTemplate::rowLabel();
  m.offsetX = kLabelX;
  return m;
}

void AchievementTableTemplate::buildValue(CsvBuilder &b) {
  TableItemTemplate::buildValue(b);
  b.blank().comment("achievement icon").comment(kColsTex);
  b.tex(AnimeTex{.frameStart = "start",
                 .posRef = "pos",
                 .offsetX = kTableLabelX,
                 .offsetY = CenterY(kIconSize),
                 .w = kIconSize,
                 .h = kIconSize,
                 .priority = kTableLightPri,
                 .file = Achievements::kIconAtlasRef,
                 .u0Expr = iconU0.name(),
                 .v0Expr = iconV0.name(),
                 .u1Expr = iconU1.name(),
                 .v1Expr = iconV1.name(),
                 .alphaExpr = iconAlpha.name()});
}

void DetailPaneTemplate::EmitPane(CsvBuilder &b, const char *shiftVar) {
  b.comment("variable definitions").vars(start, alpha);
  for (int i = 0; i < kPanelHeadLines; ++i)
    b.vars(headLines[i], headFontW[i]);
  for (const auto &line : descLines)
    b.var(line);
  for (const auto &line : infoLines)
    b.var(line);
  b.blank();

  b.comment("rules under the name and over the facts").comment(kColsFrame);
  for (int y : {kPanelHeadRuleY, kPanelInfoRuleY})
    b.frame(AnimeFrame{.frameStart = "start",
                       .x = kPanelTextX,
                       .y = y,
                       .w = kPanelTextW,
                       .h = kRuleH,
                       .priority = kPanelRulePri,
                       .alphaRef = kPanelRuleAlpha});
  b.blank();

  const int x = kPanelTextX;
  b.comment("name, description and facts").comment(kColsMessage);
  for (int i = 0; i < kPanelHeadLines; ++i)
    b.message(AnimeMessageAbs{.frameStart = "start",
                              .x = x,
                              .y = kPanelHeadY + i * kPanelHeadPitch,
                              .fontW = kPanelHeadFontW,
                              .fontH = kPanelHeadFontH,
                              .priority = kPanelTextPri,
                              .r = kPanelHeadR,
                              .g = kPanelHeadG,
                              .b = kPanelHeadB,
                              .contentVar = headLines[i].name(),
                              .fontWExpr = headFontW[i].name()});
  for (int i = 0; i < kDescLines; ++i) {
    const int y = kPanelDescY + i * kPanelTextPitch;
    const std::string yExpr =
        shiftVar ? std::format("{}+{}", shiftVar, y) : std::string();
    b.message(AnimeMessageAbs{.frameStart = "start",
                              .x = x,
                              .y = y,
                              .fontW = kPanelTextFontW,
                              .fontH = kPanelTextFontH,
                              .priority = kPanelTextPri,
                              .r = kPanelTextR,
                              .g = kPanelTextG,
                              .b = kPanelTextB,
                              .contentVar = descLines[i].name(),
                              .yExpr = shiftVar ? yExpr.c_str() : nullptr});
  }
  for (int i = 0; i < kPanelInfoLines; ++i)
    b.message(AnimeMessageAbs{.frameStart = "start",
                              .x = x,
                              .y = kPanelInfoY + i * kPanelInfoPitch,
                              .fontW = kPanelInfoFontW,
                              .fontH = kPanelInfoFontH,
                              .priority = kPanelTextPri,
                              .r = kPanelInfoR,
                              .g = kPanelInfoG,
                              .b = kPanelInfoB,
                              .contentVar = infoLines[i].name()});
  b.blank();
}

void DlcDetailTemplate::build(CsvBuilder &b) {
  b.comment("language features");
  for (int i = 0; i < kFeatureCount; ++i)
    b.vars(StringV{kFeatureNameVars[i], ""}, FloatV{kFeatureOnVars[i], -1.0},
           FloatV{kFeatureOffVars[i], -1.0});
  b.var(StringV{kProgressVar, ""}).blank();
  EmitPane(b, nullptr);

  b.comment("language feature lights").comment(kColsTex);
  for (int i = 0; i < kFeatureCount; ++i) {
    const int y = kPanelDescY + i * kFeaturePitch;
    const struct {
      const char *gate;
      UVRect uv;
    } kLights[] = {{kFeatureOnVars[i], kLightOnUV},
                   {kFeatureOffVars[i], kLightOffUV}};
    for (const auto &light : kLights)
      b.tex(AnimeTexAbs{.frameStart = light.gate,
                        .x = kPanelTextX,
                        .y = y,
                        .w = kTableLightSize,
                        .h = kTableLightSize,
                        .priority = kPanelImagePri,
                        .uv = light.uv,
                        .file = kMarkConfigTex});
  }
  b.comment(kColsMessage);
  for (int i = 0; i < kFeatureCount; ++i)
    b.message(AnimeMessageAbs{
        .frameStart = "start",
        .x = kFeatureTextX,
        .y = kPanelDescY + i * kFeaturePitch +
             (kTableLightSize - kPanelTextFontH) / 2,
        .fontW = kPanelTextFontW,
        .fontH = kPanelTextFontH,
        .priority = kPanelTextPri,
        .r = kPanelTextR,
        .g = kPanelTextG,
        .b = kPanelTextB,
        .contentVar = kFeatureNameVars[i]});
  b.message(AnimeMessageAbs{.frameStart = "start",
                            .x = kPanelTextX,
                            .y = kProgressY,
                            .fontW = kPanelTextFontW,
                            .fontH = kPanelTextFontH,
                            .priority = kPanelTextPri,
                            .r = kPanelHeadR,
                            .g = kPanelHeadG,
                            .b = kPanelHeadB,
                            .contentVar = kProgressVar});
  b.blank();
}

void DetailTemplate::build(CsvBuilder &b) {
  b.comment("preview").vars(hasPreview, previewFile, descDrop).blank();
  EmitPane(b, descDrop.name());
  b.comment(kColsTex).tex(AnimeTexAbs{.frameStart = hasPreview.name(),
                                      .x = kPanelTextX,
                                      .y = kPanelDescY,
                                      .w = kPreviewW,
                                      .h = kPreviewH,
                                      .priority = kPanelImagePri,
                                      .uv = {0.0f, 0.0f, 1.0f, 1.0f},
                                      .file = previewFile.name()});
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

void SettingItemTemplate::declareVars(CsvBuilder &b) {
  b.vars(FloatV{"Dim", 255.0}, ColorV{"LblCol", 255, 255, 255, 255},
         FloatV{"RowVis", 1.0}, FloatV{"HdrVis", -1.0}, StringV{"Hdr", ""},
         FloatV{"LblFW", kLabelFontW});
  for (const auto &opt : kSettingOptVars)
    b.vars(FloatV{opt.vis, -1.0}, StringV{opt.name, ""},
           StringV{opt.wnd, kWndBtnOff}, FloatV{opt.dim, 255.0},
           FloatV{opt.fontW, kValueFontW});
  b.vars(FloatV{"SldVis", -1.0}, FloatV{"SldFill", 0.0},
         FloatV{"SldRate", 0.0}, FloatV{"SldThumbTravel", 0.0},
         StringV{"SldVal", ""}, FloatV{"SldValFW", kValueFontW});
}

// The highlight runs as far as the row's divider. A section title carries no
// highlight at all, which RowVis takes away. The engine owns WndType and would
// light the cell the cursor passed over.
AnimeWindow SettingItemTemplate::rowWindow() const {
  AnimeWindow w = RowTemplate::rowWindow();
  w.frameStart = "RowVis";
  w.relW = kDividerX + kRowContentW;
  return w;
}

AnimeMessage SettingItemTemplate::rowLabel() const {
  AnimeMessage m = RowTemplate::rowLabel();
  m.frameStart = "RowVis";
  m.offsetX = kLabelX;
  m.fontW = kLabelFontW;
  m.fontWExpr = "LblFW";
  m.fontH = kLabelFontH;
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
                           .offsetX = kDividerX,
                           .offsetY = kSettingRowH - 1,
                           .w = kRowContentW,
                           .h = 1,
                           .priority = 4,
                           .alphaRef = "alpha-191"})
      .blank();

  EmitSectionTitle(b, kSettingRowH, kSettingRowH - 1, kRowContentW);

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
                           .offsetY = kBtnY + (kBtnH - kValueFontH) / 2,
                           .fontW = kValueFontW,
                           .fontH = kValueFontH,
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

  const std::string thumbX = std::format("SldThumbTravel+{}", kThumbX);
  const std::string thumbY = std::format("pos.y+{}", kSldY + kThumbDropY);
  b.comment("slider: background window + camp bar track + rate-scaled fill + thumb + value text")
      .window(AnimeWindow{.frameStart = "SldVis",
                          .posRef = "pos",
                          .wndTypeLiteral = kWndBtnOn,
                          .alpha = 128,
                          .offsetX = kSldX,
                          .offsetY = kSldY,
                          .relW = kSldW,
                          .relH = kSldH})
      .tex(AnimeTex{.frameStart = "SldVis",
                    .posRef = "pos",
                    .offsetX = kTrackX,
                    .offsetY = kSldY,
                    .w = kTrackW,
                    .h = kSldH,
                    .priority = 2,
                    .alpha = 255,
                    .uv = {0, 0, 0, 0},
                    .file = kBarConfig01Tex})
      .tex(AnimeTex{.frameStart = "SldVis",
                    .posRef = "pos",
                    .offsetX = kTrackX + kFillInsetX,
                    .offsetY = kSldY,
                    .h = kSldH,
                    .priority = 1,
                    .alpha = 255,
                    .uv = {0, 0, 0, 0},
                    .file = kBarConfig02Tex,
                    .wExpr = "SldFill",
                    .u1Expr = "SldRate"})
      .tex(AnimeTexAbs{.frameStart = "SldVis",
                       .x = 0,
                       .y = 0,
                       .w = kThumbSize,
                       .h = kThumbSize,
                       .priority = 0,
                       .alpha = 255,
                       .uv = {0, 0, 0, 0},
                       .file = kSlideConfigTex,
                       .xExpr = thumbX.c_str(),
                       .yExpr = thumbY.c_str()})
      .message(AnimeMessage{.frameStart = "SldVis",
                            .posRef = "pos",
                            .offsetX = kSldValX,
                            .offsetY = kSldY + (kSldH - kValueFontH) / 2,
                            .fontW = kValueFontW,
                            .fontH = kValueFontH,
                            .priority = 1,
                            .alphaRef = "Dim",
                            .colorR = "255",
                            .colorG = "255",
                            .colorB = "255",
                            .contentVar = "SldVal",
                            .fontWExpr = "SldValFW"});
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
                                           double &fraction) {
  const f32 trackStart = static_cast<f32>(kTrackX + kFillInsetX);
  const f32 trackEnd = trackStart + static_cast<f32>(kSliderWidth);
  if (!dragging && (x < trackStart || x > trackEnd))
    return false;
  const double f = (static_cast<double>(x) - trackStart) /
                   static_cast<double>(kSliderWidth);
  fraction = std::clamp(f, 0.0, 1.0);
  return true;
}

int KeybindItemTemplate::ChipAt(f32 x) {
  for (int k = 0; k < kBindChipCount; ++k) {
    const f32 bx = static_cast<f32>(ChipX(k));
    if (x >= bx && x <= bx + static_cast<f32>(kChipW))
      return k;
  }
  return -1;
}

void KeybindItemTemplate::declareVars(CsvBuilder &b) {
  b.vars(FloatV{"Dim", 255.0}, FloatV{"RowVis", 1.0}, FloatV{"HdrVis", -1.0},
         StringV{"Hdr", ""},
         FloatV{"LblFW", SettingItemTemplate::kLabelFontW});
  for (const KeybindSlotVars &slot : kKeybindSlotVars) {
    b.vars(StringV{slot.textVar, ""}, StringV{slot.wndVar, kWndBtnOff},
           ColorV{slot.colorVar, 255, 255, 255});
    b.vars(FloatV{slot.capVar, -1.0}, FloatV{slot.pairVar, -1.0},
           FloatV{slot.padCapVar, -1.0});
    b.pos(AnimePos{slot.uvVar, 0, 0, 0, 0});
    b.pos(AnimePos{slot.modUvVar, 0, 0, 0, 0});
    b.pos(AnimePos{slot.padUvVar, 0, 0, 0, 0});
  }
}

AnimeWindow KeybindItemTemplate::rowWindow() const {
  AnimeWindow w = RowTemplate::rowWindow();
  w.frameStart = "RowVis";
  return w;
}

AnimeMessage KeybindItemTemplate::rowLabel() const {
  AnimeMessage m = RowTemplate::rowLabel();
  m.frameStart = "RowVis";
  m.offsetX = kKeybindLabelX;
  m.fontW = SettingItemTemplate::kLabelFontW;
  m.fontWExpr = "LblFW";
  m.fontH = SettingItemTemplate::kLabelFontH;
  m.offsetY = CenterY(m.fontH);
  m.priority = 1;
  m.alphaRef = "Dim";
  return m;
}

void KeybindItemTemplate::buildValue(CsvBuilder &b) {
  EmitSectionTitle(b, kKeybindRowH, kKeybindRowH - kRuleH,
                   kKeybindListW - 2 * kSectionRuleX);

  for (int k = 0; k < kBindChipCount; ++k) {
    const KeybindSlotVars &slot = kKeybindSlotVars[k];
    const int x = ChipX(k);
    // A bare cap centers alone, a modifier pair centers as a unit.
    const int capX = x + kChipW / 2 - kKeyCapW / 2;
    const int modX = x + (kChipW - kKeyModCapW - kKeyPairGap - kKeyCapW) / 2;
    const int pairKeyX = modX + kKeyModCapW + kKeyPairGap;
    const int padCapX = x + (kChipW - kPadCapW) / 2;
    const auto cap = [&](const char *visVar, int capX0, int w, int h, int y,
                         const HelpUv &uv) {
      return AnimeTex{.frameStart = visVar,
                      .posRef = "pos",
                      .offsetX = capX0,
                      .offsetY = y,
                      .w = w,
                      .h = h,
                      .priority = 1,
                      .file = kHelpSheetTex,
                      .u0Expr = uv.u0,
                      .v0Expr = uv.v0,
                      .u1Expr = uv.u1,
                      .v1Expr = uv.v1,
                      .alphaExpr = "Dim"};
    };
    b.comment(slot.comment)
        .window(AnimeWindow{.frameStart = "RowVis",
                            .posRef = "pos",
                            .wndTypeVar = slot.wndVar,
                            .alpha = 128,
                            .offsetX = x,
                            .offsetY = kChipY,
                            .relW = kChipW,
                            .relH = kChipH})
        // The centered text carries only what a cap cannot: the capture
        // marker, an empty chip's mark, and a key with no art.
        .message(AnimeMessage{.frameStart = "RowVis",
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
        .tex(cap(slot.capVar, capX, kKeyCapW, kKeyCapH, kKeyCapY,
                 slot.uvFields))
        .tex(cap(slot.pairVar, modX, kKeyModCapW, kKeyCapH, kKeyCapY,
                 slot.modUvFields))
        .tex(cap(slot.pairVar, pairKeyX, kKeyCapW, kKeyCapH, kKeyCapY,
                 slot.uvFields))
        .tex(cap(slot.padCapVar, padCapX, kPadCapW, kPadCapH,
                 kChipY + (kChipH - kPadCapH) / 2, slot.padUvFields))
        .blank();
  }
}

ConfigLayout::ConfigLayout() {
  for (int p = 0; p < kSettingsPageCount; ++p)
    settingsList[p] = PageList(kSettingsListNames[p], "l_modmgr_setting.csv");
}

int ConfigLayout::BindGroupAt(f32 x, f32 y) {
  if (x < kSideListX || x > kSideListX + kSideListW)
    return -1;
  for (int group = 0; group < kBindGroupCount; ++group) {
    const f32 gy = static_cast<f32>(KeybindGroupY(group));
    if (y >= gy && y <= gy + static_cast<f32>(kSectionRowH))
      return group;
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

void ConfigLayout::SetListCount(AnimeMenuWidget &list, size_t count) {
  if (count == 0) {
    list.h = 65;
    list.rows = 1;
    list.defaultItem = 1;
    list.itemOnType = "NOFRAME03";
    list.itemOffType = "NOFRAME03";
    list.templateCSV = "l_modmgr_nodata.csv";
    return;
  }

  const int rows = static_cast<int>(
      std::min(count, static_cast<size_t>(kExtrasRowsInView)));
  list.h = SettingsListH(rows);
  list.rows = rows;
  list.defaultItem = 0;
  list.itemOnType = kWndFrame;
  list.itemOffType = kWndBtnOff;
  list.templateCSV = kTableTemplate;
}

void ConfigLayout::SetModCount(size_t count) {
  SetListCount(modList, count);
}

void ConfigLayout::SetContentCount(size_t count) {
  SetListCount(dlcList, count);
}

void ConfigLayout::SetLanguageCount(size_t count) {
  SetListCount(langList, count);
}

// The catalog is never empty (the title's XDBF ships 43), so unlike the mod and
// DLC lists there is no no-data branch.
void ConfigLayout::SetAchievementCount(size_t count) {
  const int rows = static_cast<int>(
      std::min(count, static_cast<size_t>(kExtrasRowsInView)));
  achvList.h = SettingsListH(rows);
  achvList.rows = rows;
  achvList.defaultItem = 0;
}

void ConfigLayout::SetSettingsCounts(
    const size_t (&pageCounts)[kSettingsPageCount], int bindEntries) {
  for (int p = 0; p < kSettingsPageCount; ++p) {
    // At least one row. In game, Extras lists nothing and the page is never
    // reached, but its widget loads.
    const int n = static_cast<int>(
        std::clamp(pageCounts[p], size_t{1}, kSettingsRowsInView));
    settingsList[p].h = SettingsListH(n);
    settingsList[p].rows = n;
    // Entry data is added per row at discovery, so a page longer than the
    // window scrolls the way the mod list does.
    settingsList[p].defaultItem = 0;
  }

  // The list holds every entry and scrolls through them.
  const int rows = std::clamp(bindEntries, 1, kKeybindRowsInView);
  bindList.h = SettingsListH(rows);
  bindList.rows = rows;
  bindList.defaultItem = 0;
}

void ConfigLayout::build(CsvBuilder &b) {
  // The screen part and the separator sit where UpdateBreadcrumb measured.
  const std::string sepX = std::format("{}+{}", crumbSepX.name(), kCrumbX);
  const std::string screenX =
      std::format("{}+{}", crumbScreenX.name(), kCrumbX);
  const struct {
    const char *var;
    const char *xExpr;
    int alpha;
  } kCrumbParts[] = {{crumbParent.name(), nullptr, kCrumbParentAlpha},
                     {crumbSep.name(), sepX.c_str(), kCrumbParentAlpha},
                     {crumbScreen.name(), screenX.c_str(), kCrumbScreenAlpha}};

  // The two rules bracketing the content area.
  constexpr int kRuleY[] = {kHeaderRuleY, kFooterRuleY};

  // One footer prompt, with its icon cell in res\cmn_help_menue and the vars
  // driving its visibility, its label and its place.
  const struct {
    const char *visVar, *labelVar, *xVar;
    const FooterCap &cap;
  } kFooter[] = {
      {ftrAVis.name(), ftrA.name(), ftrAX.name(), kFooterGlyphs[0]},
      {ftrXVis.name(), ftrX.name(), ftrXX.name(), kFooterGlyphs[2]},
      {ftrBVis.name(), ftrB.name(), ftrBX.name(), kFooterGlyphs[1]},
      {ftrYVis.name(), ftrY.name(), ftrYX.name(), kFooterGlyphs[3]},
      {ftrBackVis.name(), ftrBack.name(), ftrBackX.name(), kFooterGlyphs[4]},
  };

  // Each content list, in the order the CSV declares them. The two side lists
  // close blocks they share with no other list, hence the second gap.
  const struct {
    const char *comment;
    const AnimeMenuWidget *menu;
    int gap;
  } kLists[] = {
      {"section sidebar", &sectionMenu, 2},
      {"extras side list", &extrasMenu, 2},
      {"mod list", &modList, 1},
      {"achievement list", &achvList, 1},
      {"dlc list", &dlcList, 1},
      {"language list", &langList, 1},
  };

  b.panel(cfgIcon).blank();
  b.panel(detail).blank();
  b.panel(dlcDetail).blank();

  b.comment("variable definitions").vars(start, alpha);
  Declare(b, title, crumbParent, crumbSep, crumbSepX, crumbScreen,
          crumbScreenX, hdrDetails, ftrA, ftrB, ftrX, ftrY,
          ftrBack, ftrAVis, ftrBVis, ftrXVis, ftrYVis, ftrBackVis, ftrAX,
          ftrBX, ftrXX, ftrYX, ftrBackX, restartVis,
          restartNote, descVis, rowDesc, rowDescFontW, pendingVis,
          pendingNote, promptNoteVis, promptNote, kbHint, kbNotice,
          kbChromeVis);
  for (int group = 0; group < kBindGroupCount; ++group)
    Declare(b, kbGroupLabel[group], kbGroupWnd[group]);
  Declare(b, kbCaptionAction);
  Declare(b, extrasVis, extrasPanelVis, captionVis, captionName);
  for (auto &caption : captionCols)
    Declare(b, caption);
  for (int tile = 0; tile < kExtrasCount; ++tile)
    Declare(b, extrasName[tile], extrasCount[tile], extrasNote[tile]);
  for (int device = 0; device < kBindDeviceCount; ++device)
    Declare(b, kbCaptionDevice[device]);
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

  b.comment("breadcrumb").comment(kColsMessage);
  for (const auto &part : kCrumbParts)
    b.message(AnimeMessageAbs{.frameStart = "start",
                              .x = kCrumbX,
                              .y = kCrumbY,
                              .fontW = kCrumbFontW,
                              .fontH = kCrumbFontH,
                              .priority = kHeaderPri,
                              .alpha = part.alpha,
                              .r = kCrumbR,
                              .g = kCrumbG,
                              .b = kCrumbB,
                              .contentVar = part.var,
                              .xExpr = part.xExpr});
  b.message(AnimeMessageAbs{.frameStart = "start",
                            .x = kConfigListX + kSettingsPageW,
                            .y = kDetailsHeaderY,
                            .fontW = kDetailsHeaderFontW,
                            .fontH = kDetailsHeaderFontH,
                            .priority = kHeaderPri,
                            .contentVar = hdrDetails.name(),
                            .posType = "right"});

  b.blank().comment("extras overview tiles").comment(kColsWindow);
  for (int tile = 0; tile < kExtrasCount; ++tile)
    b.window(AnimeWindow{.frameStart = extrasVis.name(),
                         .x = TileX(tile),
                         .y = TileY(tile),
                         .w = kTileW,
                         .h = kTileH,
                         .priority = kTilePri,
                         .wndTypeVar = nullptr,
                         .wndTypeLiteral = kWndBtnOff,
                         .alpha = 128});
  b.comment(kColsMessage);
  for (int tile = 0; tile < kExtrasCount; ++tile) {
    const int x = TileX(tile) + kTilePadX;
    const int nameY = TileY(tile) + kTilePadY;
    const int countY = nameY + kTileNameFontH + kTileLineGap;
    const int noteY = countY + kTileCountFontH + kTileLineGap;
    b.message(AnimeMessageAbs{.frameStart = extrasVis.name(),
                              .x = x,
                              .y = nameY,
                              .fontW = kTileNameFontW,
                              .fontH = kTileNameFontH,
                              .priority = kTileTextPri,
                              .contentVar = extrasName[tile].name()})
        .message(AnimeMessageAbs{.frameStart = extrasVis.name(),
                                 .x = x,
                                 .y = countY,
                                 .fontW = kTileCountFontW,
                                 .fontH = kTileCountFontH,
                                 .priority = kTileTextPri,
                                 .r = kCrumbR,
                                 .g = kCrumbG,
                                 .b = kCrumbB,
                                 .contentVar = extrasCount[tile].name()})
        .message(AnimeMessageAbs{.frameStart = extrasVis.name(),
                                 .x = x,
                                 .y = noteY,
                                 .fontW = kTileNoteFontW,
                                 .fontH = kTileNoteFontH,
                                 .priority = kTileTextPri,
                                 .r = kTileNoteR,
                                 .g = kTileNoteG,
                                 .b = kTileNoteB,
                                 .contentVar = extrasNote[tile].name()});
  }

  const struct {
    int x, w;
  } kExtrasPanels[] = {{kPanelLeftX, kExtrasListPanelW},
                       {kExtrasDetailX, kExtrasDetailW}};
  b.blank().comment("list and detail panels of a list inside Extras")
      .comment(kColsWindow);
  for (const auto &panel : kExtrasPanels)
    b.window(AnimeWindow{.frameStart = extrasPanelVis.name(),
                         .x = panel.x,
                         .y = kPanelTopY,
                         .w = panel.w,
                         .h = kPanelBottomY - kPanelTopY,
                         .priority = kPanelPri,
                         .wndTypeVar = nullptr,
                         .wndTypeLiteral = kWndBtnOff,
                         .alpha = kPanelAlpha});
  b.comment(kColsFrame).frame(AnimeFrame{.frameStart = captionVis.name(),
                                         .x = kConfigListX,
                                         .y = kExtrasCaptionRuleY,
                                         .w = kExtrasListW,
                                         .h = kRuleH,
                                         .priority = kPanelRulePri,
                                         .alphaRef = kPanelRuleAlpha});

  b.blank().comment("captions over a list inside Extras").comment(kColsMessage);
  const auto caption = [this](int x, const char *var, const char *posType) {
    return AnimeMessageAbs{.frameStart = captionVis.name(),
                           .x = x,
                           .y = kExtrasCaptionY,
                           .fontW = kExtrasCaptionFontW,
                           .fontH = kExtrasCaptionFontH,
                           .priority = kTableTextPri,
                           .r = kPanelInfoR,
                           .g = kPanelInfoG,
                           .b = kPanelInfoB,
                           .contentVar = var,
                           .posType = posType};
  };
  b.message(caption(kConfigListX + kTableLabelX, captionName.name(), nullptr));
  for (int col = 0; col < kTableColumns; ++col)
    b.message(caption(kConfigListX + kTableColCenter[col],
                      captionCols[col].name(), "center"));

  b.blank().comment("binding list panel and the rule under its captions")
      .comment(kColsWindow)
      .window(AnimeWindow{.frameStart = kbChromeVis.name(),
                          .x = kPanelLeftX,
                          .y = kPanelTopY,
                          .w = kPanelRightX - kPanelLeftX,
                          .h = kPanelBottomY - kPanelTopY,
                          .priority = kPanelPri,
                          .wndTypeVar = nullptr,
                          .wndTypeLiteral = kWndBtnOff,
                          .alpha = kPanelAlpha})
      .comment(kColsFrame)
      .frame(AnimeFrame{.frameStart = kbChromeVis.name(),
                        .x = kKeybindListX,
                        .y = kExtrasCaptionRuleY,
                        .w = kKeybindListW,
                        .h = kRuleH,
                        .priority = kPanelRulePri,
                        .alphaRef = kPanelRuleAlpha});

  b.blank().comment(kColsMessage);
  const auto keybindLine = [this](int y, const char *var) {
    return AnimeMessageAbs{.frameStart = kbChromeVis.name(),
                           .x = kKeybindHintX,
                           .y = y,
                           .fontW = kKeybindHintFontW,
                           .fontH = kKeybindHintFontH,
                           .alpha = kNoteAlpha,
                           .r = kCaptionGray,
                           .g = kCaptionGray,
                           .b = kCaptionGray,
                           .contentVar = var,
                           .posType = "center"};
  };
  b.message(keybindLine(kKeybindNoticeY, kbNotice.name()));
  b.message(keybindLine(kKeybindCaptureY, kbHint.name()));

  // The Action caption sits over the labels, and each device's over its two
  // cells.
  constexpr auto deviceCenter = [](int device) {
    const int first =
        KeybindItemTemplate::ChipX(kBindDeviceFirstChip[device]);
    const int last = KeybindItemTemplate::ChipX(kBindDeviceFirstChip[device] +
                                                kBindDeviceChips[device] - 1) +
                     KeybindItemTemplate::kChipW;
    return kKeybindListX + (first + last) / 2;
  };
  const struct {
    int x;
    const char *posType;
    const char *var;
  } kCaptions[] = {
      {kKeybindListX + kKeybindLabelX, nullptr, kbCaptionAction.name()},
      {deviceCenter(kBindKeyboard), "center",
       kbCaptionDevice[kBindKeyboard].name()},
      {deviceCenter(kBindController), "center",
       kbCaptionDevice[kBindController].name()},
  };
  b.comment("binding list captions");
  for (const auto &c : kCaptions)
    b.message(AnimeMessageAbs{.frameStart = kbChromeVis.name(),
                              .x = c.x,
                              .y = kKeybindCaptionY,
                              .fontW = kKeybindCaptionFontW,
                              .fontH = kKeybindCaptionFontH,
                              .priority = kBindChromePri,
                              .alpha = kNoteAlpha,
                              .r = kCaptionGray,
                              .g = kCaptionGray,
                              .b = kCaptionGray,
                              .contentVar = c.var,
                              .posType = c.posType});

  b.blank().comment("binding jump entries").comment(kColsWindow);
  for (int group = 0; group < kBindGroupCount; ++group)
    b.window(AnimeWindow{.frameStart = kbChromeVis.name(),
                         .x = kSideListX,
                         .y = KeybindGroupY(group),
                         .w = kSideListW,
                         .h = kSectionRowH,
                         .priority = kBindChromePri,
                         .wndTypeVar = kbGroupWnd[group].name(),
                         .alpha = kSideListAlpha});
  b.comment(kColsMessage);
  for (int group = 0; group < kBindGroupCount; ++group)
    b.message(AnimeMessageAbs{
        .frameStart = kbChromeVis.name(),
        .x = kSideListX + kSideListW / 2,
        .y = KeybindGroupY(group) + (kSectionRowH - kGroupFontH) / 2,
        .fontW = kGroupFontW,
        .fontH = kGroupFontH,
        .priority = 1,
        .contentVar = kbGroupLabel[group].name(),
        .posType = "center",
        .font = "meiryo"});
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
                               .x = kDescNoteRightX,
                               .y = kDescNoteY,
                               .fontW = kDescNoteFontW,
                               .fontH = kDescNoteFontH,
                               .priority = kPanelTextPri,
                               .alpha = kNoteAlpha,
                               .r = kRestartR,
                               .g = kRestartG,
                               .b = kRestartB,
                               .contentVar = restartNote.name(),
                               .posType = "right"})
      .message(AnimeMessageAbs{.frameStart = pendingVis.name(),
                               .x = kDescX,
                               .y = kDescNoteY,
                               .fontW = kDescNoteFontW,
                               .fontH = kDescNoteFontH,
                               .priority = kPanelTextPri,
                               .alpha = kNoteAlpha,
                               .r = kPendingR,
                               .g = kPendingG,
                               .b = kPendingB,
                               .contentVar = pendingNote.name()})
      .message(AnimeMessageAbs{.frameStart = promptNoteVis.name(),
                               .x = kScreenW / 2,
                               .y = kPromptNoteY,
                               .fontW = kPromptNoteFontW,
                               .fontH = kPromptNoteFontH,
                               .priority = 0,
                               .contentVar = promptNote.name(),
                               .posType = "center"})
      .blank()
      .comment("description panel")
      .message(AnimeMessageAbs{.frameStart = descVis.name(),
                               .x = kDescX,
                               .y = kDescLineY,
                               .fontW = kDescFontW,
                               .fontH = kDescFontH,
                               .priority = kPanelTextPri,
                               .r = kDescGray,
                               .g = kDescGray,
                               .b = kDescGray,
                               .contentVar = rowDesc.name(),
                               .fontWExpr = rowDescFontW.name()})
      .comment(kColsWindow)
      .window(AnimeWindow{.frameStart = descVis.name(),
                          .x = kPanelLeftX,
                          .y = kDescPanelY,
                          .w = kPanelRightX - kPanelLeftX,
                          .h = kDescPanelH,
                          .priority = kPanelPri,
                          .wndTypeVar = nullptr,
                          .wndTypeLiteral = kWndBtnOff,
                          .alpha = kPanelAlpha})
      .blank()
      .comment("divider between the left column and the page area")
      .comment(kColsFrame)
      .frame(AnimeFrame{.frameStart = "start",
                        .x = kSideDividerX,
                        .y = kSideDividerY,
                        .w = kRuleH,
                        .h = kSideDividerH,
                        .priority = kPanelRulePri,
                        .alphaRef = kPanelRuleAlpha})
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
                                     .x = kFooterStartX,
                                     .y = kFooterIconY,
                                     .w = kFooterIconSize,
                                     .h = kFooterIconSize,
                                     .priority = 0,
                                     .alpha = 255,
                                     .uv = {},
                                     .file = kHelpSheetTex,
                                     .helpUv = &f.cap.uv},
                         f.cap.posVar, f.xVar);
  b.blank();

  b.comment("footer labels").comment(kColsMessage);
  for (const auto &f : kFooter) {
    const std::string labelX =
        std::format("{}+{}", f.xVar, kFooterStartX + kFooterLabelStep);
    b.message(AnimeMessageAbs{.frameStart = f.visVar,
                              .x = kFooterStartX + kFooterLabelStep,
                              .y = kFooterLabelY,
                              .fontW = kFooterFontW,
                              .fontH = kFooterFontH,
                              .contentVar = f.labelVar,
                              .xExpr = labelX.c_str()});
  }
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

void VersionFootnote::Reset() {
  task_ = D2AnimeTask();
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
