/**
 * @file    engine/menus/config_layout.h
 * @brief       Config menu layout definitions using AnimeLayout DSL.
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */
#pragma once

#include "engine/menus/settings_model.h"
#include "engine/d2anime/d2anime.h"
#include "engine/input/binding_registry.h"

#include <iterator>
#include <type_traits>

#include <rex/types.h>

namespace bd::engine {

// The config menu borrows the camp settings menu's icon and slider bar sheets.
// A tex path is resolved relative to the CSV that names it, so our CSVs (served
// at d2anime\modmgr) cannot reach them as 'res\...'. The leading ':' is the
// engine's own disc root escape, used the same way by the game's
// d2anime\camp\top\M_top_cfg.csv to reach d2anime\camp\cfg\res. Extension is
// implied, as everywhere else.
inline constexpr const char *kMarkConfigTex =
    ":d2anime\\camp\\cfg\\res\\mark_config";
inline constexpr const char *kBarConfig01Tex =
    ":d2anime\\camp\\cfg\\res\\bar_config01";
inline constexpr const char *kBarConfig02Tex =
    ":d2anime\\camp\\cfg\\res\\bar_config02";
inline constexpr const char *kSlideConfigTex =
    ":d2anime\\camp\\cfg\\res\\slide_config";

// Sidebar row pitch. AnimeMenu_CalcItemPosition derives the stride from this
// height and the row count, so it has to track kSectionCount or every row
// re-spaces.
inline constexpr int kSectionRowH = 40;
inline constexpr int kSectionRowGap = 6;
// The sidebar's place and width, which the Extras side list and the binding
// screen's jump entries share.
inline constexpr int kSideListX = 115, kSideListW = 150;
// The window type of the selected entry of a list.
inline constexpr const char *kWndFrame = "FRAME01";

// The content band runs between the game's own header and footer rules
// (d2anime\L_hdr.csv at y 95, d2anime\L_ftr.csv at y 617). The lists start
// under the breadcrumb, and the description panel's notes end above the
// footer rule.
inline constexpr int kConfigListX = 325, kConfigListY = 134,
                     kConfigRowH = 45;
inline constexpr int kHeaderRuleY = 95;
inline constexpr int kFooterRuleY = 617;
inline constexpr int kRuleH = 2;
inline constexpr int kRowTemplateX = 110, kRowTemplateY = 121;

// Sidebar button template (l_modmgr_section.csv). The cell fills the sidebar
// row exactly: a shorter window leaves the engine cursor frame hanging past the
// button edge, and a taller one overlaps the row below. The narrower cell (vs
// the content column) is what keeps the content list's selection cursor from
// bouncing into the sidebar.
class SectionTemplate : public RowTemplate {
public:
  SectionTemplate();

protected:
  AnimeWindow rowWindow() const override;
  AnimeMessage rowLabel() const override;
};

// Per-option variable names of a settings row. The CSV declares them and
// ConfigMenu::RefreshSettingsVisuals writes them every frame, and nothing
// checks that the two spellings agree, so both sides read this one table.
struct SettingOptVars {
  const char *vis, *name, *wnd, *dim, *fontW;
};

#define BD_SETTING_OPT_VARS(n)                                                 \
  {"Opt" #n "Vis", "Opt" #n "Name", "Opt" #n "Wnd", "Opt" #n "Dim",           \
   "Opt" #n "FW"}
inline constexpr SettingOptVars kSettingOptVars[] = {
    BD_SETTING_OPT_VARS(0), BD_SETTING_OPT_VARS(1), BD_SETTING_OPT_VARS(2),
    BD_SETTING_OPT_VARS(3), BD_SETTING_OPT_VARS(4)};
#undef BD_SETTING_OPT_VARS

// Row height of a settings page, the gap the engine spreads between rows,
// and the rows a page shows before it scrolls. Section titles take a row
// each. AnimeMenu_CalcItemPosition spaces rows over the list's height, so a
// list rows high is rows * kSettingRowH plus a gap between each two.
inline constexpr int kSettingRowH = 40;
inline constexpr int kSettingRowGap = 1;
inline constexpr size_t kSettingsRowsInView = 10;
constexpr int SettingsListH(int rows) {
  return rows * kSettingRowH + (rows - 1) * kSettingRowGap;
}

// Width of a full-width page list and its rows.
inline constexpr int kSettingsPageW = 920;

// The engine's scrollbar draws 15 past a list's extent and 10 wide.
inline constexpr int kListScrollbarReach = 25;

// The Extras lists and their detail stand in panels of the game's BTN01_OF
// window, the bordered window the camp item screen draws a party member in
// (d2anime\camp\itm\L_itm_chawin02.csv), at its alpha of 128. Every panel
// shares one outer box, from a list's left edge less the inset to the
// settings page's right edge plus it, and from the list top to a gap above
// the footer rule.
inline constexpr int kPanelInset = 8;
inline constexpr int kPanelBottomGap = 6;
inline constexpr int kPanelLeftX = kConfigListX - kPanelInset;
inline constexpr int kPanelRightX =
    kConfigListX + kSettingsPageW + kPanelInset;
inline constexpr int kPanelTopY = kConfigListY;
inline constexpr int kPanelBottomY = kFooterRuleY - kPanelBottomGap;
inline constexpr int kSideListRightX = kSideListX + kSideListW;
// The column divider follows the game's own camp screens, as in
// camp/mgc/L_mgc.csv. It sits 26 px after one column and 24 px before the
// next, from 13 px under the header rule down to the footer rule.
inline constexpr int kColumnGapBefore = 26, kColumnGapAfter = 24;
inline constexpr int kColumnDividerTopGap = 13;
inline constexpr int kSideDividerX = kSideListRightX + kColumnGapBefore;
inline constexpr int kSideDividerY =
    kHeaderRuleY + kRuleH + kColumnDividerTopGap;
inline constexpr int kSideDividerH = kFooterRuleY - kSideDividerY;
static_assert(kSideDividerX + kRuleH + kColumnGapAfter == kPanelLeftX);
inline constexpr int kPanelAlpha = 128;
// The space between a panel's border and its caption, and between two panels
// side by side.
inline constexpr int kPanelPadY = 10;
inline constexpr int kPanelGap = 12;
// The selected row's frame draws past its cell by about this much.
inline constexpr int kRowFrameOverhang = 3;

// Settings row template (l_modmgr_setting.csv), modeled on BD's camp config
// (d2anime\camp\cfg\L_cfg01.csv): a left label plus one of a horizontal strip
// of value buttons, a fill bar slider (continuous or stepped over discrete
// options), or a single action button. Rows end in a thin camp-style divider
// line. Every value element is driven per-row by
// ConfigMenu::RefreshSettingsVisuals through the item var bag, and the engine
// drives WndType for the full-row cursor highlight.
class SettingItemTemplate : public RowTemplate {
public:
  SettingItemTemplate()
      : RowTemplate(kRowTemplateX, kRowTemplateY, kSettingsPageW,
                    kSettingRowH) {}

  static constexpr int kMaxOpts = static_cast<int>(std::size(kSettingOptVars));

  // Slider fill width spans [0, kSliderWidth], set by RefreshSettingsVisuals.
  // Stock game uses 300px max fill inside a 306px track.
  static constexpr int kSliderWidth = 300;

  // Font widths of the label and the value text. RefreshSettingsVisuals
  // narrows a text wider than its cell through LblFW, the option FW vars and
  // SldValFW.
  static constexpr int kLabelFontW = 20;
  static constexpr int kLabelFontH = 26;
  static constexpr int kValueFontW = 18;
  static constexpr int kValueFontH = 23;

  // Which value button a row-local x hits, or -1 for the gaps between them
  // and the label to their left. Hit testing reads the same constants the
  // row is drawn from, so a click cannot fall outside the art.
  static int ButtonAt(f32 x, int optCount);

  // Where a row-local x sits along the slider track, 0 at the empty end and 1
  // at the full one. False when a click is off the track.
  static bool SliderFractionAt(f32 x, bool dragging, double &fraction);

protected:
  void declareVars(CsvBuilder &b) override;
  AnimeWindow rowWindow() const override;
  AnimeMessage rowLabel() const override;
  void buildValue(CsvBuilder &b) override;

private:
  // The divider under a row, which the highlight spans too.
  static constexpr int kDividerX = 4;
  static constexpr int kRowContentW = 930;
  static constexpr int kBtnX0 = 340, kBtnStride = 118, kBtnW = 113;
  static constexpr int kBtnH = 32, kBtnY = (kSettingRowH - kBtnH) / 2;
  static constexpr int kSldX = 340, kSldW = 400, kSldH = 32;
  static constexpr int kSldY = (kSettingRowH - kSldH) / 2;
  // The thumb art's own size, and how far below the track top it rests.
  static constexpr int kThumbSize = 32, kThumbDropY = 5;
  static constexpr int kTrackX = kSldX + 46;
  static constexpr int kTrackW = 306;
  // The fill starts this far inside the track art.
  static constexpr int kFillInsetX = 2;
  // Screen x of the thumb on an empty track. A d2anime expression takes one
  // operation, so the thumb's x adds its travel to an absolute x rather than
  // to the row's.
  static constexpr int kThumbX = 708;
  static constexpr int kLabelX = 24;
  static constexpr int kSldValX = kSldX + kSldW + 18;
  static constexpr int kTextMargin = 8;

public:
  // The width each text has before its font narrows.
  static constexpr int kLabelCellW = kBtnX0 - kLabelX - kTextMargin;
  static constexpr int kButtonCellW = kBtnW - kTextMargin;
  static constexpr int kSliderValueCellW =
      kRowContentW - kSldValX - kTextMargin;
};

// A list inside Extras stands in the left panel under a caption row and a
// rule, with rows at a settings row's height, and the detail of the selected
// row in the right panel.
inline constexpr int kExtrasCaptionFontW = 15, kExtrasCaptionFontH = 19;
inline constexpr int kCaptionRuleGap = 5;
inline constexpr int kExtrasCaptionY = kPanelTopY + kPanelPadY;
inline constexpr int kExtrasCaptionRuleY =
    kExtrasCaptionY + kExtrasCaptionFontH + kCaptionRuleGap;
inline constexpr int kExtrasListY =
    kExtrasCaptionRuleY + kRuleH + kCaptionRuleGap;
inline constexpr int kExtrasListW = 570;
inline constexpr int kExtrasRowsInView =
    (kPanelBottomY - kPanelPadY - kRowFrameOverhang - kExtrasListY +
     kSettingRowGap) /
    (kSettingRowH + kSettingRowGap);
static_assert(kExtrasListY + SettingsListH(kExtrasRowsInView) +
                  kRowFrameOverhang <=
              kPanelBottomY - kPanelPadY);
inline constexpr int kExtrasListPanelW =
    kExtrasListW + kListScrollbarReach + 2 * kPanelInset;
inline constexpr int kExtrasDetailX =
    kPanelLeftX + kExtrasListPanelW + kPanelGap;
inline constexpr int kExtrasDetailY = kPanelTopY;
inline constexpr int kExtrasDetailW = kPanelRightX - kExtrasDetailX;
inline constexpr int kExtrasDetailH = kPanelBottomY - kPanelTopY;

// The columns right of a list row's name hold two values and the row's
// state, centered in cells of these widths.
inline constexpr int kTableColumns = 3;
inline constexpr int kTablePad = 14;
inline constexpr int kTableColW[kTableColumns] = {90, 110, 130};
inline constexpr int kTableColCenter[kTableColumns] = {
    kExtrasListW - kTablePad - kTableColW[2] - kTableColW[1] -
        kTableColW[0] / 2,
    kExtrasListW - kTablePad - kTableColW[2] - kTableColW[1] / 2,
    kExtrasListW - kTablePad - kTableColW[2] / 2};
inline constexpr int kTableStateColumn = kTableColumns - 1;
// The on and off light of the state column.
inline constexpr int kTableLightSize = 28;
inline constexpr const char *kTableColVars[kTableColumns] = {"Col0", "Col1",
                                                             "Col2"};
inline constexpr const char *kTableStateColorVar = "StCol";
inline constexpr const char *kTableLabelFontWVar = "LblFW";
// A row of a list that holds a section title in its place, as a settings
// page's list does.
inline constexpr const char *kTableRowVisVar = "RowVis";
inline constexpr const char *kTableHdrVisVar = "HdrVis";
inline constexpr const char *kTableHdrVar = "Hdr";
inline constexpr int kTableLabelX = kTablePad;
inline constexpr int kTableLabelCellW =
    kTableColCenter[0] - kTableColW[0] / 2 - kTableLabelX;

// A row of a list inside Extras (l_modmgr_table.csv). The name takes the
// toggle color, so a disabled entry dims, and the state column its own. A
// section title takes the place of a row the host hides through RowVis.
class TableItemTemplate : public ToggleRowTemplate {
public:
  TableItemTemplate();

protected:
  void declareVars(CsvBuilder &b) override;
  AnimeWindow rowWindow() const override;
  AnimeMessage rowLabel() const override;
  void buildValue(CsvBuilder &b) override;
};

// A row of the achievement list inside Extras (l_modmgr_achv.csv). A table
// row with the achievement's icon before its name, the gamerscore in the
// middle column and the unlocked light in the state column.
class AchievementTableTemplate : public TableItemTemplate {
public:
  static constexpr int kIconSize = 32, kIconGap = 8;
  static constexpr int kLabelX = kTableLabelX + kIconSize + kIconGap;
  static constexpr int kScoreColumn = 1;
  static constexpr int kLabelCellW = kTableColCenter[kScoreColumn] -
                                     kTableColW[kScoreColumn] / 2 - kLabelX;
  static constexpr double kIconAlpha = 255.0, kIconDimAlpha = 96.0;

  // The row's cell in the icon atlas, zero until the host picks one, which is
  // the atlas's empty cell.
  static constexpr const char *kIconUVVars[] = {"IconU0", "IconV0", "IconU1",
                                                "IconV1"};
  static constexpr const char *kIconAlphaVar = "IconAlpha";
  FloatV iconU0{kIconUVVars[0], 0.0};
  FloatV iconV0{kIconUVVars[1], 0.0};
  FloatV iconU1{kIconUVVars[2], 0.0};
  FloatV iconV1{kIconUVVars[3], 0.0};
  FloatV iconAlpha{kIconAlphaVar, kIconAlpha};

protected:
  void declareVars(CsvBuilder &b) override;
  AnimeMessage rowLabel() const override;
  void buildValue(CsvBuilder &b) override;
};

// Shown in place of an empty list inside Extras (l_modmgr_nodata.csv).
class NodataTemplate : public RowTemplate {
public:
  NodataTemplate()
      : RowTemplate(kRowTemplateX, kRowTemplateY, kExtrasListW, kConfigRowH) {}

protected:
  bool hasWindow() const override { return false; }
  AnimeMessage rowLabel() const override;
};

// The detail panel beside a list inside Extras has three sections split by
// rules. The selected row's name takes up to two lines, its description runs
// down the panel, and up to three lines of facts sit at the bottom.
inline constexpr int kPanelPad = 14;
inline constexpr int kPanelSectionGap = 8;
inline constexpr int kPanelHeadFontW = 18, kPanelHeadFontH = 23;
inline constexpr int kPanelHeadPitch = 26;
inline constexpr int kPanelHeadLines = 2;
inline constexpr int kPanelTextFontW = 17, kPanelTextFontH = 21;
inline constexpr int kPanelTextPitch = 25;
inline constexpr int kPanelInfoFontW = 16, kPanelInfoFontH = 20;
inline constexpr int kPanelInfoPitch = 24;
inline constexpr int kPanelInfoLines = 3;
inline constexpr int kPanelTextX = kExtrasDetailX + kPanelPad;
inline constexpr int kPanelTextW = kExtrasDetailW - 2 * kPanelPad;
inline constexpr int kPanelHeadY = kExtrasDetailY + kPanelPad;
inline constexpr int kPanelHeadRuleY =
    kPanelHeadY + (kPanelHeadLines - 1) * kPanelHeadPitch + kPanelHeadFontH +
    kPanelSectionGap;
inline constexpr int kPanelDescY = kPanelHeadRuleY + kRuleH + kPanelSectionGap;
inline constexpr int kPanelInfoY =
    kExtrasDetailY + kExtrasDetailH - kPanelPad -
    (kPanelInfoLines - 1) * kPanelInfoPitch - kPanelInfoFontH;
inline constexpr int kPanelInfoRuleY = kPanelInfoY - kPanelSectionGap - kRuleH;
// The description lines that fit above the facts when the description starts
// shift pixels lower.
inline constexpr int PanelDescLines(int shift) {
  return (kPanelInfoRuleY - kPanelSectionGap - kPanelDescY - shift -
          kPanelTextFontH) /
             kPanelTextPitch +
         1;
}

class DetailPaneTemplate : public AnimeLayout {
public:
  FloatV start{"start", 1.0};
  FloatV alpha{"alpha", 255.0};
  StringV headLines[kPanelHeadLines]{{"Head0", ""}, {"Head1", ""}};
  FloatV headFontW[kPanelHeadLines]{{"HeadFW0", kPanelHeadFontW},
                                    {"HeadFW1", kPanelHeadFontW}};
  StringV descLines[12]{{"Desc0", ""},  {"Desc1", ""},  {"Desc2", ""},
                        {"Desc3", ""},  {"Desc4", ""},  {"Desc5", ""},
                        {"Desc6", ""},  {"Desc7", ""},  {"Desc8", ""},
                        {"Desc9", ""},  {"Desc10", ""}, {"Desc11", ""}};
  StringV infoLines[kPanelInfoLines]{{"Info0", ""}, {"Info1", ""},
                                     {"Info2", ""}};
  static constexpr int kDescLines =
      static_cast<int>(std::extent_v<decltype(descLines)>);
  static_assert(kDescLines <= PanelDescLines(0));

protected:
  // The name, the rules, the description and the facts. A non-null shiftVar
  // names a float the host sets to move the description below an image.
  void EmitPane(CsvBuilder &b, const char *shiftVar);
};

// The DLC panel, which the pack, achievement and language lists share. A
// language lists its features in the description's place, each beside the
// light of a list row's state column, lit when installed.
class DlcDetailTemplate : public DetailPaneTemplate {
public:
  static constexpr const char *kFeatureNameVars[] = {"FeatName0", "FeatName1"};
  static constexpr const char *kFeatureOnVars[] = {"FeatOn0", "FeatOn1"};
  static constexpr const char *kFeatureOffVars[] = {"FeatOff0", "FeatOff1"};
  static constexpr int kFeatureCount =
      static_cast<int>(std::size(kFeatureNameVars));
  // A feature's line, its light and then its name.
  static constexpr int kFeatureGap = 8, kFeaturePad = 4;
  static constexpr int kFeaturePitch = kTableLightSize + kFeaturePad;
  // A language install's progress, under the features.
  static constexpr const char *kProgressVar = "Progress";
  static constexpr int kProgressY =
      kPanelDescY + kFeatureCount * kFeaturePitch + kPanelSectionGap;
  static_assert(kProgressY + kPanelTextFontH <= kPanelInfoRuleY);

  void build(CsvBuilder &b) override;
};

// The mod panel (l_modmgr_detail.csv), with the mod's preview image under its
// name when it has one.
class DetailTemplate : public DetailPaneTemplate {
public:
  FloatV hasPreview{"HasPreview", -1.0};
  StringV previewFile{"PreviewFile", kMarkConfigTex};
  FloatV descDrop{"DescDrop", 0.0};

  // The stock 380 by 200 preview scaled to the panel's text width.
  static constexpr int kPreviewW = kPanelTextW;
  static constexpr int kPreviewH = kPreviewW * 200 / 380;
  static constexpr int kPreviewDrop = kPreviewH + kPanelSectionGap;
  static constexpr int kDescLinesWithPreview = PanelDescLines(kPreviewDrop);
  static_assert(kDescLinesWithPreview > 0);

  void build(CsvBuilder &b) override;
};

inline constexpr int kScreenW = 1280;
inline constexpr int kScreenH = 720;

// The build's version in small dim text in the bottom right corner of the camp
// menu and the Config page. The title screen draws the same text in its own
// row style.
class VersionFootnote final : public AnimeLayout {
public:
  VersionFootnote();

  static constexpr int kMargin = 12;
  static constexpr int kFontW = 14, kFontH = 18;

  static const char *Text();

  StringV text{"VerNote", ""};

  // The text's variable and message rows, registered with owner so its
  // SyncVars writes the text.
  void Emit(AnimeLayout &owner, CsvBuilder &b);

  void build(CsvBuilder &b) override { Emit(*this, b); }

  // Loads the footnote as a child of parent, hidden until Show.
  void Load(const Task &parent);

  // Callable only while the parent passed to Load lives.
  void Show(bool show);

  // After the title unloaded. Releases the task handle without killing it.
  void Reset();

private:
  D2AnimeTask task_;
  bool played_ = false;
};

inline constexpr int kFooterBandY = kFooterRuleY + kRuleH;
inline constexpr int kFooterIconY = 639;
inline constexpr int kFooterIconSize = 64;
inline constexpr int kFooterLabelY = 654;
inline constexpr int kFooterFontW = 27;
inline constexpr int kFooterFontH = 30;
// The prompts run left to right from one start, each label a fixed step
// right of its icon and the next icon a gap past the label's end. The gap
// narrows to the floor before the last label reaches the version footnote.
inline constexpr int kFooterStartX = 115;
inline constexpr int kFooterLabelStep = 45;
inline constexpr int kFooterGap = 40, kFooterMinGap = 16;
inline constexpr int kFooterFootnoteGap = 24;

inline constexpr int kKeybindHintX = kScreenW / 2;
inline constexpr int kKeybindHintFontW = 15;
inline constexpr int kKeybindHintFontH = 19;
inline constexpr int kKeybindNoticeY =
    kFooterBandY + (kFooterIconY - kFooterBandY - kKeybindHintFontH) / 2;
inline constexpr int kKeybindCaptureY =
    kFooterBandY + (kScreenH - kFooterBandY - kKeybindHintFontH) / 2;
static_assert(kKeybindNoticeY >= kFooterBandY);
static_assert(kKeybindNoticeY + kKeybindHintFontH <= kFooterIconY);
static_assert(kKeybindCaptureY + kKeybindHintFontH <= kScreenH);

// The binding screen puts its jump entries in the sidebar's place and look,
// and one list of every section in the panel of the Extras screens, under a
// caption row and its rule, at a settings page's row size.
inline constexpr int kKeybindListX = kConfigListX;
inline constexpr int kKeybindListW =
    kPanelRightX - kPanelInset - kListScrollbarReach - kKeybindListX;

// The breadcrumb under the header rule shows the parent page and the
// separator dimmed, then the screen on show. The engine reads '>' in message
// text as a control code (AnimeText_ReadToken), so the separator is a slash.
inline constexpr int kCrumbX = kConfigListX;
inline constexpr int kCrumbTopGap = 3;
inline constexpr int kCrumbY = kHeaderRuleY + kRuleH + kCrumbTopGap;
inline constexpr int kCrumbFontW = 22, kCrumbFontH = 28;
// Between a part and the separator.
inline constexpr int kCrumbSpace = 12;
static_assert(kCrumbY + kCrumbFontH < kConfigListY);

// The details header, right-aligned over the panel on the breadcrumb's
// baseline.
inline constexpr int kDetailsHeaderFontW = 18, kDetailsHeaderFontH = 22;
inline constexpr int kDetailsHeaderY =
    kCrumbY + kCrumbFontH - kDetailsHeaderFontH;

// The Action, Keyboard and Controller captions over the list.
inline constexpr int kKeybindCaptionY = kExtrasCaptionY;
inline constexpr int kKeybindCaptionFontW = 15, kKeybindCaptionFontH = 19;
inline constexpr int kKeybindListY = kExtrasListY;
inline constexpr int kKeybindRowH = kSettingRowH;
inline constexpr int kKeybindRowsInView = kExtrasRowsInView;
inline constexpr int kKeybindListH = SettingsListH(kKeybindRowsInView);

constexpr int KeybindGroupY(int group) {
  return kConfigListY + group * (kSectionRowH + kSectionRowGap);
}

struct FooterCap {
  const char *posVar;
  HelpUv uv;
};

// The template variables of one binding cell on a row, in chip order, the
// keyboard's two and then the controller's.
struct KeybindSlotVars {
  const char *comment;
  const char *wndVar, *textVar;
  const char *colorVar;
  ColorFields colorFields;
  const char *capVar;
  const char *uvVar;
  HelpUv uvFields;
  const char *pairVar;
  const char *modUvVar;
  HelpUv modUvFields;
  const char *padCapVar;
  const char *padUvVar;
  HelpUv padUvFields;
};

inline constexpr KeybindSlotVars kKeybindSlotVars[] = {
    {"primary binding", "KeyWnd", "Key", BD_COLOR_VAR("KeyCol"), "KeyCap",
     BD_UV_VAR("KeyUv"), "KeyPair", BD_UV_VAR("KeyModUv"), "PadCap",
     BD_UV_VAR("PadUv")},
    {"secondary binding", "KeyWnd2", "Key2", BD_COLOR_VAR("KeyCol2"),
     "KeyCap2", BD_UV_VAR("KeyUv2"), "KeyPair2", BD_UV_VAR("KeyModUv2"),
     "PadCap2", BD_UV_VAR("PadUv2")},
    {"controller binding", "KeyWnd3", "Key3", BD_COLOR_VAR("KeyCol3"),
     "KeyCap3", BD_UV_VAR("KeyUv3"), "KeyPair3", BD_UV_VAR("KeyModUv3"),
     "PadCap3", BD_UV_VAR("PadUv3")},
};
static_assert(static_cast<int>(std::size(kKeybindSlotVars)) ==
              kBindChipCount);

class KeybindItemTemplate : public RowTemplate {
public:
  KeybindItemTemplate()
      : RowTemplate(kRowTemplateX, kRowTemplateY, kKeybindListW,
                    kKeybindRowH) {}

  static constexpr int kChipW = 170;
  static constexpr int kChipGap = 8;
  // The wider gap between the keyboard cells and the controller cells.
  static constexpr int kDeviceGap = 24;
  static constexpr int kRowPad = 8;
  static constexpr int kChipsX =
      kKeybindListW - kRowPad - kBindChipCount * kChipW -
      (kBindChipCount - kBindDeviceCount) * kChipGap -
      (kBindDeviceCount - 1) * kDeviceGap;

  // The label's inset, and the width it has before its font narrows.
  static constexpr int kLabelX = 14;
  static constexpr int kLabelCellW = kChipsX - kLabelX - kChipGap;

  // Row-local left edge of the binding cell of a chip.
  static constexpr int ChipX(int chip) {
    const int device = BindEntry::DeviceOf(chip);
    return kChipsX + chip * kChipW + (chip - device) * kChipGap +
           device * kDeviceGap;
  }

  // Which chip a row-local x hits, or -1.
  static int ChipAt(f32 x);

protected:
  void declareVars(CsvBuilder &b) override;
  AnimeWindow rowWindow() const override;
  AnimeMessage rowLabel() const override;
  void buildValue(CsvBuilder &b) override;
};

// Main three-panel config menu (l_modmgr.csv).
class ConfigLayout : public AnimeLayout {
public:
  ConfigLayout();

  // The camp Config screen's own animated header icon, borrowed whole. A panel
  // path resolves relative to the CSV naming it, so this takes the engine's
  // disc root escape the same way kMarkConfigTex does.
  AnimePanel cfgIcon{.name = "cfg_icon",
                     .csvFile = ":d2anime\\camp\\cfg\\L_cfg_icon.csv",
                     .loop = 1};
  AnimePanel detail{"detail", "l_modmgr_detail.csv"};
  AnimePanel dlcDetail{"dlcdetail", "l_modmgr_dlcdetail.csv"};

  FloatV start{"start", 1.0};
  FloatV alpha{"alpha", 255.0};
  StringV title{"Title", "re:Blue Configuration"};
  // The page and the screen below it, over the list. The screen part starts
  // where the host measured the separator to end.
  StringV crumbParent{"CrumbParent", ""};
  StringV crumbSep{"CrumbSep", ""};
  FloatV crumbSepX{"CrumbSepX", 0.0};
  StringV crumbScreen{"CrumbScreen", ""};
  FloatV crumbScreenX{"CrumbScreenX", 0.0};
  StringV hdrDetails{"HdrDetails", ""};
  StringV ftrA{"FtrA", ""};
  StringV ftrB{"FtrB", ""};
  StringV ftrY{"FtrY", ""};
  StringV ftrX{"FtrX", ""};
  StringV ftrBack{"FtrBack", ""};
  FloatV ftrAVis{"FtrAVis", 1.0};
  FloatV ftrBVis{"FtrBVis", 1.0};
  FloatV ftrXVis{"FtrXVis", -1.0};
  FloatV ftrYVis{"FtrYVis", -1.0};
  FloatV ftrBackVis{"FtrBackVis", -1.0};
  // Each prompt's distance right of kFooterStartX, set by ConfigMenu.
  FloatV ftrAX{"FtrAX", 0.0};
  FloatV ftrBX{"FtrBX", 0.0};
  FloatV ftrXX{"FtrXX", 0.0};
  FloatV ftrYX{"FtrYX", 0.0};
  FloatV ftrBackX{"FtrBackX", 0.0};

  // Footer caps in per-layout element vars (see PromptGlyph). This layout is
  // on screen while the binding screen rebinds the keys its caps show, so a
  // uv. reference would go stale. ConfigMenu rewrites these on every glyph
  // generation.
  static constexpr FooterCap kFooterGlyphs[] = {
      {BD_UV_VAR("FtrAUv")},
      {BD_UV_VAR("FtrBUv")},
      {BD_UV_VAR("FtrXUv")},
      {BD_UV_VAR("FtrYUv")},
      {BD_UV_VAR("FtrBackUv")},
  };
  // The restart line at the right of the description panel, in the yellow of
  // restart-bound labels, shown while the selected row is one.
  FloatV restartVis{"RestartVis", -1.0};
  StringV restartNote{"RestartNote", ""};

  // The description panel under a settings list, in the panel art of the
  // Extras screens. The selected row's description takes one line, narrowed to
  // fit, over the restart and pending line. It stands clear of the selected
  // row's frame on the last row in view.
  FloatV descVis{"DescVis", -1.0};
  StringV rowDesc{"RowDesc", ""};
  FloatV rowDescFontW{"RowDescFW", kDescFontW};
  // How many values the page holds, at the left of the notes line.
  FloatV pendingVis{"PendingVis", -1.0};
  StringV pendingNote{"PendingNote", ""};
  // One line in the footer band under a popup, such as the display countdown.
  FloatV promptNoteVis{"PromptNoteVis", -1.0};
  StringV promptNote{"PromptNote", ""};

  static constexpr int kDescGap = 6;
  static constexpr int kDescPanelY =
      kConfigListY + SettingsListH(static_cast<int>(kSettingsRowsInView)) +
      kRowFrameOverhang + kDescGap;
  static constexpr int kDescPanelH = kPanelBottomY - kDescPanelY;
  static constexpr int kDescPad = 6;
  static constexpr int kDescInset = 12;
  static constexpr int kDescFontW = 17, kDescFontH = 21;
  static constexpr int kDescLineGap = 3;
  static constexpr int kDescLineY = kDescPanelY + kDescPad;
  static constexpr int kDescNoteFontW = 15, kDescNoteFontH = 19;
  static constexpr int kDescNoteY = kDescLineY + kDescFontH + kDescLineGap;
  static constexpr int kDescX = kPanelLeftX + kDescInset;
  static constexpr int kDescW = kPanelRightX - kPanelLeftX - 2 * kDescInset;
  static constexpr int kDescNoteRightX = kPanelRightX - kDescInset;
  static_assert(kDescNoteY + kDescNoteFontH + kDescPad <= kPanelBottomY);

  VersionFootnote footnote;

  StringV kbHint{"KbHint", ""};
  StringV kbNotice{"KbNotice", ""};
  FloatV kbChromeVis{"KbChromeVis", -1.0};

  StringV kbGroupLabel[kBindGroupCount]{
      {"KbGrp0", ""}, {"KbGrp1", ""}, {"KbGrp2", ""}};
  StringV kbGroupWnd[kBindGroupCount]{{"KbGrpWnd0", kWndBtnOff},
                                      {"KbGrpWnd1", kWndBtnOff},
                                      {"KbGrpWnd2", kWndBtnOff}};
  StringV kbCaptionAction{"KbCapAction", ""};
  StringV kbCaptionDevice[kBindDeviceCount]{{"KbCapKeyboard", ""},
                                            {"KbCapController", ""}};

  static int BindGroupAt(f32 x, f32 y);

  // Sections shown in the sidebar, in cursor order, one per SettingsPage.
  static constexpr const char *kSectionKeys[] = {
      "settings.page.game",     "settings.page.ui",
      "settings.page.video",    "settings.page.audio",
      "settings.page.controls", "settings.page.extras"};
  // Every section the title screen offers. A surface that shows fewer takes a
  // prefix of this, so Extras comes last.
  static constexpr int kSectionCount =
      static_cast<int>(std::size(kSectionKeys));
  static_assert(kSectionCount == kSettingsPageCount);
  static constexpr int kInGameSectionCount =
      static_cast<int>(SettingsPage::Extras);

  // Engine names of the per-page settings menus, indexed by SettingsPage.
  static constexpr const char *kSettingsListNames[kSettingsPageCount] = {
      "GameList",  "UIList",       "VideoList",
      "AudioList", "ControlsList", "ExtrasList"};

  static constexpr int kSectionMenuH =
      kSectionCount * kSectionRowH + (kSectionCount - 1) * kSectionRowGap;

  // The entries of the Extras side list, in cursor order, which takes the
  // sidebar's place once Extras is entered.
  static constexpr const char *kExtrasKeys[] = {
      "menu.header.mods", "menu.header.addons", "menu.header.achievements",
      "menu.header.languages"};
  static constexpr int kExtrasCount = static_cast<int>(std::size(kExtrasKeys));

  // The Extras overview beside the sidebar while Extras is highlighted on it,
  // one tile per Extras entry, two to a row, each with a live count and a
  // second line under it.
  FloatV extrasVis{"ExtrasVis", -1.0};
  StringV extrasName[kExtrasCount]{
      {"XtName0", ""}, {"XtName1", ""}, {"XtName2", ""}, {"XtName3", ""}};
  StringV extrasCount[kExtrasCount]{
      {"XtCount0", ""}, {"XtCount1", ""}, {"XtCount2", ""}, {"XtCount3", ""}};
  StringV extrasNote[kExtrasCount]{
      {"XtNote0", ""}, {"XtNote1", ""}, {"XtNote2", ""}, {"XtNote3", ""}};

  // The tiles fill the panels' outer box.
  static constexpr int kTileCols = 2;
  static constexpr int kTileRows = (kExtrasCount + kTileCols - 1) / kTileCols;
  static constexpr int kTileGap = kPanelGap;
  static constexpr int kTileW =
      (kPanelRightX - kPanelLeftX - (kTileCols - 1) * kTileGap) / kTileCols;
  static constexpr int kTileH =
      (kPanelBottomY - kPanelTopY - (kTileRows - 1) * kTileGap) / kTileRows;
  static constexpr int kTilePadX = 20, kTilePadY = 14, kTileLineGap = 6;
  static constexpr int kTileNameFontW = 25, kTileNameFontH = 32;
  static constexpr int kTileCountFontW = 19, kTileCountFontH = 24;
  static constexpr int kTileNoteFontW = 17, kTileNoteFontH = 21;
  static_assert(kTilePadY + kTileNameFontH + kTileLineGap + kTileCountFontH +
                    kTileLineGap + kTileNoteFontH <=
                kTileH);
  static_assert(kPanelTopY + kTileRows * kTileH + (kTileRows - 1) * kTileGap <=
                kPanelBottomY);
  static constexpr int TileX(int tile) {
    return kPanelLeftX + (tile % kTileCols) * (kTileW + kTileGap);
  }
  static constexpr int TileY(int tile) {
    return kPanelTopY + (tile / kTileCols) * (kTileH + kTileGap);
  }

  // Sections this surface shows. Sizes the sidebar and bounds the
  // names PopulateNames writes.
  void SetSectionCount(int count);
  int SectionCount() const { return sectionCount_; }

  // True when reblue owns the whole screen, as on the title menu, and so draws
  // its own backdrop, header and the rule closing it. Hosted on the camp Config
  // task the game already owns that band, so this turns off rather than
  // stacking a second header over the game's own.
  void SetStandalone(bool standalone) { standalone_ = standalone; }

  // The cursor starts on the first row's center, so it follows the row height.
  static constexpr int kSectionMenuY = kConfigListY;
  AnimeMenuWidget sectionMenu{.name = "SltSection",
                              .x = kSideListX,
                              .y = kSectionMenuY,
                              .w = kSideListW,
                              .h = kSectionMenuH,
                              .priority = 3,
                              .startCurX = kSideListX - 5,
                              .startCurY = kSectionMenuY + kSectionRowH / 2,
                              .curDir = "RIGHT",
                              .itemW = kSideListW,
                              .itemH = kSectionRowH,
                              .itemAlpha = 128,
                              .itemOnType = kWndFrame,
                              .itemOffType = kWndBtnOff,
                              .rows = kSectionCount,
                              .cols = 1,
                              .defaultItem = kSectionCount,
                              .templateCSV = "l_modmgr_section.csv"};

  // Same place and rows as the sidebar, shown in its stead.
  AnimeMenuWidget extrasMenu{
      .name = "SltExtras",
      .x = sectionMenu.x,
      .y = kSectionMenuY,
      .w = sectionMenu.w,
      .h = kExtrasCount * kSectionRowH + (kExtrasCount - 1) * kSectionRowGap,
      .priority = sectionMenu.priority,
      .startCurX = sectionMenu.startCurX,
      .startCurY = sectionMenu.startCurY,
      .curDir = "RIGHT",
      .itemW = sectionMenu.itemW,
      .itemH = kSectionRowH,
      .itemAlpha = sectionMenu.itemAlpha,
      .itemOnType = kWndFrame,
      .itemOffType = kWndBtnOff,
      .rows = kExtrasCount,
      .cols = 1,
      .defaultItem = kExtrasCount,
      .templateCSV = "l_modmgr_section.csv"};

  static constexpr const char *kTableTemplate = "l_modmgr_table.csv";
  AnimeMenuWidget modList = TableList("ModList");
  // The official DLC and the content packs in one list.
  AnimeMenuWidget dlcList = TableList("DlcList");
  AnimeMenuWidget langList = TableList("LangList");

  // The list and detail panels of a list inside Extras.
  FloatV extrasPanelVis{"XtPanelVis", -1.0};

  // The caption row over a list inside Extras, with the name column's caption
  // and one per value column.
  FloatV captionVis{"CapVis", -1.0};
  StringV captionName{"CapName", ""};
  StringV captionCols[kTableColumns]{{"Cap0", ""}, {"Cap1", ""}, {"Cap2", ""}};

  // One list per settings page, beside the always-visible sidebar. Filled by
  // the constructor so the page names have a single spelling.
  AnimeMenuWidget settingsList[kSettingsPageCount]{};

  // Read-only achievement list, a list inside Extras with its own rows.
  static constexpr const char *kAchvTemplate = "l_modmgr_achv.csv";
  AnimeMenuWidget achvList = TableList("AchvList", kAchvTemplate);

  AnimeMenuWidget bindList = BindList("BindList");

  void SetModCount(size_t count);
  void SetContentCount(size_t count);
  void SetLanguageCount(size_t count);
  void SetAchievementCount(size_t count);
  void SetSettingsCounts(const size_t (&pageCounts)[kSettingsPageCount],
                         int bindEntries);

  void build(CsvBuilder &b) override;

private:
  // A scrolling list inside Extras, and the full-width list of a settings
  // page.
  static constexpr AnimeMenuWidget TableList(const char *name,
                                             const char *tpl = kTableTemplate);
  static constexpr AnimeMenuWidget PageList(const char *name, const char *tpl);
  static constexpr AnimeMenuWidget BindList(const char *name);

  int sectionCount_ = kSectionCount;
  bool standalone_ = true;

  // Shared by the lists inside Extras. An empty one swaps in the no-data
  // template rather than showing a bare frame.
  static void SetListCount(AnimeMenuWidget &list, size_t count);

  SysMesVars sysmes;
};

constexpr AnimeMenuWidget ConfigLayout::TableList(const char *name,
                                                  const char *tpl) {
  return {.name = name,
          .x = kConfigListX,
          .y = kExtrasListY,
          .w = kExtrasListW,
          .h = 0,
          .priority = 3,
          .startCurX = 320,
          .startCurY = kExtrasListY + kSettingRowH / 2,
          .curDir = "RIGHT",
          .itemW = kExtrasListW,
          .itemH = kSettingRowH,
          .itemAlpha = 128,
          .itemOnType = kWndFrame,
          .itemOffType = kWndBtnOff,
          .rows = 0,
          .cols = 1,
          .defaultItem = 0,
          .templateCSV = tpl};
}

constexpr AnimeMenuWidget ConfigLayout::PageList(const char *name,
                                                 const char *tpl) {
  return {.name = name,
          .x = kConfigListX,
          .y = kConfigListY,
          .w = kSettingsPageW,
          .h = 0,
          .priority = 3,
          .startCurX = 320,
          .startCurY = kConfigListY + kSettingRowH / 2,
          .curDir = "RIGHT",
          .itemW = kSettingsPageW,
          .itemH = kSettingRowH,
          .itemAlpha = 128,
          .itemOnType = kWndFrame,
          .itemOffType = "NOWINDOW",
          .rows = 0,
          .cols = 1,
          .defaultItem = 0,
          .templateCSV = tpl};
}

constexpr AnimeMenuWidget ConfigLayout::BindList(const char *name) {
  return {.name = name,
          .x = kKeybindListX,
          .y = kKeybindListY,
          .w = kKeybindListW,
          .h = kKeybindListH,
          .priority = 3,
          .startCurX = kKeybindListX - 5,
          .startCurY = kKeybindListY + kKeybindRowH / 2,
          .curDir = "RIGHT",
          .itemW = kKeybindListW,
          .itemH = kKeybindRowH,
          .itemAlpha = 128,
          .itemOnType = kWndFrame,
          .itemOffType = "NOWINDOW",
          .rows = kKeybindRowsInView,
          .cols = 1,
          .defaultItem = 0,
          .templateCSV = "l_modmgr_keybind.csv"};
}

} // namespace bd::engine
