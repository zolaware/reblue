/**
 * @file    engine/menus/title_menu.cpp
 * @brief   Title screen hooks - add "config" and "debug menu" entries.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause - see LICENSE
 */
#include <array>
#include <string_view>

#include "core/i18n.h"
#include "core/logging.h"
#include "embedded.h"
#include <rex/app/app.h>
#include "engine/d2anime/anime_input.h"
#include "engine/d2anime/anime_mount.h"
#include "engine/d2anime/anime_mouse.h"
#include "engine/d2anime/d2anime.h"
#include "engine/game/game.h"
#include "engine/game/sequence_control.h"
#include "engine/graphics/font_raster.h"
#include "engine/graphics/guest_prim.h"
#include "engine/graphics/guest_texlist.h"
#include "engine/graphics/guest_texture.h"
#include "engine/graphics/live_texture_stamp.h"
#include "engine/menus/config_layout.h"
#include "engine/menus/config_menu.h"
#include "engine/menus/screen_fade.h"
#include "engine/menus/title_task.h"
#include "engine/menus/update_prompt.h"
#include "engine/settings/config.h"
#include "engine/settings/game_options.h"
#include "engine/settings/settings.h"
#include "engine/sound/sfx.h"
#include "engine/text/game_text.h"
#include "engine/text/language.h"
#include "gpu/gpu.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <format>
#include <optional>
#include <string>
#include <vector>

#include <rex/ppc/hook.h>
#include <rex/logging/log_category.h>
#include <rex/ppc/context.h>
#include <rex/ppc/stack.h>
#include <rex/kernel/title_runtime.h>
#include <rex/string/text.h>
#include <rex/types.h>
#include <rex/ppc/midasm.h>

using bd::engine::Action;
using bd::engine::ActionButton;
using bd::engine::Button;
using bd::engine::CheckButton;
using bd::engine::SoundEffect;
using bd::engine::TitleTaskState;

REX_IMPORT(__imp__bdColor4fToARGB, Color4fToARGB, u32(u32));
REX_IMPORT(__imp__SequenceHolder__FindSequenceByName, FindSequenceByName,
           u32(u32, u32));
REX_IMPORT(__imp__bdPushTextPrim, PushText,
           void(f64, f64, f64, f64, f64, u32, u32, u32, u32));
REX_IMPORT(__imp__TitleTask_Update, TitleTaskUpdate, void(u32));
REX_IMPORT(__imp__TitleTask__OnChildComplete, TitleTaskOnChildComplete,
           void(u32, u32));

