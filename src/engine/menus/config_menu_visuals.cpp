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
#include "engine/menus/achievements_layout.h"
#include "engine/menus/config_layout.h"
#include "engine/menus/config_menu_data.h"
#include "core/cvar_table.h"
#include "engine/settings.h"
#include "platform/platform.h"

#include <algorithm>

#include <rex/string/text.h>
#include <rex/types.h>
#include <rex/ui/style.h>

namespace bd::engine {

namespace {

constexpr rex::ui::Color kHighlightYellow = rex::ui::Color::FromARGB8(0xFFFFDC00u);
constexpr rex::ui::Color kReorderGold = rex::ui::Color::FromARGB8(0xFFFFD700u);
constexpr rex::ui::Color kFixedGray = rex::ui::Color::FromARGB8(0xFFA0A0A0u);
constexpr double kDimAlpha = 90.0, kFullAlpha = 255.0;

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

} // namespace

void ConfigMenu::UpdateDetailPanel(int index) {
  const auto &info = vfs::VFS::Get().Mods().At(static_cast<size_t>(index));

  task_.SetFloat("detail.start", 1.0);
  task_.SetText("detail.Author", info.author.empty()
                                     ? i18n::Text("menu.detail.unknown_author")
                                     : info.author);
  task_.SetText("detail.Version",
                info.version.empty() ? std::string("-") : info.version);
  task_.SetText("detail.Created",
                info.created.empty() ? std::string("-") : info.created);
  SetPanelLines("detail.Desc",
                info.description.empty()
                    ? i18n::Text("menu.detail.no_description")
                    : info.description,
                DetailTemplate::kDescLines);

  if (info.image.empty()) {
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
  if (index < 0 || index >= static_cast<int>(dlc.Count()))
    return;

  const auto &info = dlc.At(static_cast<size_t>(index));

  task_.SetFloat("dlcdetail.start", 1.0);
  SetPanelLines("dlcdetail.Desc", info.description,
                DlcDetailTemplate::kDescLines);
}

void ConfigMenu::SetPanelLines(const char *varPrefix, const std::string &text,
                               int lineCount) {
  const auto lines = AnimeData::WrapText(text, kPanelTextFontW,
                                         static_cast<f32>(kPanelTextW),
                                         static_cast<size_t>(lineCount));
  for (int i = 0; i < lineCount; ++i)
    task_.SetText(std::format("{}{}", varPrefix, i).c_str(),
                  i < static_cast<int>(lines.size()) ? lines[i]
                                                     : std::string());
}

void ConfigMenu::HideDLCDetail() { task_.SetFloat("dlcdetail.start", -1.0); }

void ConfigMenu::UpdateLanguageDetail(int index) {
  if (index < 0 || index >= static_cast<int>(LanguageCount())) {
    HideDLCDetail();
    return;
  }

  task_.SetFloat("dlcdetail.start", 1.0);
  task_.SetText("dlcdetail.Desc0", LanguageKinds(index));
  task_.SetText("dlcdetail.Desc1",
                i18n::Fmt("menu.language.on_disk", LanguageSize(index)));
  task_.SetText("dlcdetail.Desc2",
                LanguageRemovable(index)
                    ? std::string()
                    : i18n::Text("menu.language.required"));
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
  const auto lines =
      AnimeData::WrapText(text, kRowDescFontW, kRowDescW, 2);
  const std::string first = lines.empty() ? std::string() : lines[0];
  const std::string second = lines.size() > 1 ? lines[1] : std::string();
  // One line sits centered in the band under the list, two lines fill it.
  const bool single = second.empty();
  layout.rowDescC.set(single ? first : std::string());
  layout.rowDesc0.set(single ? std::string() : first);
  layout.rowDesc1.set(second);
}

void ConfigMenu::UpdateAchvRowDesc(int cursor) {
  const auto &rows = Achievements::Get().Rows();
  SetRowDesc(cursor >= 0 && cursor < static_cast<int>(rows.size())
                 ? rows[cursor].desc
                 : std::string());
}

void ConfigMenu::UpdateSettingsRowDesc(int slot) {
  SetRowDesc(SettingsDescription(settings_page_,
                                 SettingsSlotToRow(settings_page_, slot)));
}

void ConfigMenu::UpdateFooter() {
  switch (state_) {
  case State::Section:
    SetFooter({.a = "footer.select",
               .b = surface_ == Surface::InGame ? "footer.back"
                                                : "footer.exit"});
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
  case State::DLCList:
    if (vfs::VFS::Get().DLC().Count() == 0)
      SetFooter({.b = "footer.back",
                 .back = "footer.install_dlc",
                 .backBind = Action::InstallContent});
    else
      SetFooter({.b = "footer.back",
                 .x = "footer.delete",
                 .y = "footer.toggle",
                 .back = "footer.install_dlc",
                 .xBind = Action::DeleteContent,
                 .yBind = Action::ToggleContent,
                 .backBind = Action::InstallContent});
    break;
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
    const int cursor = SettingsSlotToRow(settings_page_, slot);
    const bool action =
        cursor >= 0 && SettingsRowUi(settings_page_, cursor) == RowUi::Action &&
        !SettingsDisabled(settings_page_, cursor);
    SetFooter({.a = action ? "footer.configure" : nullptr, .b = "footer.back"});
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
    fillNames(dlclist_menu_, dlc.Count(),
              [&](size_t i) { return dlc.At(i).display_name; },
              "menu.list.no_dlc");
  } else if (content == State::LangList || content == State::LangAdd ||
             content == State::LangPick || content == State::LangJob ||
             content == State::LangNotice) {
    fillNames(langlist_menu_, LanguageCount(),
              [](size_t i) { return LanguageName(static_cast<int>(i)); },
              "menu.list.no_languages");
  } else if (content == State::AchvList) {
    AchievementRowTemplate::PopulateNames(achvlist_menu_);
  }
}

void ConfigMenu::RefreshAchvVisuals() {
  AchievementRowTemplate::RefreshVisuals(achvlist_menu_);
}

void ConfigMenu::RefreshModVisuals() {
  const u32 enColor = modlist_menu_.EnableColor();
  const u32 disColor = modlist_menu_.DisableColor();

  modlist_menu_.ForEachRow(vfs::VFS::Get().Mods().Count(), [&](int slot, int i, AnimeData vb) {
    const bool enabled =
        vfs::VFS::Get().Mods().IsEnabled(static_cast<size_t>(i));
    const bool carried = state_ == State::Reorder && i == reorder_origin_;
    modlist_menu_.SetToggleRow(
        slot, vb, enabled,
        carried ? kReorderGold.ToARGB8() : (enabled ? enColor : disColor));
  });
}

void ConfigMenu::RefreshDLCVisuals() {
  const u32 enColor = dlclist_menu_.EnableColor();
  const u32 disColor = dlclist_menu_.DisableColor();

  dlclist_menu_.ForEachRow(vfs::VFS::Get().DLC().Count(), [&](int slot, int i, AnimeData vb) {
    const bool enabled = IsDLCEnabled(i);
    dlclist_menu_.SetToggleRow(slot, vb, enabled,
                               enabled ? enColor : disColor);
  });
}

// Re-applied every frame (engine async init resets template vars): each row
// shows its label plus a button strip, a fill bar slider (continuous or
// stepped), or a single action button. Restart-bound rows get a yellow label,
// matching the page footnote.
void ConfigMenu::RefreshSettingsVisuals() {
  const auto page = settings_page_;

  const auto hideButtons = [](AnimeData vb) {
    for (const auto &opt : kSettingOptVars)
      vb.SetFloat(opt.vis, -1.0);
  };

  const auto row = [&](int, int slot, AnimeData vb) {
    const int i = SettingsSlotToRow(page, slot);
    if (i < 0) {
      hideButtons(vb);
      vb.SetFloat("SldVis", -1.0);
      vb.SetFloat("RowVis", -1.0);
      vb.SetFloat("HdrVis", 1.0);
      vb.SetText("Hdr", SettingsSlotHeader(page, slot));
      return;
    }
    vb.SetFloat("RowVis", 1.0);
    vb.SetFloat("HdrVis", -1.0);

    const auto ui = SettingsRowUi(page, i);
    const bool slider = ui == RowUi::Slider || ui == RowUi::SliderSteps;
    const bool disabled = SettingsDisabled(page, i);
    const std::string label = SettingsLabel(page, i);
    vb.SetText("Name", label);
    vb.SetFloat("LblFW",
                FitFontW(label, SettingItemTemplate::kLabelFontW,
                         SettingItemTemplate::kLabelCellW));
    vb.SetColor("LblCol",
                (SettingsRestartBound(page, i) ? kHighlightYellow
                                               : rex::ui::colors::kWhite)
                    .ToARGB8());
    vb.SetFloat("Dim", DimFor(disabled));
    const int rowOpts =
        ui == RowUi::Action ? 1 : SettingsOptionCount(page, i);
    vb.SetFloat("RowW", SettingItemTemplate::RowWidth(slider, rowOpts));

    if (slider) {
        hideButtons(vb);
        const double frac = SettingsSliderFraction(page, i);

        constexpr double kThumbMargin = 2.0;
        constexpr double kThumbTravel = SettingItemTemplate::kSliderWidth - (kThumbMargin * 2.0);

        const double fill = frac * SettingItemTemplate::kSliderWidth;
        const double thumbTravelOffset = kThumbMargin + (frac * kThumbTravel);

        vb.SetFloat("SldVis", 1.0);
        vb.SetFloat("SldFill", fill);
        vb.SetFloat("SldRate", frac);
        vb.SetFloat("SldThumbTravel", thumbTravelOffset);
        const std::string value = SettingsValueText(page, i);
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
      const std::string text = i18n::Text("footer.configure");
      vb.SetText(opt.name, text);
      vb.SetFloat(opt.fontW,
                  FitFontW(text, SettingItemTemplate::kValueFontW,
                           SettingItemTemplate::kButtonCellW));
      vb.SetString(opt.wnd, kWndBtnOff);
      vb.SetFloat(opt.dim, DimFor(disabled));
      return;
    }

    const int optCount = SettingsOptionCount(page, i);
    // The strip is as wide as the row, so anything past this would be lost
    // silently. Such a row belongs on a slider.
    if (optCount > SettingItemTemplate::kMaxOpts) {
      static rex::log::OncePerKey<1> warned;
      REXBD_WARN_ONCE(warned, 0,
                      "config row '{}' has {} options, {} fit in a button strip",
                      SettingsLabel(page, i), optCount,
                      SettingItemTemplate::kMaxOpts);
    }
    const int sel = SettingsSelectedOption(page, i);
    for (int k = 0; k < SettingItemTemplate::kMaxOpts; ++k) {
      const auto &opt = kSettingOptVars[k];
      if (k >= optCount) {
        vb.SetFloat(opt.vis, -1.0);
        continue;
      }
      vb.SetFloat(opt.vis, 1.0);
      const std::string text = SettingsOptionText(page, i, k);
      vb.SetText(opt.name, text);
      vb.SetFloat(opt.fontW,
                  FitFontW(text, SettingItemTemplate::kValueFontW,
                           SettingItemTemplate::kButtonCellW));
      vb.SetString(opt.wnd, (!disabled && k == sel) ? kWndBtnOn : kWndBtnOff);
      vb.SetFloat(opt.dim,
                  DimFor(disabled || SettingsOptionDisabled(page, i, k)));
    }
  };

  CurrentSettingsList().ForEachRow(SettingsSlotCount(page), row);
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
  for (int page = 0; page < kBindPageCount; ++page) {
    layout.kbTabLabel[page].set(BindEntry::PageLabel(page));
    layout.kbTabWnd[page].set(page == bind_page_ ? kWndBtnOn : kWndBtnOff);
  }

  const std::string keysCaption = i18n::Text("settings.binds.keys");
  const std::string padCaption = i18n::Text("settings.binds.pad");

  list.ForEachTemplate([&](int gridSlot, AnimeData vb) {
    const BindEntry entry = BindAt(gridSlot);
    const bool header = entry.cell == BindCell::Header;
    const bool row = entry.Bindable();

    vb.SetFloat("RowVis", row ? 1.0 : -1.0);
    vb.SetFloat("HdrVis", header ? 1.0 : -1.0);
    vb.SetText("Hdr", header ? entry.Label() : std::string());
    vb.SetText("HdrKeys", header ? keysCaption : std::string());
    vb.SetText("HdrPad", header ? padCaption : std::string());
    vb.SetText("Name", row ? entry.Label() : std::string());
    vb.SetFloat("Dim", DimFor(false));
    vb.SetFloat(kKeybindPadCapVar, -1.0);
    if (!row)
      vb.SetString("WndType", "NOWINDOW");

    const auto setUv = [&](const HelpUv &fields, const UVRect &r) {
      vb.SetFloat(fields.u0, r.u0);
      vb.SetFloat(fields.v0, r.v0);
      vb.SetFloat(fields.u1, r.u1);
      vb.SetFloat(fields.v1, r.v1);
    };

    for (int chip = 0; chip < KeybindItemTemplate::kChipCount; ++chip) {
      const KeybindSlotVars &vars = kKeybindSlotVars[chip];
      vb.SetFloat(vars.capVar, -1.0);
      vb.SetFloat(vars.pairVar, -1.0);

      if (!row) {
        vb.SetString(vars.wndVar, "NOWINDOW");
        vb.SetText(vars.textVar, "");
        continue;
      }

      const bool on = state_ == State::KeybindCapture &&
                      gridSlot == capture_slot_ && chip == capture_chip_;
      const bool fixed = entry.ChipFixed(chip);
      const bool selected =
          !fixed && gridSlot == selRow && chip == selChip;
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

      if (chip == kBindPadChip) {
        const auto source = bd::platform::HID().ParseInputSource(token);
        UVRect uv;
        if (source && source->type == SourceKind::kPadButton &&
            Glyphs::Get().PadButtonUV(source->code, uv)) {
          setUv(kKeybindPadUv.uv, uv);
          vb.SetFloat(kKeybindPadCapVar, 1.0);
          vb.SetText(vars.textVar, "");
        } else {
          vb.SetText(vars.textVar, entry.ChipLegend(chip));
        }
        continue;
      }

      const auto source = bd::platform::HID().ParseInputSource(token);
      int key = source ? KeyIndex(*source) : -1;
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
        setUv(vars.uvFields, Glyphs::KeyArtUV(key));
        if (mod >= 0)
          setUv(vars.modUvFields, Glyphs::ModifierArtUV(mod));
      }
    }
  });
}

} // namespace bd::engine
