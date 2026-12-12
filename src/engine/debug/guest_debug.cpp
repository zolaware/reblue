/**
 * @file    engine/debug/guest_debug.cpp
 * @brief   Engine debug tooling: devmode config overlay (Mindows), keyboard
 *          bridge, sound trigger draw teardown guard.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause - see LICENSE
 */
#include "core/cvar_table.h"
#include "core/logging.h"
#include "core/mem.h"
#include "core/parse.h"
#include "engine/chara/field_player_entity.h"
#include "engine/cutscene/cutscene_pause.h"
#include "engine/debug/mindows.h"
#include "engine/game/game.h"
#include "engine/graphics/frame_clock.h"
#include "engine/script/script_man_task.h"
#include "engine/settings/config.h"
#include "engine/settings/game_options.h"
#include "engine/settings/settings.h"
#include "platform/platform.h"
#include "reblue_addresses.h"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include <rex/kernel/thread_state.h>
#include <rex/kernel/title_debug_output.h>
#include <rex/ppc/hook.h>
#include <rex/ppc/image.h>
#include <rex/logging/log_category.h>
#include <rex/ppc/midasm.h>
#include <rex/types.h>
#include <rex/utility.h>
#include <rex/string/text.h>

namespace bd::engine {

namespace {

// Engine sound debug globals (retail-present, drawn by the Mindows debug text
// path).
struct SoundDebugGlobals_t {
  be_u32 cue_monitor_mode; // 0/1/2
  be_u32 peak_meter;       // output peak-meter overlay enable
  be_u32 peak_meter_db;    // peak-meter dB readout enable
};
static_assert(offsetof(SoundDebugGlobals_t, cue_monitor_mode) == 0x00);
static_assert(offsetof(SoundDebugGlobals_t, peak_meter) == 0x04);
static_assert(offsetof(SoundDebugGlobals_t, peak_meter_db) == 0x08);
REX_STATIC_ASSERT_SIZE(SoundDebugGlobals_t, 0x0C);

} // namespace

namespace addr {

REX_GUEST_GLOBAL(SoundDebugGlobals_t, kSoundDebugGlobals, 0x82DC9820);

// Return addresses of callers that use the compiled-out printf as a plain
// return-1 function, the last being the error task's own call.
constexpr const rex::ppc::NamedAddress *kPlainReturnCallers[] = {
    &kPlainReturnCaller_1, &kPlainReturnCaller_2, &kPlainReturnCaller_3,
    &kPlainReturnCaller_4, &kPlainReturnCaller_5, &kPlainReturnCaller_6,
};

constexpr u32 kSoundBankReadFormats[] = {
    0x8206CBC8, 0x8206CD4C, 0x8206CD88, 0x8206CDC0, 0x8206CE74, 0x8206CEA4,
};

constexpr u32 kRDataBegin = 0x82000400;
constexpr u32 kRDataEnd = 0x8209F458;
constexpr u32 kStackWindow = 0x10000;

} // namespace addr

namespace {

// The Alt+key chars bdPadLogDebugHandler acts on.
constexpr u16 kPadLogStopKey = 0x1B;
constexpr u16 kPadLogRecordKey = 0x70;
constexpr u16 kPadLogPlayKey = 0x71;
constexpr u16 kPadLogSaveKey = 0x72;
constexpr u16 kPadLogLoadKey = 0x73;
constexpr u32 kPadLogMaxSlot = 999;
constexpr u8 kPadLogModifiers = 0x4;

// All 11 tool entry bits (Design, StageSelect, BattleViewer, BattleMotion,
// BattleCamera, Vibration, MotCmd, Sound, Achievement, MsgTest1, MsgTest2).
constexpr u32 kAllToolEntryBits = 0x7FF;

void ApplyDebugConfig() {
  Config cfg = Config::Get();
  if (!cfg)
    return;

  cfg.SetHddCache(0u);

  // The engine zeroes these only when debugMindows==0, which the overlay sets.
  cfg.SetDebugInputKey(0u);
  cfg.SetDebugInputPad(0u);

  const bool dev = bd::cvars::Get().devmode.Get();
  const u32 v = dev ? 1u : 0u;

  cfg.SetDebugMenuBoot(v);
  cfg.SetDebugMenuBuild(v);
  cfg.SetDebugMenuMemory(v);
  cfg.SetDebugLabels(v);
  cfg.SetMainMenu(v);
  cfg.SetUserMenu(v);
  cfg.SetToolMenu(v);
  cfg.SetToolEntryBits(dev ? kAllToolEntryBits : 0u);

  cfg.SetDebugMindows(v);
  Game::Get().SetMindowsHidden(true);
  Mindows::Get().SetKeyboardEnabled(false);
}

constexpr i32 kStdout = 1;
constexpr i32 kStderr = 2;

bool IsPlainReturnCaller(u64 lr) {
  for (const rex::ppc::NamedAddress *caller : addr::kPlainReturnCallers) {
    if (lr == rex::ppc::AddressOf(*caller))
      return true;
  }
  return false;
}

bool IsSoundBankReadFormat(u32 fmt) {
  for (const u32 format : addr::kSoundBankReadFormats) {
    if (fmt == format)
      return true;
  }
  return false;
}

// 329 call sites share the folded return-1 body, many passing an object
// pointer in r3, so only a literal or a stack-built buffer is a real format.
bool IsFormatAddress(u32 fmt, u32 sp) {
  if (fmt >= addr::kRDataBegin && fmt < addr::kRDataEnd)
    return true;
  return fmt >= sp && fmt - sp < addr::kStackWindow;
}

// Reapplied every frame, since engine init can rewrite the globals.
void ApplyAudioDebugPokes() {
  auto *g = addr::kSoundDebugGlobals.TryGetHost();
  if (!g)
    return;
  const auto &cvars = bd::cvars::Get();
  if (!cvars.devmode.Get()) {
    g->cue_monitor_mode = 0;
    g->peak_meter = 0;
    g->peak_meter_db = 0;
    return;
  }
  const i32 peak = cvars.audio_peak.Get();
  g->cue_monitor_mode = static_cast<u32>(cvars.audio_debug.Get());
  g->peak_meter = peak >= 1 ? 1u : 0u;
  g->peak_meter_db = peak >= 2 ? 1u : 0u;
}

} // namespace

void Game::ToggleMindows() {
  if (!bd::cvars::Get().devmode.Get())
    return;

  const bool hidden = MindowsHidden();
  SetMindowsHidden(!hidden);
  REXBD_INFO("Mindows overlay {}", hidden ? "shown" : "hidden");
}

namespace {

// A console command posts its key here and the handler presses it. An empty
// slot keeps the current one.
struct PadLogPress {
  u16 key;
  std::optional<u32> slot;
};

std::optional<PadLogPress> g_padLogPress;

void RequestPadLog(u16 key, std::string_view args = {}) {
  if (!bd::cvars::Get().devmode.Get()) {
    REXBD_WARN("pad log commands need devmode");
    return;
  }
  args = rex::string::Trim(args, " \t");
  PadLogPress press{key, std::nullopt};
  if (!args.empty()) {
    const auto slot = ParseNumber<u32>(args);
    if (!slot || *slot > kPadLogMaxSlot) {
      REXBD_WARN("pad log slot must be 0 to {}", kPadLogMaxSlot);
      return;
    }
    press.slot = *slot;
  }
  Game::Get().PostTask([press] { g_padLogPress = press; }, StepPhase::Before);
}

void PressRequestedPadLogKey() {
  const std::optional<PadLogPress> press =
      std::exchange(g_padLogPress, std::nullopt);
  if (!press)
    return;
  if (press->slot)
    Config::Get().SetPadLogSlot(*press->slot);
  Mindows::Get().PressKey(static_cast<u8>(press->key), kPadLogModifiers);
}

rex::ScopeGuard g_devmodeWatch;

} // namespace

} // namespace bd::engine