namespace {

namespace addr {
inline constexpr u32 kDebugMenuName = 0x82065130; // "DebugMenu" string
} // namespace addr

// The rows reblue adds to the title menu, on the grid and in the style of the
// rows TitleTask_Draw draws.
struct TitleRowDefaults {
  // Copied from TitleTask_Draw, which puts the top of row i's cursor strip at
  // cursorBaseY + i * entrySpacing and draws a stock row's texture with its
  // top left corner at (textureX, textureTop + i * entrySpacing).
  float cursorBaseY = 528.0f;
  float entrySpacing = 32.0f;
  f64 textureX = 128.0;
  f64 textureTop = 461.0;
  f64 textureZ = 1.0;
  // The disc settings and voice rows' text.
  f32 textGray = 0.7f;
  f64 textZ = 0.0;
  // reblue's own.
  f64 footnoteFontSize = 16.0;
  float rowBandHalfWidth = 320.0f;
};

constexpr TitleRowDefaults kRows{};

// bdPushTextPrim arguments.
constexpr u32 kProportional = 1;
constexpr u32 kTitleFont = 0;

constexpr int kDiscSettingRows =
    static_cast<int>(bd::engine::kDifficultyCount);

// Screen-fade sequencing around the config child. Entering, the title fades
// to black and the config screen cuts in once it is drawn. Leaving, the
// veil snaps to black on the press and then lifts off the title in a fade.
// Either way it holds over the load, so neither the bare child-state backdrop
// nor a popping menu is ever visible.
enum class ConfigFade { None, TitleOut, Hold, Lift };
// The title's own fades run for 30 ticks of the 30 Hz game step.
constexpr f32 kFadeOutSeconds = 1.0f;
constexpr f32 kFadeInSeconds = 1.0f;
constexpr f32 kInstant = 0.05f;
// Counted in updates, since a slow first frame would use up a time limit.
constexpr int kEnterHoldUpdates = 3;

constexpr u32 kSequenceNotRegistered = 0;

struct HostState {
  // Registered id of the engine "DebugMenu" sequence, resolved once at the
  // title. It is only registered when devmode was on at boot.
  u32 debugSeqId = kSequenceNotRegistered;
  bool debugResolved = false;
};

std::optional<HostState> g_host;

struct RowType {
  bd::engine::FontRaster::Style style;
  f32 inkCenterX;
  f32 baselineY;
};

// The stock rows' type, fitted to the conti, new and newplus rows of every
// language in sequence\title\. Tahoma hinted at 104 by 101 px per em, four
// times the size, with the advances of a 103.5 px em plus 14.5 px tracking
// and no kerning, then box filtered.
constexpr u32 kRowTextureW = 1024;
constexpr u32 kRowTextureH = 128;
constexpr const char *kRowFace = "Tahoma";
constexpr RowType kRowType = {{25.875f, 26.0f, 25.25f, 3.625f}, 512.0f, 70.0f};
// Where the host has no Tahoma. Matches the stock ink extents and weight.
constexpr RowType kRowFallbackType = {
    {26.6f, 26.6f, 26.6f, 3.08f}, 512.5f, 69.9f};
constexpr std::array<u8, 3> kRowInk = {181, 174, 181};
// Where the coverage is zero the stock texels are white at zero alpha.
constexpr std::array<u8, 4> kRowClear = {255, 255, 255, 0};
// TitleTask_Draw draws every stock row untinted.
constexpr u32 kRowColor = 0xFFFFFFFF;

struct AddedRow {
  const char *texture;
  const char *label;
};

// In TitleRowTextures::Row order. A texlist entry holds a name of 19
// characters at most.
constexpr AddedRow kAddedRows[] = {
    {"rb_config_logo", "title.config"},
    {"rb_debug_logo", "title.debug_menu"},
    {"rb_exit_logo", "title.exit"},
};
constexpr const char *kRowDir = "sequence\\title\\";
constexpr const char *kRowMount = "ui:title-rows";

// The rows reblue adds, drawn the way TitleTask_Draw draws the stock ones.
// Each is a texture under sequence\title\, composed from the [title] labels.
// They load once per run and are restamped when the language changes.
class TitleRowTextures {
public:
  enum class Row : u32 { Config, DebugMenu, Exit };

  static TitleRowTextures &Get() {
    static TitleRowTextures s;
    return s;
  }

  // Every title update from the press start screen on. The textures load
  // before the menu shows.
  void Update() {
    bd::engine::GameText::Get().SyncLocale();
    const u32 locale = bd::I18N::Get().Locale();
    if (!published_) {
      published_ = true;
      locale_ = locale;
      bd::engine::LayoutMount mount;
      for (const AddedRow &row : kAddedRows)
        mount.AddRaw(std::format("{}{}.dds", kRowDir, row.texture),
                     [label = row.label] { return Compose(label); });
      mount.Publish(kRowMount);
    }

    if (!list_.Poll() || locale == locale_)
      return;
    locale_ = locale;
    for (size_t i = 0; i < std::size(kAddedRows); ++i) {
      stamps_[i].Sync(kAddedRows[i].texture, locale,
                      [label = kAddedRows[i].label] { return Compose(label); });
    }
  }

