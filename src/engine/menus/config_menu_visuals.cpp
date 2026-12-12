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
#include "engine/menus/settings_model.h"
#include "engine/achievements/achievements.h"
#include "engine/d2anime/anime_mouse.h"
#include "engine/d2anime/d2anime.h"
#include "engine/game_options.h"
#include "engine/glyph_set.h"
#include "engine/input/binding_registry.h"
#include "engine/menus/config_layout.h"
#include "engine/menus/config_menu_data.h"
#include "core/cvar_table.h"
#include "engine/settings.h"
#include "platform/platform.h"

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

// The name's fit and the columns of one list row inside Extras. A row that is
// on or off shows its light, which AnimeMenu::SetToggleRow sets, in place of
// state text.
void SetTableRow(AnimeData vb, const std::string &name, const std::string &col0,
                 const std::string &col1, const std::string &state,
                 rex::ui::Color stateColor) {
  vb.SetFloat(kTableLabelFontWVar,
              FitFontW(name, SettingItemTemplate::kLabelFontW,
                       kTableLabelCellW));
  const std::string *const cols[kTableColumns] = {&col0, &col1, &state};
  for (int col = 0; col < kTableColumns; ++col)
    vb.SetText(kTableColVars[col], *cols[col]);
  vb.SetColor(kTableStateColorVar, stateColor.ToARGB8());
}

// A row whose state reads as text.
void HideTableLight(AnimeData vb) {
  for (const auto &check : ToggleRowTemplate::kCheckStates)
    vb.SetFloat(check.gate, -1.0);
}

// What the button on an Action row, and the A prompt beside it, read.
const char *ActionKey(SettingAction action) {
  return action == SettingAction::Keybinds ? "footer.configure" : "footer.open";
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

  task_.SetFloat("detail.start", 1.0);
  task_.SetFloat("detail.DescDrop", preview ? DetailTemplate::kPreviewDrop : 0);
  SetPanel("detail", info.name,
           info.description.empty() ? i18n::Text("menu.detail.no_description")
                                    : info.description,
           preview ? DetailTemplate::kDescLinesWithPreview
                   : DetailTemplate::kDescLines,
           {info.author.empty() ? i18n::Text("menu.detail.unknown_author")
                                : info.author,
            info.version.empty() ? std::string()
                                 : i18n::Fmt("menu.pack.version", info.version),
            info.created});

  if (!preview) {
    task_.SetFloat("detail.HasPreview", -1.0);
    return;
  }
  const std::string previewRef =
      vfs::ModCatalog::PreviewRef(static_cast<size_t>(index));
  task_.SetString("detail.PreviewFile", previewRef.c_str());
  task_.SetFloat("detail.HasPreview", 1.0);
}

void ConfigMenu::HideDetailPanel() {
  task_.SetFloat("detail.start", -1.0);
  task_.SetFloat("detail.HasPreview", -1.0);
}

void ConfigMenu::UpdateDLCDetail(int index) {
  auto &dlc = vfs::VFS::Get().DLC();
  if (index < 0 || index >= static_cast<int>(dlc.Count())) {
    HideDLCDetail();
    return;
  }
  const vfs::DLCPackage info = dlc.At(static_cast<size_t>(index));
  task_.SetFloat("dlcdetail.start", 1.0);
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
    task_.SetText(var(std::format("Head{}", i).c_str()).c_str(), line);
    task_.SetFloat(var(std::format("HeadFW{}", i).c_str()).c_str(),
                   FitFontW(line, kPanelHeadFontW, kPanelTextW));
  }

  const auto lines = AnimeData::WrapText(desc, kPanelTextFontW,
                                         static_cast<f32>(kPanelTextW),
                                         static_cast<size_t>(descLines));
  for (int i = 0; i < DetailPaneTemplate::kDescLines; ++i)
    task_.SetText(var(std::format("Desc{}", i).c_str()).c_str(),
                  i < descLines && i < static_cast<int>(lines.size())
                      ? lines[static_cast<size_t>(i)]
                      : std::string());

  auto line = info.begin();
  for (int i = 0; i < kPanelInfoLines; ++i) {
    const bool has = line != info.end();
    task_.SetText(var(std::format("Info{}", i).c_str()).c_str(),
                  has ? *line : std::string());
    if (has)
      ++line;
  }
}

