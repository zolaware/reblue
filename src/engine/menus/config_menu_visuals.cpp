/**
 * @file    engine/menus/config_menu_visuals.cpp
 * @brief   ConfigMenu row visuals, detail panels and footer.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "engine/menus/config_menu.h"
#include "core/i18n.h"
#include "core/logging.h"
#include "engine/achievements/achievements.h"
#include "engine/d2anime/anime_mouse.h"
#include "engine/d2anime/d2anime.h"
#include "engine/input/binding_registry.h"
#include "engine/input/glyph_set.h"
#include "engine/menus/config_layout.h"
#include "engine/menus/config_menu_data.h"
#include "engine/menus/settings_model.h"
#include "engine/settings/game_options.h"
#include "core/cvar_table.h"
#include "engine/settings/settings.h"
#include "platform/platform.h"
#include "vfs/vfs.h"

#include <algorithm>
#include <format>
#include <vector>

#include <rex/string/text.h>
#include <rex/types.h>
#include <rex/ui/style.h>
#include <rex/module.h>
#include <rex/hid/input_system.h>
#include <rex/ui/ui_system.h>

namespace bd::engine {

namespace {

constexpr rex::ui::Color kHighlightYellow = rex::ui::Color::FromARGB8(0xFFFFDC00u);
constexpr rex::ui::Color kReorderGold = rex::ui::Color::FromARGB8(0xFFFFD700u);
constexpr rex::ui::Color kFixedGray = rex::ui::Color::FromARGB8(0xFFA0A0A0u);
constexpr double kDimAlpha = 90.0, kFullAlpha = 255.0;
constexpr const char *kWndNone = "NOWINDOW";

double DimFor(bool disabled) { return disabled ? kDimAlpha : kFullAlpha; }

// The floor of the narrowing. Narrower glyphs read as a different font, and a
// longer text runs past its cell instead.
constexpr double kMinFontScale = 0.7;

// The font width that fits text into cellW, the way the stock camp buttons
// drive FontW. The height stays to keep the text on the row's baseline.
double FitFontW(const std::string &text, int fontW, int cellW) {
  if (text.empty())
    return fontW;
  const f32 width = AnimeData::TextWidth(rex::string::ToUTF16(text), fontW);
  if (width <= static_cast<f32>(cellW))
    return fontW;
  return fontW * std::max(kMinFontScale, cellW / static_cast<double>(width));
}

// The colors of a state column that reads as text on a list inside Extras.
constexpr rex::ui::Color kStateOn = rex::ui::Color::FromARGB8(0xFF7FE07Au);
constexpr rex::ui::Color kStateNotice = rex::ui::Color::FromARGB8(0xFFF5C518u);

// The name, its fit and the columns of one list row inside Extras. A row that
// is on or off shows its light in place of state text.
void SetTableRow(MenuEntries &entries, int i, const std::string &name,
                 int labelCellW, const std::string &col0,
                 const std::string &col1, const std::string &state) {
  entries.SetString(i, "Name", name);
  entries.SetFloat(i, kTableLabelFontWVar,
                   static_cast<f32>(FitFontW(
                       name, SettingItemTemplate::kLabelFontW, labelCellW)));
  const std::string *const cols[kTableColumns] = {&col0, &col1, &state};
  for (int col = 0; col < kTableColumns; ++col)
    entries.SetString(i, kTableColVars[col], *cols[col]);
}

// A row that is on or off. The enabled flag picks the row's tint, and the
// light shows the lit or the dark cell.
void SetTableLight(MenuEntries &entries, int i, bool on) {
  entries.SetEnabled(i, on);
  static_assert(std::size(ToggleRowTemplate::kCheckStates) == 2);
  const bool lit[] = {on, !on};
  for (size_t k = 0; k < std::size(lit); ++k)
    entries.SetFloat(i, ToggleRowTemplate::kCheckStates[k].gate,
                     lit[k] ? 1.0f : -1.0f);
}

// A row whose state reads as text.
void HideTableLight(MenuEntries &entries, int i) {
  for (const auto &check : ToggleRowTemplate::kCheckStates)
    entries.SetFloat(i, check.gate, -1.0f);
}

// What the button on an Action row, and the A/Y prompt beside it, read.
const char *ActionKey(SettingAction action) {
  switch (action) {
  case SettingAction::Keybinds:
    return "footer.configure";
  case SettingAction::ResetCheats:
    return "footer.reset";
  default:
    return "footer.open";
  }
}

} // namespace

void ConfigMenu::UpdateDetailPanel(int index) {
  auto &mods = vfs::VFS::Get().Mods();
  if (index < 0 || index >= static_cast<int>(mods.Count())) {
    HideDetailPanel();
    return;
  }
  const auto &info = mods.At(static_cast<size_t>(index));
  const bool preview = !info.image.empty();

  Screen().SetFloat("detail.start", 1.0);
  Screen().SetFloat("detail.DescDrop",
                    preview ? DetailTemplate::kPreviewDrop : 0);
  SetPanel("detail", info.name,
           info.description.empty()
               ? I18N::Get().Text("menu.detail.no_description")
               : info.description,
           preview ? DetailTemplate::kDescLinesWithPreview
                   : DetailTemplate::kDescLines,
           {info.author.empty() ? I18N::Get().Text("menu.detail.unknown_author")
                                : info.author,
            info.version.empty()
                ? std::string()
                : I18N::Get().Fmt("menu.pack.version", info.version),
            info.created});

  if (!preview) {
    Screen().SetFloat("detail.HasPreview", -1.0);
    return;
  }
  const std::string previewRef =
      vfs::VFS::Get().Mods().PreviewRef(static_cast<size_t>(index));
  Screen().SetString("detail.PreviewFile", previewRef.c_str());
  Screen().SetFloat("detail.HasPreview", 1.0);
}

void ConfigMenu::HideDetailPanel() {
  Screen().SetFloat("detail.start", -1.0);
  Screen().SetFloat("detail.HasPreview", -1.0);
}

void ConfigMenu::UpdateDLCDetail(int index) {
  auto &dlc = vfs::VFS::Get().DLC();
  if (index < 0 || index >= static_cast<int>(dlc.Count())) {
    HideDLCDetail();
    return;
  }
  const vfs::DLCPackage info = dlc.At(static_cast<size_t>(index));
  Screen().SetFloat("dlcdetail.start", 1.0);
  ShowLanguageFeatures(-1);
  SetPanel("dlcdetail", info.display_name, info.description,
           DlcDetailTemplate::kDescLines, {info.publisher});
}

void ConfigMenu::SetPanel(const char *panel, const std::string &head,
                          const std::string &desc, int descLines,
                          std::initializer_list<std::string> info) {
  const auto var = [panel](const char *name) {
    return std::format("{}.{}", panel, name);
  };
  // The name narrows to one line down to the floor, and past it wraps to a
  // second line, each line narrowed on its own.
  const bool oneLine =
      head.empty() ||
      AnimeData::TextWidth(rex::string::ToUTF16(head), kPanelHeadFontW) *
              kMinFontScale <=
          static_cast<f32>(kPanelTextW);
  const std::vector<std::string> heads =
      oneLine ? std::vector<std::string>{head}
              : AnimeData::WrapText(head, kPanelHeadFontW,
                                    static_cast<f32>(kPanelTextW),
                                    static_cast<size_t>(kPanelHeadLines));
  for (int i = 0; i < kPanelHeadLines; ++i) {
    const std::string line = i < static_cast<int>(heads.size())
                                 ? heads[static_cast<size_t>(i)]
                                 : std::string();
    Screen().SetText(var(std::format("Head{}", i).c_str()).c_str(), line);
    Screen().SetFloat(var(std::format("HeadFW{}", i).c_str()).c_str(),
                      FitFontW(line, kPanelHeadFontW, kPanelTextW));
  }

  const auto lines = AnimeData::WrapText(desc, kPanelTextFontW,
                                         static_cast<f32>(kPanelTextW),
                                         static_cast<size_t>(descLines));
  for (int i = 0; i < DetailPaneTemplate::kDescLines; ++i)
    Screen().SetText(var(std::format("Desc{}", i).c_str()).c_str(),
                     i < descLines && i < static_cast<int>(lines.size())
                         ? lines[static_cast<size_t>(i)]
                         : std::string());

  auto line = info.begin();
  for (int i = 0; i < kPanelInfoLines; ++i) {
    const bool has = line != info.end();
    Screen().SetText(var(std::format("Info{}", i).c_str()).c_str(),
                     has ? *line : std::string());
    if (has)
      ++line;
  }
}

void ConfigMenu::HideDLCDetail() {
  Screen().SetFloat("dlcdetail.start", -1.0);
  ShowLanguageFeatures(-1);
}

void ConfigMenu::SetLanguageProgress(const std::string &text) {
  Screen().SetText(
      std::format("dlcdetail.{}", DlcDetailTemplate::kProgressVar).c_str(),
      text);
}

void ConfigMenu::ShowLanguageFeatures(int index) {
  const bool shown = index >= 0 && index < static_cast<int>(LanguageCount());
  const struct {
    const char *key;
    bool installed;
  } features[] = {{"menu.language.text", LanguageHasText(index)},
                  {"menu.language.voice", LanguageHasVoice(index)}};
  static_assert(std::extent_v<decltype(features)> ==
                DlcDetailTemplate::kFeatureCount);
  const auto var = [](const char *name) {
    return std::format("dlcdetail.{}", name);
  };
  SetLanguageProgress(std::string());
  for (int i = 0; i < DlcDetailTemplate::kFeatureCount; ++i) {
    Screen().SetText(var(DlcDetailTemplate::kFeatureNameVars[i]).c_str(),
                     shown ? I18N::Get().Text(features[i].key) : std::string());
    Screen().SetFloat(var(DlcDetailTemplate::kFeatureOnVars[i]).c_str(),
                      shown && features[i].installed ? 1.0 : -1.0);
    Screen().SetFloat(var(DlcDetailTemplate::kFeatureOffVars[i]).c_str(),
                      shown && !features[i].installed ? 1.0 : -1.0);
  }
}

void ConfigMenu::UpdateLanguageDetail(int index) {
  if (index < 0 || index >= static_cast<int>(LanguageCount())) {
    HideDLCDetail();
    return;
  }
  Screen().SetFloat("dlcdetail.start", 1.0);
  ShowLanguageFeatures(index);
  SetPanel("dlcdetail", LanguageName(index), std::string(),
           DlcDetailTemplate::kDescLines,
           {I18N::Get().Fmt("menu.language.on_disk", LanguageSize(index)),
            LanguageRemovable(index)
                ? std::string()
                : I18N::Get().Text("menu.language.required")});
}

// A pack's manifest entry and its content.toml carry an id and a version and
// nothing to read, so the panel names the pack by its id and has no
// description.
void ConfigMenu::UpdatePackDetail(int index) {
  if (index < 0 || index >= static_cast<int>(PackCount())) {
    HideDLCDetail();
    return;
  }
  Screen().SetFloat("dlcdetail.start", 1.0);
  ShowLanguageFeatures(-1);
  SetPanel("dlcdetail", PackName(index), std::string(),
           DlcDetailTemplate::kDescLines,
           {PackVersion(index), PackSize(index),
            PackUpdateReady(index) ? I18N::Get().Text("menu.state.update_ready")
                                   : std::string()});
}

void ConfigMenu::UpdateContentDetail(int slot) {
  if (const int dlc = ContentSlotDLC(slot); dlc >= 0)
    UpdateDLCDetail(dlc);
  else if (const int pack = ContentSlotPack(slot); pack >= 0)
    UpdatePackDetail(pack);
  else
    HideDLCDetail();
}

void ConfigMenu::ShowListDetail(State list) {
  switch (list) {
  case State::ModList:
    HideDLCDetail();
    UpdateDetailPanel(Menu(kModMenu).CursorIndex());
    break;
  case State::DLCList:
    HideDetailPanel();
    UpdateContentDetail(Menu(kDLCMenu).CursorIndex());
    break;
  case State::LangList:
    HideDetailPanel();
    UpdateLanguageDetail(Menu(kLangMenu).CursorIndex());
    break;
  case State::AchvList:
    HideDetailPanel();
    UpdateAchvDetail(Menu(kAchvMenu).CursorIndex());
    break;
  default:
    HideDetailPanel();
    HideDLCDetail();
    break;
  }
}

void ConfigMenu::UpdateCaptions() {
  if (kStates[CurrentState()].keepShown)
    return;
  const char *name = nullptr;
  const char *cols[kTableColumns] = {};
  const char *empty = nullptr;
  size_t count = 0;
  switch (ContentState()) {
  case State::ModList:
  case State::Reorder:
    name = "menu.table.mod";
    cols[0] = "menu.table.version";
    empty = "menu.list.no_mods";
    count = vfs::VFS::Get().Mods().Count();
    break;
  case State::DLCList:
    name = "menu.table.name";
    cols[0] = "menu.table.version";
    cols[1] = "menu.table.size";
    empty = "menu.list.no_content";
    count = ContentRowCount();
    break;
  case State::LangList:
  case State::LangAdd:
  case State::LangPick:
  case State::LangJob:
  case State::LangNotice:
    name = "menu.table.language";
    cols[1] = "menu.table.size";
    empty = "menu.list.no_languages";
    count = LanguageCount();
    break;
  case State::AchvList:
    name = "menu.table.achievement";
    cols[AchievementTableTemplate::kScoreColumn] = "menu.table.gamerscore";
    count = Achievements::Get().Rows().size();
    break;
  default:
    break;
  }
  if (name && !cols[kTableStateColumn])
    cols[kTableStateColumn] = "menu.table.state";

  auto &layout = GetLayout();
  layout.extrasPanelVis.set(name ? 1.0 : -1.0);
  layout.captionVis.set(name && count > 0 ? 1.0 : -1.0);
  const bool noData = empty && count == 0;
  layout.noDataVis.set(noData ? 1.0 : -1.0);
  layout.noData.set(noData ? I18N::Get().Text(empty) : std::string());
  layout.captionName.set(name ? I18N::Get().Text(name) : std::string());
  for (int col = 0; col < kTableColumns; ++col)
    layout.captionCols[col].set(cols[col] ? I18N::Get().Text(cols[col])
                                          : std::string());
}

void ConfigMenu::ShowExtrasOverview(bool show) {
  auto &layout = GetLayout();
  layout.extrasVis.set(show ? 1.0 : -1.0);
  if (!show)
    return;

  const auto &dlc = vfs::VFS::Get().DLC();
  size_t dlcEnabled = 0;
  for (size_t i = 0; i < dlc.Count(); ++i)
    dlcEnabled += dlc.IsEnabled(i) ? 1 : 0;
  const auto &mods = vfs::VFS::Get().Mods();
  size_t modsEnabled = 0;
  for (size_t i = 0; i < mods.Count(); ++i)
    modsEnabled += mods.IsEnabled(i) ? 1 : 0;
  const AchievementSummary achv = Achievements::Get().Summary();
  const auto &sync = bd::vfs::ContentSync::Get();
  const size_t offered =
      sync.State() == bd::vfs::ContentSync::Stage::kPending
          ? sync.PendingCount()
          : 0;

  std::string contentNote =
      dlc.Count() > 0 ? I18N::Get().Fmt("menu.extras.dlc_enabled", dlcEnabled)
                      : std::string();
  if (offered > 0) {
    if (!contentNote.empty())
      contentNote += ", ";
    contentNote += I18N::Get().Fmt("menu.extras.offered", offered);
  }

  // In ConfigLayout::kExtrasKeys order.
  const std::string counts[] = {
      I18N::Get().Fmt("menu.extras.enabled", modsEnabled),
      I18N::Get().Fmt("menu.extras.dlc_packs", dlc.Count(), PackCount()),
      I18N::Get().Fmt("menu.extras.of", achv.unlocked, achv.total),
      I18N::Get().Fmt("menu.extras.installed", LanguageCount())};
  const std::string notes[] = {
      I18N::Get().Fmt("menu.extras.installed", mods.Count()), contentNote,
      std::string(), std::string()};
  static_assert(std::extent_v<decltype(counts)> == ConfigLayout::kExtrasCount);
  static_assert(std::extent_v<decltype(notes)> == ConfigLayout::kExtrasCount);

  for (int tile = 0; tile < ConfigLayout::kExtrasCount; ++tile) {
    layout.extrasName[tile].set(
        I18N::Get().Text(ConfigLayout::kExtrasKeys[tile]));
    layout.extrasCount[tile].set(counts[tile]);
    layout.extrasNote[tile].set(notes[tile]);
  }
}

void ConfigMenu::ShowLanguageNotice(const std::string &text) {
  if (text != notice_source_) {
    notice_source_ = text;
    notice_wrapped_ = AnimeData::WrapText(text, SysMesVars::kNoticeFontW,
                                          SysMesVars::kNoticeTextW, 2);
  }
  const auto &lines = notice_wrapped_;
  NoticePopup().Show(Screen(), lines.empty() ? std::string() : lines[0],
                     lines.size() > 1 ? lines[1] : std::string());
}

void ConfigMenu::SetRowDesc(const std::string &text) {
  auto &layout = GetLayout();
  const auto lines = AnimeData::WrapText(
      text, static_cast<int>(ConfigLayout::kDescFontW * kMinFontScale),
      static_cast<f32>(ConfigLayout::kDescW), 1);
  const std::string line = lines.empty() ? std::string() : lines[0];
  layout.rowDesc.set(line);
  layout.rowDescFontW.set(
      FitFontW(line, ConfigLayout::kDescFontW, ConfigLayout::kDescW));
}

void ConfigMenu::UpdateAchvDetail(int cursor) {
  const auto &rows = Achievements::Get().Rows();
  if (cursor < 0 || cursor >= static_cast<int>(rows.size())) {
    HideDLCDetail();
    return;
  }
  const AchievementRow &row = rows[static_cast<size_t>(cursor)];
  Screen().SetFloat("dlcdetail.start", 1.0);
  ShowLanguageFeatures(-1);
  SetPanel("dlcdetail", row.label, row.desc, DlcDetailTemplate::kDescLines,
           {I18N::Get().Text(row.unlocked ? "menu.state.unlocked"
                                          : "menu.state.locked"),
            std::format("{}G", row.gamerscore)});
}

// The pending count covers the page. The restart line follows the selected
// row, and with neither line nor a description the panel hides.
void ConfigMenu::UpdateDescPanel() {
  SettingsModel &model = SettingsModel::Get();
  const int count = model.PendingCount(settings_page_);
  const int slot = IsReady() ? CurrentSettingsList().CursorIndex() : -1;
  const int row = model.SlotToRow(settings_page_, slot);
  const bool restart = row >= 0 && model.RestartBound(settings_page_, row);
  auto &layout = GetLayout();
  layout.pendingVis.set(count > 0 ? 1.0 : -1.0);
  layout.pendingNote.set(count == 1 ? I18N::Get().Text("menu.pending_one")
                         : count > 1
                             ? I18N::Get().Fmt("menu.pending_many", count)
                             : std::string());
  layout.restartVis.set(restart ? 1.0 : -1.0);
  layout.descVis.set(restart || count > 0 || !layout.rowDesc.value().empty()
                         ? 1.0
                         : -1.0);
}

// A section title selects no row, so the panel empties.
void ConfigMenu::UpdateSettingsRowDesc(int slot) {
  SettingsModel &model = SettingsModel::Get();
  SetRowDesc(model.Description(settings_page_,
                               model.SlotToRow(settings_page_, slot)));
}

void ConfigMenu::UpdateFooter() {
  SettingsModel &model = SettingsModel::Get();
  switch (Current()) {
  case State::Section:
    SetFooter({.a = "footer.select",
               .b = surface_ == Surface::InGame ? "footer.back"
                                                : "footer.exit"});
    break;
  case State::Extras:
    SetFooter({.a = "footer.select", .b = "footer.back"});
    break;
  case State::ModList:
    if (vfs::VFS::Get().Mods().Count() == 0)
      SetFooter({.b = "footer.back",
                 .back = "footer.install",
                 .backBind = Action::InstallContent});
    else
      SetFooter({.a = "footer.reorder",
                 .b = "footer.back",
                 .x = "footer.delete",
                 .y = "footer.toggle",
                 .back = "footer.install",
                 .xBind = Action::DeleteContent,
                 .yBind = Action::ToggleContent,
                 .backBind = Action::InstallContent});
    break;
  case State::DLCList: {
    // Delete and toggle act on a DLC row, and install on the whole page.
    const bool dlcRow =
        IsReady() && ContentSlotDLC(Menu(kDLCMenu).CursorIndex()) >= 0;
    SetFooter({.b = "footer.back",
               .x = dlcRow ? "footer.delete" : nullptr,
               .y = dlcRow ? "footer.toggle" : nullptr,
               .back = "footer.install_dlc",
               .xBind = Action::DeleteContent,
               .yBind = Action::ToggleContent,
               .backBind = Action::InstallContent});
    break;
  }
  case State::LangList: {
#ifdef REBLUE_BUILD_INSTALLER
    const int cursor = IsReady() ? Menu(kLangMenu).CursorIndex() : -1;
    const bool removable = cursor >= 0 &&
                           cursor < static_cast<int>(LanguageCount()) &&
                           LanguageRemovable(cursor);
    SetFooter({.b = "footer.back",
               .x = removable ? "footer.delete" : nullptr,
               .back = "footer.install_language",
               .xBind = Action::DeleteContent,
               .backBind = Action::InstallContent});
#else
    SetFooter({.b = "footer.back"});
#endif
    break;
  }
  case State::LangAdd:
  case State::LangPick:
    SetFooter({});
    break;
  case State::LangNotice:
    SetFooter({.b = "footer.back"});
    break;
  case State::LangJob:
    SetFooter(LanguageJob::Get().Cancelable()
                  ? FooterLabels{.b = "footer.cancel"}
                  : FooterLabels{});
    break;
  case State::Settings: {
    // A opens the keybind screen only while an action row is highlighted.
    const int slot = IsReady() ? CurrentSettingsList().CursorIndex() : -1;
    const int cursor = model.SlotToRow(settings_page_, slot);
    const bool action =
        cursor >= 0 && model.RowUi(settings_page_, cursor) == RowUi::Action &&
        !model.Disabled(settings_page_, cursor);
    const char *open =
        action ? ActionKey(model.RowAction(settings_page_, cursor)) : nullptr;
    if (!model.PageEditable(settings_page_)) {
      SetFooter({.a = open, .b = "footer.back"});
      break;
    }
    SetFooter({.a = "footer.save",
               .b = "footer.back",
               .x = "footer.apply",
               .y = open,
               .back = "footer.reset_page",
               .aBind = Action::SaveSettings,
               .xBind = Action::ApplySettings,
               .yBind = Action::Confirm,
               .backBind = Action::ResetPage});
    break;
  }
  case State::AchvList:
    SetFooter({.b = "footer.back"});
    break;
  case State::Keybinds:
    SetFooter({.a = "footer.rebind",
               .b = "footer.back",
               .x = "footer.clear",
               .back = "footer.reset_binds",
               .xBind = Action::ClearBinding,
               .backBind = Action::ResetDefaults});
    break;
  case State::KeybindCapture:
    SetFooter({.prompts = false});
    break;
  case State::Reorder:
    SetFooter({.a = "footer.place", .b = "footer.cancel"});
    break;
  case State::ConfirmDelete:
  case State::ConfirmReboot:
  case State::ConfirmResetBinds:
  case State::ConfirmResetCheats:
  case State::ConfirmLeave:
  case State::ConfirmDisplay:
    SetFooter({});
    break;
  default:
    break;
  }

  GetLayout().SyncVars(Screen().AnimeData());
}

// The catalog changes only when the menu is created.
void ConfigMenu::FillSideLists() {
  const auto fill = [&](MenuId id, int count, const char *const *keys) {
    MenuEntries &entries = entries_[id];
    entries.Resize(Menu(id), count);
    for (int i = 0; i < count; ++i)
      entries.SetString(i, "Name", I18N::Get().Text(keys[i]));
  };
  fill(kSectionMenu, GetLayout().SectionCount(), ConfigLayout::kSectionKeys);
  fill(kExtrasMenu, ConfigLayout::kExtrasCount, ConfigLayout::kExtrasKeys);
}

// The gamerscore takes the middle column and the light the state column, lit
// for an unlocked achievement.
void ConfigMenu::RefreshAchvVisuals() {
  using Row = AchievementTableTemplate;
  static_assert(Row::kScoreColumn == 1);
  auto &achievements = Achievements::Get();
  achievements.SyncIconAtlas();
  const auto &rows = achievements.Rows();
  MenuEntries &entries = entries_[kAchvMenu];
  entries.Resize(Menu(kAchvMenu), static_cast<int>(rows.size()));
  for (size_t k = 0; k < rows.size(); ++k) {
    const AchievementRow &row = rows[k];
    const int i = static_cast<int>(k);
    SetTableLight(entries, i, row.unlocked);
    SetTableRow(entries, i, row.label, Row::kLabelCellW, std::string(),
                std::format("{}G", row.gamerscore), std::string());
    const AchievementIconUv uv = achievements.IconUV(row.id);
    const f32 uvs[] = {uv.u0, uv.v0, uv.u1, uv.v1};
    for (size_t c = 0; c < std::size(uvs); ++c)
      entries.SetFloat(i, Row::kIconUVVars[c], uvs[c]);
    entries.SetFloat(i, Row::kIconAlphaVar,
                     static_cast<f32>(row.unlocked ? Row::kIconAlpha
                                                   : Row::kIconDimAlpha));
  }
}

// The row a reorder carries draws in gold. An entry's Color replaces its
// enabled tint for good, so every row states its tint through it.
void ConfigMenu::RefreshModVisuals() {
  AnimeMenu list = Menu(kModMenu);
  MenuEntries &entries = entries_[kModMenu];
  auto &mods = vfs::VFS::Get().Mods();
  const bool reorder = Current() == State::Reorder;
  entries.Resize(list, static_cast<int>(mods.Count()));
  for (int i = 0; i < entries.Count(); ++i) {
    const auto &info = mods.At(static_cast<size_t>(i));
    const bool on = mods.IsEnabled(static_cast<size_t>(i));
    SetTableLight(entries, i, on);
    SetTableRow(entries, i, info.name, kTableLabelCellW, info.version,
                std::string(), std::string());
    entries.SetColor(i, "Color",
                     reorder && i == reorder_origin_ ? kReorderGold.ToARGB8()
                     : on                            ? list.EnableColor()
                                                     : list.DisableColor());
  }
}

// A DLC row shows its on or off light. The catalog holds no on or off for a
// pack, which reads Installed, or Update ready while content sync offers a
// newer version of it.
void ConfigMenu::RefreshDLCVisuals() {
  AnimeMenu list = Menu(kDLCMenu);
  MenuEntries &entries = entries_[kDLCMenu];
  const size_t count = ContentRowCount();
  auto &dlc = vfs::VFS::Get().DLC();
  const std::string installed = I18N::Get().Text("menu.state.installed");
  const std::string update = I18N::Get().Text("menu.state.update_ready");
  const std::string packs = I18N::Get().Text("menu.header.content_packs");
  const int breakSlot = ContentBreakSlot();
  entries.Resize(list, static_cast<int>(count));
  for (int i = 0; i < entries.Count(); ++i) {
    const bool title = i == breakSlot;
    entries.SetFloat(i, kTableRowVisVar, title ? -1.0f : 1.0f);
    entries.SetFloat(i, kTableHdrVisVar, title ? 1.0f : -1.0f);
    entries.SetString(i, kTableHdrVar, title ? packs : std::string());
    const int pack = ContentSlotPack(i);
    entries.SetColor(i, kTableStateColorVar,
                     (pack >= 0 && PackUpdateReady(pack) ? kStateNotice
                                                         : kStateOn)
                         .ToARGB8());
    if (const int d = ContentSlotDLC(i); d >= 0) {
      SetTableLight(entries, i, IsDLCEnabled(d));
      SetTableRow(entries, i, dlc.At(static_cast<size_t>(d)).display_name,
                  kTableLabelCellW, std::string(), std::string(),
                  std::string());
      continue;
    }
    entries.SetEnabled(i, true);
    HideTableLight(entries, i);
    if (pack < 0) {
      SetTableRow(entries, i, std::string(), kTableLabelCellW, std::string(),
                  std::string(), std::string());
      continue;
    }
    SetTableRow(entries, i, PackName(pack), kTableLabelCellW,
                PackVersionNumber(pack), PackBytes(pack),
                PackUpdateReady(pack) ? update : installed);
  }
}

void ConfigMenu::RefreshLangVisuals() {
  AnimeMenu list = Menu(kLangMenu);
  MenuEntries &entries = entries_[kLangMenu];
  const size_t count = LanguageCount();
  const std::string installed = I18N::Get().Text("menu.state.installed");
  const std::string required = I18N::Get().Text("menu.language.required");
  entries.Resize(list, static_cast<int>(count));
  for (int i = 0; i < entries.Count(); ++i) {
    SetTableRow(entries, i, LanguageName(i), kTableLabelCellW, std::string(),
                LanguageSize(i), LanguageRemovable(i) ? installed : required);
    HideTableLight(entries, i);
    entries.SetColor(
        i, kTableStateColorVar,
        (LanguageRemovable(i) ? kStateOn : kStateNotice).ToARGB8());
  }
}

// Each row shows its label plus a button strip, a fill bar slider (continuous
// or stepped), or a single action button. A section title takes the place of
// the row on its slot.
void ConfigMenu::FillSettingsPage(SettingsPage page) {
  SettingsModel &model = SettingsModel::Get();
  const MenuId id = MenuId(kSettingsMenu + static_cast<int>(page));
  MenuEntries &entries = entries_[id];
  entries.Resize(Menu(id), static_cast<int>(model.SlotCount(page)));

  const auto setButton = [&](int slot, int k, const std::string &text,
                             const char *wnd, bool dim) {
    const auto &opt = kSettingOptVars[k];
    entries.SetFloat(slot, opt.vis, 1.0f);
    entries.SetString(slot, opt.name, text);
    entries.SetFloat(slot, opt.fontW,
                     static_cast<f32>(FitFontW(
                         text, SettingItemTemplate::kValueFontW,
                         SettingItemTemplate::kButtonCellW)));
    entries.SetString(slot, opt.wnd, wnd);
    entries.SetFloat(slot, opt.dim, static_cast<f32>(DimFor(dim)));
  };
  const auto hideButtons = [&](int slot, int from) {
    for (int k = from; k < SettingItemTemplate::kMaxOpts; ++k)
      entries.SetFloat(slot, kSettingOptVars[k].vis, -1.0f);
  };

  for (int slot = 0; slot < entries.Count(); ++slot) {
    const int i = model.SlotToRow(page, slot);
    if (i < 0) {
      hideButtons(slot, 0);
      entries.SetFloat(slot, "SldVis", -1.0f);
      entries.SetFloat(slot, "RowVis", -1.0f);
      entries.SetFloat(slot, "HdrVis", 1.0f);
      entries.SetString(slot, "Hdr", model.SlotHeader(page, slot));
      continue;
    }
    entries.SetFloat(slot, "RowVis", 1.0f);
    entries.SetFloat(slot, "HdrVis", -1.0f);

    const auto ui = model.RowUi(page, i);
    const bool slider = ui == RowUi::Slider || ui == RowUi::SliderSteps;
    const bool disabled = model.Disabled(page, i);
    const std::string label = model.Label(page, i);
    entries.SetString(slot, "Name", label);
    entries.SetFloat(slot, "LblFW",
                     static_cast<f32>(FitFontW(
                         label, SettingItemTemplate::kLabelFontW,
                         SettingItemTemplate::kLabelCellW)));
    entries.SetFloat(slot, "Dim", static_cast<f32>(DimFor(disabled)));
    // A restart-bound row's label is yellow, matching the restart line.
    entries.SetColor(slot, "LblCol",
                     (model.RestartBound(page, i) ? kHighlightYellow
                                                  : rex::ui::colors::kWhite)
                         .ToARGB8());

    if (slider) {
      hideButtons(slot, 0);
      const double frac = model.SliderFraction(page, i);
      constexpr double kThumbMargin = 2.0;
      constexpr double kThumbTravel =
          SettingItemTemplate::kSliderWidth - kThumbMargin * 2.0;
      entries.SetFloat(slot, "SldVis", 1.0f);
      entries.SetFloat(
          slot, "SldFill",
          static_cast<f32>(frac * SettingItemTemplate::kSliderWidth));
      entries.SetFloat(slot, "SldRate", static_cast<f32>(frac));
      entries.SetFloat(slot, "SldThumbTravel",
                       static_cast<f32>(kThumbMargin + frac * kThumbTravel));
      const std::string value = model.ValueText(page, i);
      entries.SetString(slot, "SldVal", value);
      entries.SetFloat(slot, "SldValFW",
                       static_cast<f32>(FitFontW(
                           value, SettingItemTemplate::kValueFontW,
                           SettingItemTemplate::kSliderValueCellW)));
      continue;
    }

    entries.SetFloat(slot, "SldVis", -1.0f);

    if (ui == RowUi::Action) {
      setButton(slot, 0, I18N::Get().Text(ActionKey(model.RowAction(page, i))),
                kWndBtnOff, disabled);
      hideButtons(slot, 1);
      continue;
    }

    const int optCount = model.OptionCount(page, i);
    // The strip is as wide as the row, so anything past this would be lost
    // silently. Such a row belongs on a slider.
    if (optCount > SettingItemTemplate::kMaxOpts) {
      static rex::log::OncePerKey<1> warned;
      REXBD_WARN_ONCE(warned, 0,
                      "config row '{}' has {} options, {} fit in a button strip",
                      model.Label(page, i), optCount,
                      SettingItemTemplate::kMaxOpts);
    }
    const int sel = model.SelectedOption(page, i);
    const int shown = std::min(optCount, SettingItemTemplate::kMaxOpts);
    for (int k = 0; k < shown; ++k)
      setButton(slot, k, model.OptionText(page, i, k),
                (!disabled && k == sel) ? kWndBtnOn : kWndBtnOff,
                disabled || model.OptionDisabled(page, i, k));
    hideButtons(slot, shown);
  }
}

void ConfigMenu::RefreshSettingsVisuals() {
  FillSettingsPage(settings_page_);
}

void ConfigMenu::RefreshKeybindVisuals() {
  constexpr const char *kCapturing = "...";

  AnimeMenu list = Menu(kBindMenu);
  list.SetCursorShown(false);

  int selRow = -1, selChip = -1;
  if (Current() == State::Keybinds) {
    f32 hoverX = 0.0f;
    if (!MenuMouse::Get().MouseHasCursor()) {
      selRow = list.CursorIndex();
      selChip = bind_chip_;
    } else if (list.PointerRowX(selRow, hoverX)) {
      selChip = KeybindItemTemplate::ChipAt(hoverX);
    }
  }

  auto &layout = GetLayout();
  const int group = BindEntry::GroupOf(list.CursorIndex());
  for (int g = 0; g < kBindGroupCount; ++g) {
    layout.kbGroupLabel[g].set(BindEntry::GroupLabel(g));
    layout.kbGroupWnd[g].set(g == group ? kWndFrame : kWndBtnOff);
  }
  layout.kbCaptionAction.set(I18N::Get().Text("settings.binds.action"));
  for (int device = 0; device < kBindDeviceCount; ++device)
    layout.kbCaptionDevice[device].set(BindEntry::DeviceLabel(device));

  const auto capturing = [&](int index, int chip) {
    return Current() == State::KeybindCapture && index == capture_slot_ &&
           chip == capture_chip_;
  };
  MenuEntries &entries = entries_[kBindMenu];
  entries.Resize(list, BindEntry::Count());
  const auto setUv = [&](int index, const char *var, const UVRect &r) {
    entries.SetPos(index, var, r.u0, r.v0, r.u1, r.v1);
  };

  // The row window and every binding cell draw only while RowVis is 1, so a
  // section title needs no window type of its own.
  for (int index = 0; index < entries.Count(); ++index) {
    const BindEntry entry = BindAt(index);
    const bool header = entry.cell == BindCell::Header;
    const bool row = entry.Bindable();

    entries.SetFloat(index, "RowVis", row ? 1.0f : -1.0f);
    entries.SetFloat(index, "HdrVis", header ? 1.0f : -1.0f);
    entries.SetString(index, "Hdr", header ? entry.Label() : std::string());
    const std::string label = row ? entry.Label() : std::string();
    entries.SetString(index, "Name", label);
    entries.SetFloat(index, "LblFW",
                     static_cast<f32>(FitFontW(
                         label, SettingItemTemplate::kLabelFontW,
                         KeybindItemTemplate::kLabelCellW)));

    for (int chip = 0; chip < kBindChipCount; ++chip) {
      const KeybindSlotVars &vars = kKeybindSlotVars[chip];
      const rex::ui::Color color = capturing(index, chip) ? kHighlightYellow
                                   : entry.ChipFixed(chip)
                                       ? kFixedGray
                                       : rex::ui::colors::kWhite;
      entries.SetColor(index, vars.colorVar, color.ToARGB8());
      bool cap = false, pair = false, padCap = false;
      std::string text;
      const char *wnd = kWndNone;

      if (row) {
        const bool on = capturing(index, chip);
        const bool fixed = entry.ChipFixed(chip);
        const bool selected = !fixed && index == selRow && chip == selChip;
        const std::string token = entry.ChipToken(chip);
        wnd = on || selected ? kWndBtnOn : kWndBtnOff;

        if (on) {
          text = kCapturing;
        } else if (token.empty()) {
          text = selected ? "+" : "";
        } else if (const auto source = REX_INPUT()->ParseInputSource(token);
                   chip >= kBindPadChip) {
          UVRect uv;
          padCap = source && source->type == SourceKind::kPadButton &&
                   Glyphs::Get().PadButtonUV(source->code, uv);
          if (padCap)
            setUv(index, vars.padUvVar, uv);
          else
            text = entry.ChipLegend(chip);
        } else {
          int key = source ? Glyphs::KeyIndex(*source) : -1;
          int mod = -1;
          if (key >= 0 && source->modifiers != rex::KeyModifiers::kNone) {
            mod = Glyphs::ModifierIndex(source->modifiers);
            if (mod < 0)
              key = -1;
          }
          if (key < 0)
            text = entry.ChipLegend(chip);
          cap = key >= 0 && mod < 0;
          pair = key >= 0 && mod >= 0;
          if (key >= 0)
            setUv(index, vars.uvVar, Glyphs::KeyArtUV(key));
          if (mod >= 0)
            setUv(index, vars.modUvVar, Glyphs::ModifierArtUV(mod));
        }
      }

      entries.SetString(index, vars.wndVar, wnd);
      entries.SetString(index, vars.textVar, text);
      entries.SetFloat(index, vars.capVar, cap ? 1.0f : -1.0f);
      entries.SetFloat(index, vars.pairVar, pair ? 1.0f : -1.0f);
      entries.SetFloat(index, vars.padCapVar, padCap ? 1.0f : -1.0f);
    }
  }
}

} // namespace bd::engine