  void Draw(Row row, u32 index) const {
    if (!list_.Ready())
      return;
    list_.Select(static_cast<u32>(row));
    PrimDrawRect2D(kRows.textureX,
                   kRows.textureTop + kRows.entrySpacing * index,
                   kRows.textureZ, kRowTextureW, kRowTextureH, kRowColor);
  }

  // After the title unloaded.
  void Reset() {
    list_.Reset();
    for (bd::engine::LiveTextureStamp &stamp : stamps_)
      stamp = {};
    published_ = false;
  }

private:
  // Runs on whichever thread reads the file, as well as the title's.
  static std::vector<u8> Compose(const char *label) {
    constexpr auto kFont = bd::Embedded("fonts/HelveticaNeueRoman.otf");
    static const bd::engine::FontRaster tahoma =
        bd::engine::FontRaster::Host(kRowFace);
    static const bd::engine::FontRaster fallback(kFont.bytes());
    const bd::engine::FontRaster &raster = tahoma ? tahoma : fallback;
    const RowType &type = tahoma ? kRowType : kRowFallbackType;
    const std::vector<u8> coverage = raster.Coverage(
        rex::string::ToUTF16(bd::I18N::Get().Text(label)), type.style,
        kRowTextureW, kRowTextureH, type.inkCenterX, type.baselineY);

    std::vector<u8> rgba(coverage.size() * 4);
    for (size_t i = 0; i < coverage.size(); ++i) {
      u8 *texel = rgba.data() + i * 4;
      if (!coverage[i]) {
        std::memcpy(texel, kRowClear.data(), kRowClear.size());
        continue;
      }
      std::memcpy(texel, kRowInk.data(), kRowInk.size());
      texel[3] = coverage[i];
    }
    return bd::engine::BuildGuestTexture(rgba, kRowTextureW, kRowTextureH);
  }