void ConfigMenu::HideDLCDetail() {
  task_.SetFloat("dlcdetail.start", -1.0);
  ShowLanguageFeatures(-1);
}

void ConfigMenu::SetLanguageProgress(const std::string &text) {
  task_.SetText(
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
    task_.SetText(var(DlcDetailTemplate::kFeatureNameVars[i]).c_str(),
                  shown ? i18n::Text(features[i].key) : std::string());
    task_.SetFloat(var(DlcDetailTemplate::kFeatureOnVars[i]).c_str(),
                   shown && features[i].installed ? 1.0 : -1.0);
    task_.SetFloat(var(DlcDetailTemplate::kFeatureOffVars[i]).c_str(),
                   shown && !features[i].installed ? 1.0 : -1.0);
  }
}

void ConfigMenu::UpdateLanguageDetail(int index) {
  if (index < 0 || index >= static_cast<int>(LanguageCount())) {
    HideDLCDetail();
    return;
  }
  task_.SetFloat("dlcdetail.start", 1.0);
  ShowLanguageFeatures(index);
  SetPanel("dlcdetail", LanguageName(index), std::string(),
           DlcDetailTemplate::kDescLines,
           {i18n::Fmt("menu.language.on_disk", LanguageSize(index)),
            LanguageRemovable(index) ? std::string()
                                     : i18n::Text("menu.language.required")});
}