rex::Result<void> bd::commands::PadLogRecord(std::string_view) {
  bd::engine::RequestPadLog(bd::engine::kPadLogRecordKey);
  return rex::Ok();
}

rex::Result<void> bd::commands::PadLogStop(std::string_view) {
  bd::engine::RequestPadLog(bd::engine::kPadLogStopKey);
  return rex::Ok();
}

rex::Result<void> bd::commands::PadLogSave(std::string_view args) {
  bd::engine::RequestPadLog(bd::engine::kPadLogSaveKey, args);
  return rex::Ok();
}

rex::Result<void> bd::commands::PadLogLoad(std::string_view args) {
  bd::engine::RequestPadLog(bd::engine::kPadLogLoadKey, args);
  return rex::Ok();
}

rex::Result<void> bd::commands::PadLogPlay(std::string_view) {
  bd::engine::RequestPadLog(bd::engine::kPadLogPlayKey);
  return rex::Ok();
}

REX_DETOUR(crt_write, i32, (i32 fd, u32 buffer, u32 count)) {
  using namespace bd::engine;
  if (fd != kStdout && fd != kStderr)
    return original(fd, buffer, count);
  if (count == 0)
    return 0;
  const u8 *first = bd::mem::readable(buffer, count)
                       ? bd::mem::try_at<const u8>(buffer)
                       : nullptr;
  if (!first)
    return -1;
  if (bd::cvars::Get().devmode.Get()) {
    auto &out = rex::kernel::GetCurrent().GetDebugOutput();
    if (out.IsEnabled()) {
      out.Write({reinterpret_cast<const char *>(first), count},
                rex::kernel::TextEncoding::kShiftJIS);
    }
  }
  return static_cast<i32>(count);
}