  bd::engine::Texlist list_{kRowDir,
                            {kAddedRows[0].texture, kAddedRows[1].texture,
                             kAddedRows[2].texture}};
  bd::engine::LiveTextureStamp stamps_[std::size(kAddedRows)];
  u32 locale_ = 0;
  bool published_ = false;
};

bool DebugMenuAvailable() {
  return g_host->debugSeqId != kSequenceNotRegistered;
}

// With saves the engine rows are Load=0, New=1, and NG+=2 when isXboxLive.
// Without saves the engine still draws New Game at row 1 (new_logo_xx loads
// unconditionally in TitleTask__Construct), and row 0 stays unused so the
// cursor never reaches the hidden Load row.
u32 ConfigIndex(const bd::engine::TitleTask &title) {
  u32 idx = 2;
  if (title.HasSaveData() && title.IsXboxLive())
    idx++;
  return idx;
}

// "debug menu" sits one row below "config".
u32 DebugMenuIndex(const bd::engine::TitleTask &title) {
  return ConfigIndex(title) + 1;
}

// "exit" is always the last row: below "debug menu" when present, else
// "config".
u32 ExitIndex(const bd::engine::TitleTask &title) {
  return ConfigIndex(title) + (DebugMenuAvailable() ? 2 : 1);
}

// Engine dpad handling in the menu state is gated on hasSaveData, so the
// no-save menu drives the cursor here. Valid rows: 1 (New Game) .. ExitIndex.
void NavigateNoSaveMenu(bd::engine::TitleTask title) {
  if (title.State() != TitleTaskState::Menu)
    return;
  if (title.HasSaveData())
    return;

  u32 cursor = title.Cursor();
  u32 last = ExitIndex(title);
  u32 next = cursor;
  if (CheckButton(Button::Down))
    next = cursor >= last ? 1 : cursor + 1;
  else if (CheckButton(Button::Up))
    next = cursor <= 1 ? last : cursor - 1;

  if (next != cursor) {
    title.SetCursor(next);
    SoundEffect::Play(SoundEffect::kCursor);
  }
}

// The title rows are not an AnimeMenu, so the hover engine never sees them.
// Row i is an entrySpacing band centered on cursorBaseY + i * entrySpacing,
// and every label is centered horizontally. The band tiles exactly, so a point
// maps to at most one row. The disc settings and voice picks after New Game
// draw their rows on the same grid.
constexpr int kNoRow = -1;

int PointerRow() {
  f32 x = 0.0f;
  f32 y = 0.0f;
  if (!bd::engine::MenuMouse::CursorInMenuSpace(x, y))
    return kNoRow;

  const float centerX = bd::gpu::kDesignCanvasWidth * 0.5f;
  if (x < centerX - kRows.rowBandHalfWidth ||
      x > centerX + kRows.rowBandHalfWidth)
    return kNoRow;

  const float top = kRows.cursorBaseY - kRows.entrySpacing * 0.5f;
  if (y < top)
    return kNoRow;
  return static_cast<int>((y - top) / kRows.entrySpacing);
}

// The engine applies both picks only on frames without a confirm, so a hover
// applies its row itself. Otherwise a click on the frame the pointer reaches
// a row would confirm the one before it.
bool HoverPick(bd::engine::TitleTask title, TitleTaskState state, int row) {
  if (state == TitleTaskState::DiscSettings) {
    if (row >= kDiscSettingRows ||
        static_cast<u32>(row) == title.DiscSetting())
      return false;
    title.SetDiscSetting(static_cast<u32>(row));
    bd::engine::Config::Get().SetDifficulty(
        static_cast<bd::engine::Difficulty>(row));
    return true;
  }
  if (row >= bd::engine::Language().VoiceCount() ||
      static_cast<u32>(row) == title.VoicePick())
    return false;
  title.SetVoicePick(static_cast<u32>(row));
  bd::engine::GameOptions::Get().SetEngineVoiceType(row + 1);
  return true;
}

bool HoverMenuRow(bd::engine::TitleTask title, int row) {
  // Row 0 is Load, which the engine hides and skips without save data.
  const int first = title.HasSaveData() ? 0 : 1;
  const int last = static_cast<int>(ExitIndex(title));
  if (row < first || row > last)
    return false;
  if (static_cast<u32>(row) == title.Cursor())
    return false;
  title.SetCursor(static_cast<u32>(row));
  return true;
}

void HoverTitleRows(bd::engine::TitleTask title) {
  const TitleTaskState state = title.State();
  // TitleTask__PollInputStart reads Start, A and B from the pad words. The
  // screen has no rows to hover.
  if (state == TitleTaskState::PressStart) {
    bd::engine::MenuMouse::Get().MarkInputOwned(bd::engine::InputOwner::Menu);
    return;
  }
  if (state != TitleTaskState::Menu && state != TitleTaskState::DiscSettings &&
      state != TitleTaskState::VoicePick)
    return;

  // Above the pointer gates, the way the battle's target step does it: this
  // says a list is taking menu input, not that the mouse is driving it. Nothing
  // else publishes it here, since these rows are not an AnimeMenu, which left
  // escape reading as the field's camp button and the arrow keys as the right
  // stick on the one screen that is nothing but a menu.
  if (!bd::engine::MenuMouse::Get().Claim(bd::engine::InputOwner::Menu, false))
    return;

  const int row = PointerRow();
  if (row == kNoRow)
    return;

  const bool moved = state == TitleTaskState::Menu
                         ? HoverMenuRow(title, row)
                         : HoverPick(title, state, row);
  if (moved)
    bd::engine::MenuMouse::Get().PlayCursorMove();
}

// A d2anime message row always draws a drop shadow. Text pushed through
// bdPushTextPrim, like the stock copyright lines, has none.
void PushTitleText(f32 x, f32 y, f64 size, std::u16string_view text) {
  rex::ppc::StackFrame frame;

  // bdColor4fToARGB reads big-endian floats in {r, g, b, a} order.
  const std::array<be_f32, 4> be_color = {kRows.textGray, kRows.textGray,
                                          kRows.textGray, 1.0f};
  const u32 color = Color4fToARGB(frame.Push(be_color).GetGuestAddress());
  const u32 strAddr = frame.PushWideString(text).GetGuestAddress();

  PushText(x, y, kRows.textZ, size, size, strAddr, color, kProportional,
           kTitleFont);
}

// The disc settings rows' gray at a smaller size, right-aligned in the bottom
// right corner, below and right of the copyright lines.
void DrawVersionFootnote() {
  using bd::engine::VersionFootnote;
  static const std::u16string text =
      rex::string::ToUTF16(VersionFootnote::Text());
  const f32 textW =
      bd::engine::AnimeData::TextWidth(text, kRows.footnoteFontSize);
  const f32 x = bd::engine::kScreenW - VersionFootnote::kMargin - textW;
  const f32 y =
      static_cast<f32>(bd::engine::kScreenH - VersionFootnote::kMargin -
                       kRows.footnoteFontSize);
  PushTitleText(x, y, kRows.footnoteFontSize, text);
}

class TitleSettings {
public:
  static TitleSettings &Get() {
    static TitleSettings s;
    return s;
  }