// A pack's manifest entry and its content.toml carry an id and a version and
// nothing to read, so the panel names the pack by its id and has no
// description.
void ConfigMenu::UpdatePackDetail(int index) {
  if (index < 0 || index >= static_cast<int>(PackCount())) {
    HideDLCDetail();
    return;
  }
  task_.SetFloat("dlcdetail.start", 1.0);
  ShowLanguageFeatures(-1);
  SetPanel("dlcdetail", PackName(index), std::string(),
           DlcDetailTemplate::kDescLines,
           {PackVersion(index), PackSize(index),
            PackUpdateReady(index) ? i18n::Text("menu.state.update_ready")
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
    UpdateDetailPanel(modlist_menu_.CursorIndex());
    break;
  case State::DLCList:
    HideDetailPanel();
    UpdateContentDetail(dlclist_menu_.CursorIndex());
    break;
  case State::LangList:
    HideDetailPanel();
    UpdateLanguageDetail(langlist_menu_.CursorIndex());
    break;
  case State::AchvList:
    HideDetailPanel();
    UpdateAchvDetail(achvlist_menu_.CursorIndex());
    break;
  default:
    HideDetailPanel();
    HideDLCDetail();
    break;
  }
}

void ConfigMenu::UpdateCaptions() {
  if (kStates[static_cast<size_t>(state_)].keepShown)
    return;
  const char *name = nullptr;
  const char *cols[kTableColumns] = {};
  size_t count = 0;
  switch (ContentState()) {
  case State::ModList:
  case State::Reorder:
    name = "menu.table.mod";
    cols[0] = "menu.table.version";
    count = vfs::VFS::Get().Mods().Count();
    break;
  case State::DLCList:
    name = "menu.table.name";
    cols[0] = "menu.table.version";
    cols[1] = "menu.table.size";
    count = ContentRowCount();
    break;
  case State::LangList:
  case State::LangAdd:
  case State::LangPick:
  case State::LangJob:
  case State::LangNotice:
    name = "menu.table.language";
    cols[1] = "menu.table.size";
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
  layout.captionName.set(name ? i18n::Text(name) : std::string());
  for (int col = 0; col < kTableColumns; ++col)
    layout.captionCols[col].set(cols[col] ? i18n::Text(cols[col])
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
  const auto &sync = bd::platform::ContentSync::Get();
  const size_t offered =
      sync.State() == bd::platform::ContentSync::Stage::kPending
          ? sync.PendingCount()
          : 0;

  std::string contentNote =
      dlc.Count() > 0 ? i18n::Fmt("menu.extras.dlc_enabled", dlcEnabled)
                      : std::string();
  if (offered > 0) {
    if (!contentNote.empty())
      contentNote += ", ";
    contentNote += i18n::Fmt("menu.extras.offered", offered);
  }

  // In ConfigLayout::kExtrasKeys order.
  const std::string counts[] = {
      i18n::Fmt("menu.extras.enabled", modsEnabled),
      i18n::Fmt("menu.extras.dlc_packs", dlc.Count(), PackCount()),
      i18n::Fmt("menu.extras.of", achv.unlocked, achv.total),
      i18n::Fmt("menu.extras.installed", LanguageCount())};
  const std::string notes[] = {
      i18n::Fmt("menu.extras.installed", mods.Count()), contentNote,
      std::string(), std::string()};
  static_assert(std::extent_v<decltype(counts)> == ConfigLayout::kExtrasCount);
  static_assert(std::extent_v<decltype(notes)> == ConfigLayout::kExtrasCount);

  for (int tile = 0; tile < ConfigLayout::kExtrasCount; ++tile) {
    layout.extrasName[tile].set(i18n::Text(ConfigLayout::kExtrasKeys[tile]));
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
  notice_popup_.Show(task_, lines.empty() ? std::string() : lines[0],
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
  task_.SetFloat("dlcdetail.start", 1.0);
  ShowLanguageFeatures(-1);
  SetPanel("dlcdetail", row.label, row.desc, DlcDetailTemplate::kDescLines,
           {i18n::Text(row.unlocked ? "menu.state.unlocked"
                                    : "menu.state.locked"),
            std::format("{}G", row.gamerscore)});
}

// The pending count covers the page. The restart line follows the selected
// row, and with neither line nor a description the panel hides.
void ConfigMenu::UpdateDescPanel() {
  SettingsModel &model = SettingsModel::Get();
  const int count = model.PendingCount(settings_page_);
  const int slot = MenusReady() ? CurrentSettingsList().CursorIndex() : -1;
  const int row = model.SlotToRow(settings_page_, slot);
  const bool restart = row >= 0 && model.RestartBound(settings_page_, row);
  auto &layout = GetLayout();
  layout.pendingVis.set(count > 0 ? 1.0 : -1.0);
  layout.pendingNote.set(count == 1  ? i18n::Text("menu.pending_one")
                         : count > 1 ? i18n::Fmt("menu.pending_many", count)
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
  switch (state_) {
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
        MenusReady() && ContentSlotDLC(dlclist_menu_.CursorIndex()) >= 0;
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
    const int cursor = MenusReady() ? langlist_menu_.CursorIndex() : -1;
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
    SetFooter(installer::LanguageJob::Get().Cancelable() ? FooterLabels{.b = "footer.cancel"}
                                      : FooterLabels{});
    break;
  case State::Settings: {
    // A opens the keybind screen only while an action row is highlighted.
    const int slot = MenusReady() ? CurrentSettingsList().CursorIndex() : -1;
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
  case State::ConfirmLeave:
  case State::ConfirmDisplay:
    SetFooter({});
    break;
  default:
    break;
  }

  GetLayout().SyncVars(task_.AnimeData());
}

void ConfigMenu::PopulateNames() {
  const auto sections = static_cast<size_t>(GetLayout().SectionCount());
  section_menu_.ForEachRow(sections, [&](int, int i, AnimeData vb) {
    vb.SetText("Name", i18n::Text(ConfigLayout::kSectionKeys[i]));
  });
  extras_menu_.ForEachRow(
      static_cast<size_t>(ConfigLayout::kExtrasCount),
      [&](int, int i, AnimeData vb) {
        vb.SetText("Name", i18n::Text(ConfigLayout::kExtrasKeys[i]));
      });

  // The trailing slots of a short list take the empty-list notice rather than
  // keeping whatever the last longer list left in them. Written for the list
  // the sidebar previews as much as for the one this menu has entered.
  const auto fillNames = [](AnimeMenu &list, size_t count, auto name,
                            const char *emptyKey) {
    list.ForEachSlot([&](int, int i, AnimeData vb) {
      if (i < static_cast<int>(count))
        vb.SetText("Name", name(static_cast<size_t>(i)));
      else
        vb.SetText("Name",
                   count == 0 ? i18n::Text(emptyKey) : std::string());
    });
  };

  const State content = ContentState();
  if (content == State::ModList || content == State::Reorder) {
    auto &mods = vfs::VFS::Get().Mods();
    fillNames(modlist_menu_, mods.Count(),
              [&](size_t i) { return mods.At(i).name; }, "menu.list.no_mods");
  } else if (content == State::DLCList) {
    auto &dlc = vfs::VFS::Get().DLC();
    fillNames(
        dlclist_menu_, ContentRowCount(),
        [&](size_t i) {
          const int slot = static_cast<int>(i);
          if (const int d = ContentSlotDLC(slot); d >= 0)
            return dlc.At(static_cast<size_t>(d)).display_name;
          if (const int pack = ContentSlotPack(slot); pack >= 0)
            return PackName(pack);
          return std::string();
        },
        "menu.list.no_content");
  } else if (content == State::LangList || content == State::LangAdd ||
             content == State::LangPick || content == State::LangJob ||
             content == State::LangNotice) {
    fillNames(langlist_menu_, LanguageCount(),
              [](size_t i) { return LanguageName(static_cast<int>(i)); },
              "menu.list.no_languages");
  } else if (content == State::AchvList) {
    const auto &rows = Achievements::Get().Rows();
    achvlist_menu_.ForEachSlot([&](int, int i, AnimeData vb) {
      vb.SetText("Name", i >= 0 && i < static_cast<int>(rows.size())
                             ? rows[static_cast<size_t>(i)].label
                             : std::string());
    });
  }
}

// The gamerscore takes the middle column and the light the state column, lit
// for an unlocked achievement.
void ConfigMenu::RefreshAchvVisuals() {
  using Row = AchievementTableTemplate;
  static_assert(Row::kScoreColumn == 1);
  auto &achievements = Achievements::Get();
  achievements.SyncIconAtlas();
  const auto &rows = achievements.Rows();
  const u32 enColor = achvlist_menu_.EnableColor();
  const u32 disColor = achvlist_menu_.DisableColor();
  achvlist_menu_.ForEachRow(rows.size(), [&](int slot, int i, AnimeData vb) {
    const AchievementRow &row = rows[static_cast<size_t>(i)];
    achvlist_menu_.SetToggleRow(slot, vb, row.unlocked,
                                row.unlocked ? enColor : disColor);
    SetTableRow(vb, row.label, std::string(),
                std::format("{}G", row.gamerscore), std::string(), kStateOn);
    vb.SetFloat(kTableLabelFontWVar,
                FitFontW(row.label, SettingItemTemplate::kLabelFontW,
                         Row::kLabelCellW));
    const AchievementIconUv uv = achievements.IconUV(row.id);
    const f32 uvs[] = {uv.u0, uv.v0, uv.u1, uv.v1};
    for (size_t k = 0; k < std::size(uvs); ++k)
      vb.SetFloat(Row::kIconUVVars[k], uvs[k]);
    vb.SetFloat(Row::kIconAlphaVar,
                row.unlocked ? Row::kIconAlpha : Row::kIconDimAlpha);
  });
}

void ConfigMenu::RefreshModVisuals() {
  const u32 enColor = modlist_menu_.EnableColor();
  const u32 disColor = modlist_menu_.DisableColor();

  auto &mods = vfs::VFS::Get().Mods();
  modlist_menu_.ForEachRow(mods.Count(), [&](int slot, int i, AnimeData vb) {
    const bool enabled = mods.IsEnabled(static_cast<size_t>(i));
    const bool carried = state_ == State::Reorder && i == reorder_origin_;
    modlist_menu_.SetToggleRow(
        slot, vb, enabled,
        carried ? kReorderGold.ToARGB8() : (enabled ? enColor : disColor));
    const auto &info = mods.At(static_cast<size_t>(i));
    SetTableRow(vb, info.name, info.version, std::string(), std::string(),
                kStateOn);
  });
}

// A DLC row shows its on or off light. The catalog holds no on or off for a
// pack, which reads Installed, or Update ready while content sync offers a
// newer version of it.
void ConfigMenu::RefreshDLCVisuals() {
  const u32 enColor = dlclist_menu_.EnableColor();
  const u32 disColor = dlclist_menu_.DisableColor();

  auto &dlc = vfs::VFS::Get().DLC();
  const std::string installed = i18n::Text("menu.state.installed");
  const std::string update = i18n::Text("menu.state.update_ready");
  const int breakSlot = ContentBreakSlot();
  dlclist_menu_.ForEachRow(ContentRowCount(), [&](int slot, int i,
                                                  AnimeData vb) {
    const bool title = i == breakSlot;
    vb.SetFloat(kTableRowVisVar, title ? -1.0 : 1.0);
    vb.SetFloat(kTableHdrVisVar, title ? 1.0 : -1.0);
    vb.SetText(kTableHdrVar, title ? i18n::Text("menu.header.content_packs")
                                   : std::string());
    if (const int d = ContentSlotDLC(i); d >= 0) {
      const bool enabled = IsDLCEnabled(d);
      dlclist_menu_.SetToggleRow(slot, vb, enabled,
                                 enabled ? enColor : disColor);
      SetTableRow(vb, dlc.At(static_cast<size_t>(d)).display_name,
                  std::string(), std::string(), std::string(), kStateOn);
      return;
    }
    dlclist_menu_.SetToggleRow(slot, vb, true, enColor);
    HideTableLight(vb);
    const int pack = ContentSlotPack(i);
    if (pack < 0) {
      SetTableRow(vb, std::string(), std::string(), std::string(),
                  std::string(), kStateOn);
      return;
    }
    const bool ready = PackUpdateReady(pack);
    SetTableRow(vb, PackName(pack), PackVersionNumber(pack), PackBytes(pack),
                ready ? update : installed, ready ? kStateNotice : kStateOn);
  });
}

void ConfigMenu::RefreshLangVisuals() {
  const std::string installed = i18n::Text("menu.state.installed");
  const std::string required = i18n::Text("menu.language.required");
  langlist_menu_.ForEachRow(LanguageCount(), [&](int, int i, AnimeData vb) {
    const bool removable = LanguageRemovable(i);
    SetTableRow(vb, LanguageName(i), std::string(), LanguageSize(i),
                removable ? installed : required,
                removable ? kStateOn : kStateNotice);
    HideTableLight(vb);
  });
}

// Re-applied every frame, since engine async init resets template vars. Each
// row shows its label plus a button strip, a fill bar slider (continuous or
// stepped), or a single action button. Restart-bound rows get a yellow label,
// matching the restart line.
void ConfigMenu::RefreshSettingsVisuals() {
  SettingsModel &model = SettingsModel::Get();
  const auto page = settings_page_;

  const auto hideButtons = [](AnimeData vb) {
    for (const auto &opt : kSettingOptVars)
      vb.SetFloat(opt.vis, -1.0);
  };

  const auto row = [&](int, int slot, AnimeData vb) {
    const int i = model.SlotToRow(page, slot);
    if (i < 0) {
      hideButtons(vb);
      vb.SetFloat("SldVis", -1.0);
      vb.SetFloat("RowVis", -1.0);
      vb.SetFloat("HdrVis", 1.0);
      vb.SetText("Hdr", model.SlotHeader(page, slot));
      return;
    }
    vb.SetFloat("RowVis", 1.0);
    vb.SetFloat("HdrVis", -1.0);

    const auto ui = model.RowUi(page, i);
    const bool slider = ui == RowUi::Slider || ui == RowUi::SliderSteps;
    const bool disabled = model.Disabled(page, i);
    const std::string label = model.Label(page, i);
    vb.SetText("Name", label);
    vb.SetFloat("LblFW",
                FitFontW(label, SettingItemTemplate::kLabelFontW,
                         SettingItemTemplate::kLabelCellW));
    vb.SetColor("LblCol",
                (model.RestartBound(page, i) ? kHighlightYellow
                                             : rex::ui::colors::kWhite)
                    .ToARGB8());
    vb.SetFloat("Dim", DimFor(disabled));

    if (slider) {
      hideButtons(vb);
      const double frac = model.SliderFraction(page, i);
      constexpr double kThumbMargin = 2.0;
      constexpr double kThumbTravel =
          SettingItemTemplate::kSliderWidth - kThumbMargin * 2.0;
      vb.SetFloat("SldVis", 1.0);
      vb.SetFloat("SldFill", frac * SettingItemTemplate::kSliderWidth);
      vb.SetFloat("SldRate", frac);
      vb.SetFloat("SldThumbTravel", kThumbMargin + frac * kThumbTravel);
      const std::string value = model.ValueText(page, i);
      vb.SetText("SldVal", value);
      vb.SetFloat("SldValFW",
                  FitFontW(value, SettingItemTemplate::kValueFontW,
                           SettingItemTemplate::kSliderValueCellW));
      return;
    }

    vb.SetFloat("SldVis", -1.0);

    if (ui == RowUi::Action) {
      hideButtons(vb);
      const auto &opt = kSettingOptVars[0];
      vb.SetFloat(opt.vis, 1.0);
      const std::string text =
          i18n::Text(ActionKey(model.RowAction(page, i)));
      vb.SetText(opt.name, text);
      vb.SetFloat(opt.fontW,
                  FitFontW(text, SettingItemTemplate::kValueFontW,
                           SettingItemTemplate::kButtonCellW));
      vb.SetString(opt.wnd, kWndBtnOff);
      vb.SetFloat(opt.dim, DimFor(disabled));
      return;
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
    for (int k = 0; k < SettingItemTemplate::kMaxOpts; ++k) {
      const auto &opt = kSettingOptVars[k];
      if (k >= optCount) {
        vb.SetFloat(opt.vis, -1.0);
        continue;
      }
      vb.SetFloat(opt.vis, 1.0);
      const std::string text = model.OptionText(page, i, k);
      vb.SetText(opt.name, text);
      vb.SetFloat(opt.fontW,
                  FitFontW(text, SettingItemTemplate::kValueFontW,
                           SettingItemTemplate::kButtonCellW));
      vb.SetString(opt.wnd, (!disabled && k == sel) ? kWndBtnOn : kWndBtnOff);
      vb.SetFloat(opt.dim,
                  DimFor(disabled || model.OptionDisabled(page, i, k)));
    }
  };

  CurrentSettingsList().ForEachRow(model.SlotCount(page), row);
}

void ConfigMenu::RefreshKeybindVisuals() {
  constexpr const char *kCapturing = "...";

  AnimeMenu &list = bind_menu_;
  list.SetCursorShown(false);

  int selRow = -1, selChip = -1;
  if (state_ == State::Keybinds) {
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
  layout.kbCaptionAction.set(i18n::Text("settings.binds.action"));
  for (int device = 0; device < kBindDeviceCount; ++device)
    layout.kbCaptionDevice[device].set(BindEntry::DeviceLabel(device));

  const auto setUv = [](AnimeData vb, const HelpUv &fields, const UVRect &r) {
    vb.SetFloat(fields.u0, r.u0);
    vb.SetFloat(fields.v0, r.v0);
    vb.SetFloat(fields.u1, r.u1);
    vb.SetFloat(fields.v1, r.v1);
  };

  list.ForEachSlot([&](int, int index, AnimeData vb) {
    const BindEntry entry = BindAt(index);
    const bool header = entry.cell == BindCell::Header;
    const bool row = entry.Bindable();

    vb.SetFloat("RowVis", row ? 1.0 : -1.0);
    vb.SetFloat("HdrVis", header ? 1.0 : -1.0);
    vb.SetText("Hdr", header ? entry.Label() : std::string());
    const std::string label = row ? entry.Label() : std::string();
    vb.SetText("Name", label);
    vb.SetFloat("LblFW", FitFontW(label, SettingItemTemplate::kLabelFontW,
                                  KeybindItemTemplate::kLabelCellW));
    vb.SetFloat("Dim", DimFor(false));
    if (!row)
      vb.SetString("WndType", kWndNone);

    for (int chip = 0; chip < kBindChipCount; ++chip) {
      const KeybindSlotVars &vars = kKeybindSlotVars[chip];
      vb.SetFloat(vars.capVar, -1.0);
      vb.SetFloat(vars.pairVar, -1.0);
      vb.SetFloat(vars.padCapVar, -1.0);

      if (!row) {
        vb.SetText(vars.textVar, "");
        vb.SetString(vars.wndVar, kWndNone);
        continue;
      }

      const bool on = state_ == State::KeybindCapture &&
                      index == capture_slot_ && chip == capture_chip_;
      const bool fixed = entry.ChipFixed(chip);
      const bool selected = !fixed && index == selRow && chip == selChip;
      const std::string token = entry.ChipToken(chip);
      vb.SetString(vars.wndVar, on || selected ? kWndBtnOn : kWndBtnOff);
      vb.SetColor(vars.colorVar,
                  (on ? kHighlightYellow
                      : fixed ? kFixedGray : rex::ui::colors::kWhite)
                      .ToARGB8());

      if (on) {
        vb.SetText(vars.textVar, kCapturing);
        continue;
      }
      if (token.empty()) {
        vb.SetText(vars.textVar, selected ? "+" : "");
        continue;
      }

      const auto source =
          REX_INTERFACE(rex::hid::IInputSystem)->ParseInputSource(token);
      if (chip >= kBindPadChip) {
        UVRect uv;
        if (source && source->type == SourceKind::kPadButton &&
            Glyphs::Get().PadButtonUV(source->code, uv)) {
          setUv(vb, vars.padUvFields, uv);
          vb.SetFloat(vars.padCapVar, 1.0);
          vb.SetText(vars.textVar, "");
        } else {
          vb.SetText(vars.textVar, entry.ChipLegend(chip));
        }
        continue;
      }

      int key = source ? Glyphs::KeyIndex(*source) : -1;
      int mod = -1;
      if (key >= 0 && source->modifiers != rex::KeyModifiers::kNone) {
        mod = Glyphs::ModifierIndex(source->modifiers);
        if (mod < 0)
          key = -1;
      }
      vb.SetText(vars.textVar, key < 0 ? entry.ChipLegend(chip) : "");
      vb.SetFloat(vars.capVar, key >= 0 && mod < 0 ? 1.0 : -1.0);
      vb.SetFloat(vars.pairVar, key >= 0 && mod >= 0 ? 1.0 : -1.0);
      if (key >= 0) {
        setUv(vb, vars.uvFields, Glyphs::KeyArtUV(key));
        if (mod >= 0)
          setUv(vb, vars.modUvFields, Glyphs::ModifierArtUV(mod));
      }
    }
  });
}

} // namespace bd::engine