REX_EXTERN(__imp__rex_DebugPrint);

REX_HOOK_RAW(rex_DebugPrint) {
  if (bd::cvars::Get().devmode.Get() && !bd::engine::IsPlainReturnCaller(ctx.lr) &&
      !bd::engine::IsSoundBankReadFormat(ctx.r3.u32) &&
      bd::engine::IsFormatAddress(ctx.r3.u32, ctx.r1.u32)) {
    auto &out = rex::kernel::GetCurrent().GetDebugOutput();
    if (out.IsEnabled()) {
      if (auto text = rex::kernel::PrintfCall::FromVarArgs(ctx, 0).Format())
        out.Write(*text, out.GetEncoding());
    }
  }
  __imp__rex_DebugPrint(ctx, base);
}

REX_EXTERN(__imp__bdErrorPrintf);

REX_HOOK_RAW(bdErrorPrintf) {
  if (bd::cvars::Get().devmode.Get()) {
    auto &out = rex::kernel::GetCurrent().GetDebugOutput();
    if (out.IsEnabled()) {
      if (auto text = rex::kernel::PrintfCall::FromVarArgs(ctx, 1).Format()) {
        out.Write(*text, out.GetEncoding());
        out.Flush();
      }
    }
  }
  __imp__bdErrorPrintf(ctx, base);
}

// The engine runs this only while debugMindows is set, which devmode does.
REX_DETOUR(bdPadLogDebugHandler, void, ()) {
  bd::engine::PressRequestedPadLogKey();
  original();
}

// Fires after bdGameSettingsInit writes defaults.
REX_MIDASM_HOOK(bdPostConfigInitHook, ()) {
  bd::engine::g_devmodeWatch = bd::cvars::Get().devmode.Bind(
      [](const bool &) { bd::engine::ApplyDebugConfig(); });
  bd::engine::GameOptions::Get().ApplyCameraSpeed();
  REXBD_INFO("engine debug config applied (devmode={})",
          bd::cvars::Get().devmode.Get());
}
REX_MIDASM_AT(bdPostConfigInitHook, kbdPostConfigInitHook, after);

// Only translate the byte stored by the text editor. Debug handlers and
// Mindows navigation read physical key codes from the original guest buffer.
REX_MIDASM_HOOK(bdMindowsStoreCharacterHook, (PPCRegister &r9)) {
  r9.u8 = bd::engine::Mindows::Get().EditCharacter(r9.u8);
}
REX_MIDASM_AT(bdMindowsStoreCharacterHook, kbdMindowsStoreCharacterHook, before,
              r9);

// The engine key buffer only feeds debug systems, so the poll is skipped outside
// devmode to keep stray keystrokes out of the engine.
REX_MIDASM_HOOK(bdKeyboardPollHook, ()) {
  bd::engine::ApplyAudioDebugPokes();
  const bool devmode = bd::cvars::Get().devmode.Get();
  auto &bridge = bd::engine::Mindows::Get();
  if (!devmode || !bd::engine::Game::Get().IsReady())
    bridge.SetKeyboardEnabled(false);
  if (devmode)
    bridge.PollKeyboard(
        bd::engine::TickDue() || bd::engine::CutscenePause::Get().Frozen());
}
REX_MIDASM_AT(bdKeyboardPollHook, kbdKeyboardPollHook, before);

// MapManTask's sound trigger debug draw walks trigger polygon lists borrowed
// from the field scene with no liveness guard of its own, so it takes the same
// guard the matching update has.
REX_MIDASM_RETURN_IF(MapManTask__DebugDrawTriggersSkip, ()) {
  const auto &game = bd::engine::Game::Get();
  return !game.ScriptManTask() || !game.FieldPlayerEntity();
}
REX_MIDASM_AT(MapManTask__DebugDrawTriggersSkip,
              kMapManTask__DebugDrawTriggersSkip, before);