  bool Press(bd::engine::TitleTask &title) {
    if (fade_ != ConfigFade::None)
      return true;
    if (title.Cursor() != ConfigIndex(title))
      return false;
    fade_ = ConfigFade::TitleOut;
    bd::engine::ScreenFade::Get().FadeTo(1.0f, kFadeOutSeconds);
    return true;
  }

  void Update(bd::engine::TitleTask title) {
    auto &fade = bd::engine::ScreenFade::Get();

    if (fade_ == ConfigFade::TitleOut && fade.IsOpaque()) {
      title.SetState(TitleTaskState::ChildRunning);
      create_ = true;
      shownUpdates_ = 0;
      fade_ = ConfigFade::Hold;
    }
    if (fade_ == ConfigFade::Lift && fade.IsClear())
      fade_ = ConfigFade::None;

    if (closing_) {
      closing_ = false;

      menu_.Destroy();

      title.ClearChild();
      title.SetState(TitleTaskState::Menu);
      exitHoldStart_ = std::chrono::steady_clock::now();
    }

    if (create_) {
      create_ = false;

      menu_.Create(title, bd::engine::ConfigMenu::Surface::Title,
                   &__imp__TitleTask_Update);

      if (!menu_.IsActive()) {
        REXBD_ERROR("config Create failed, restoring the menu state");
        title.SetState(TitleTaskState::Menu);
        fade.FadeTo(0.0f, kFadeInSeconds);
        fade_ = ConfigFade::Lift;
      } else {
        title.SetState(TitleTaskState::ChildRunning);
      }
    }

    if (menu_.IsActive()) {
      auto *state = rex::kernel::ThreadState::Get();
      menu_.Update(*state->GetContext());

      if (fade_ == ConfigFade::Hold && menu_.IsOnScreen() &&
          ++shownUpdates_ > kEnterHoldUpdates) {
        fade.FadeTo(0.0f, kInstant);
        fade_ = ConfigFade::None;
      }

      if (menu_.IsClosing() && fade_ != ConfigFade::Hold) {
        fade.FadeTo(1.0f, kInstant);
        closing_ = true;
        fade_ = ConfigFade::Hold;
      }
      return;
    }

    constexpr auto kExitHold = std::chrono::milliseconds(70);
    if (fade_ == ConfigFade::Hold &&
        std::chrono::steady_clock::now() - exitHoldStart_ >= kExitHold) {
      fade.FadeTo(0.0f, kFadeInSeconds);
      fade_ = ConfigFade::Lift;
    }
  }

  bool ChildComplete(u32 titleVA, u32 child) {
    if (!menu_.IsActive() || child != menu_.TaskAddr())
      return false;
    bd::engine::TitleTask(titleVA).ClearChild();
    menu_.Destroy();
    return true;
  }

  bool Holding() const {
    return menu_.IsActive() || fade_ == ConfigFade::TitleOut ||
           fade_ == ConfigFade::Hold;
  }

  void Reset() {
    menu_.Reset();
    create_ = false;
    closing_ = false;
    fade_ = ConfigFade::None;
    exitHoldStart_ = {};
  }

private:
  bd::engine::ConfigMenu menu_;
  bool create_ = false;
  bool closing_ = false;
  ConfigFade fade_ = ConfigFade::None;
  int shownUpdates_ = 0;
  std::chrono::steady_clock::time_point exitHoldStart_{};
};

} // namespace

void bd::engine::TitleTask::AttachTitle() { g_host.emplace(); }

void bd::engine::TitleTask::DetachTitle() {
  TitleSettings::Get().Reset();
  TitleRowTextures::Get().Reset();
  g_host.reset();
}

REX_MIDASM_HOOK(bdTitleActionButtonHook, (PPCRegister &r5)) {
  Action action;
  if (r5.u32 == static_cast<u32>(Button::A))
    action = Action::Confirm;
  else if (r5.u32 == static_cast<u32>(Button::B))
    action = Action::Cancel;
  else
    return;
  r5.u32 = static_cast<u32>(ActionButton(action));
}
REX_MIDASM_AT(bdTitleActionButtonHook, kbdTitleActionButtonHook_1, before, r5);
REX_MIDASM_AT(bdTitleActionButtonHook, kbdTitleActionButtonHook_2, before, r5);
REX_MIDASM_AT(bdTitleActionButtonHook, kbdTitleActionButtonHook_3, before, r5);
REX_MIDASM_AT(bdTitleActionButtonHook, kbdTitleActionButtonHook_4, before, r5);
REX_MIDASM_AT(bdTitleActionButtonHook, kbdTitleActionButtonHook_5, before, r5);
REX_MIDASM_AT(bdTitleActionButtonHook, kbdTitleActionButtonHook_6, before, r5);

// Extend the cursor wrap past the custom rows: +1 config, +1 "debug menu" when
// present, +1 "exit". Fires only when hasSaveData.
REX_MIDASM_HOOK(bdTitleNavBoundsHook, (PPCRegister &r30)) {
  r30.u64 += DebugMenuAvailable() ? 3 : 2;
}
REX_MIDASM_AT(bdTitleNavBoundsHook, kbdTitleNavBoundsHook, before, r30);

// Force the navigable menu state instead of the direct
// disc settings/language/DeviceSelect jump. Cursor is 1 (New Game row),
// and hasSaveData stays 0 so the Load and New Game+ rows remain hidden and save
// creation reverts the title on its own.
REX_MIDASM_BRANCH(bdTitleNoSaveMenuHook, (PPCRegister &r11)) {
  r11.u64 = static_cast<u32>(TitleTaskState::Menu);
  return true;
}
REX_MIDASM_AT(bdTitleNoSaveMenuHook, kbdTitleNoSaveMenuHook, before,
              kbdTitleNoSaveMenuHook_Target, r11);

// B in the back states computes next state (hasSaveData != 0) + 1, which is 1
// (press start) with no saves. Force the menu state so B returns to it.
namespace {
void ForceMenuOnNoSaveBack(PPCRegister &r11, PPCRegister &r31) {
  if (!bd::engine::TitleTask(r31.u32).HasSaveData())
    r11.u64 = static_cast<u32>(TitleTaskState::Menu);
}
} // namespace

REX_MIDASM_HOOK(bdTitleNoSaveBackHook7, (PPCRegister &r11, PPCRegister &r31)) {
  ForceMenuOnNoSaveBack(r11, r31);
}
REX_MIDASM_AT(bdTitleNoSaveBackHook7, kbdTitleNoSaveBackHook7, before, r11,
              r31);

REX_MIDASM_HOOK(bdTitleNoSaveBackHook6, (PPCRegister &r11, PPCRegister &r31)) {
  ForceMenuOnNoSaveBack(r11, r31);
}
REX_MIDASM_AT(bdTitleNoSaveBackHook6, kbdTitleNoSaveBackHook6, before, r11,
              r31);

// Draw the custom rows after the original draw, only in the menu state.
REX_DETOUR(TitleTask_Draw, void, (u32 titleVA)) {
  const bd::engine::TitleTask title(titleVA);
  original(titleVA);

  const TitleTaskState state = title.State();
  // Hidden while a child screen runs. The Config page draws its own.
  if (state != TitleTaskState::ChildRunning)
    DrawVersionFootnote();
  if (state != TitleTaskState::Menu)
    return;

  using Row = TitleRowTextures::Row;
  const TitleRowTextures &rows = TitleRowTextures::Get();
  rows.Draw(Row::Config, ConfigIndex(title));
  if (DebugMenuAvailable())
    rows.Draw(Row::DebugMenu, DebugMenuIndex(title));
  rows.Draw(Row::Exit, ExitIndex(title));
}

// "debug menu" writes the "DebugMenu" sequence id to nextSeqId, as LoadGame
// does.
REX_MIDASM_BRANCH(bdTitleModsDispatchHook, (u32 titleVA)) {
  bd::engine::TitleTask title(titleVA);
  if (TitleSettings::Get().Press(title))
    return true;

  u32 cursor = title.Cursor();

  if (DebugMenuAvailable() && cursor == DebugMenuIndex(title)) {
    title.SetNextSeqId(g_host->debugSeqId);
    return true;
  }

  if (cursor == ExitIndex(title)) {
    rex::app::RequestShutdown(0);
  }

  return false;
}
REX_MIDASM_AT(bdTitleModsDispatchHook, kbdTitleModsDispatchHook, before,
              kbdTitleModsDispatchHook_Target, r31);

void TitleTaskOnChildComplete_hook(u32 titleVA, u32 childTask) {
  if (TitleSettings::Get().ChildComplete(titleVA, childTask)) {
    // Skip the original: it would copy garbage from nextSeqId.
    return;
  }

  TitleTaskOnChildComplete(titleVA, childTask);
}
REX_HOOK(TitleTask__OnChildComplete, TitleTaskOnChildComplete_hook);

void TitleTaskUpdate_hook(u32 titleVA) {
  bd::engine::TitleTask title(titleVA);

  // Resolve the built-in "DebugMenu" sequence id once. Only registered when
  // debugMenuBoot was set at boot (devmode), so 0 keeps the row hidden.
  if (!g_host->debugResolved) {
    u32 seqCtrl = bd::engine::Game::Get().SequenceControl().Address();
    if (seqCtrl) {
      g_host->debugResolved = true;
      g_host->debugSeqId = FindSequenceByName(seqCtrl, addr::kDebugMenuName);
    }
  }

  TitleRowTextures::Get().Update();

  auto &settings = TitleSettings::Get();
  settings.Update(title);
  if (settings.Holding())
    return;

  // The last frame before the original asks the content task to load
  // downloadable content, which is the deadline for answering about it.
  if (title.State() == TitleTaskState::ChildRunning && !title.HasChild() &&
      bd::engine::UpdatePrompt::Get().Hold(title))
    return;

  NavigateNoSaveMenu(title);
  HoverTitleRows(title);
  if (title.State() == TitleTaskState::VoicePick) {
    const i32 voice = bd::engine::GameOptions::Get()
                          .Value<bd::engine::Option::VoiceType>();
    if (voice >= 1)
      title.SetVoicePick(static_cast<u32>(voice - 1));
  }
  TitleTaskUpdate(titleVA);
}
REX_HOOK(TitleTask_Update, TitleTaskUpdate_hook);
