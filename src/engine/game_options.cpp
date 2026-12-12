/**
 * @file    engine/game_options.cpp
 * @license BSD 3-Clause, see LICENSE
 */
#include "engine/game_options.h"

#include <cstddef>
#include <cstdlib>
#include <iterator>
#include <string>
#include <vector>

#include <rex/ppc/hook.h>
#include <rex/kernel/memory_view.h>
#include <rex/kernel/title_runtime.h>
#include <rex/setting.h>

#include "core/logging.h"
#include "core/guest_global.h"
#include "core/memory_helpers.h"
#include "core/cvar_table.h"
#include "core/shared_globals.h"
#include "core/settings.h"
#include "engine/config.h"
#include "engine/game.h"
#include "engine/save/save_types.h"
#include "engine/gfx/visual_render.h"
#include "platform/platform.h"

REX_IMPORT(__imp__bdSoundStartWithVolume, SoundStartWithVolume, u32(u32, f64));

namespace bd::engine {

namespace addr {
REX_GUEST_GLOBAL(be_i32, kMsgSpeed, 0x82DEB160);
REX_GUEST_GLOBAL(be_i32, kMsgSize, 0x82DEB164);
REX_GUEST_GLOBAL(be_i32, kRuby, 0x82DEB168);
REX_GUEST_GLOBAL(be_i32, kSubtitles, 0x82DEB16C);
REX_GUEST_GLOBAL(be_i32, kBattleHints, 0x82DEB170);
REX_GUEST_GLOBAL(be_i32, kSkipEvents, 0x82DEB174);
REX_GUEST_GLOBAL(be_i32, kTargetFirst, 0x82DEB178);
REX_GUEST_GLOBAL(be_i32, kCamera, 0x82DEB17C);
REX_GUEST_GLOBAL(be_f32, kMusicVolume, 0x82DEB180);
REX_GUEST_GLOBAL(be_f32, kSeVolume, 0x82DEB184);
REX_GUEST_GLOBAL(be_f32, kVoiceVolume, 0x82DEB188);
REX_GUEST_GLOBAL(be_f32, kBrightness, 0x82DEB190);
REX_GUEST_GLOBAL(be_f32, kScreenPosX, 0x82DEB194);
REX_GUEST_GLOBAL(be_f32, kScreenPosY, 0x82DEB198);
REX_GUEST_GLOBAL(be_i32, kAudioHints, 0x82DC40DC);
REX_GUEST_GLOBAL(be_i32, kCtlNormalType, 0x82DC40E0);
REX_GUEST_GLOBAL(be_i32, kCtlMechattType, 0x82DC40E4);
// Each holds a pointer to a bus name.
REX_GUEST_GLOBAL(be_u32, kSoundBusDefault, 0x82774488);
REX_GUEST_GLOBAL(be_u32, kSoundBusMusic, 0x8277448C);
REX_GUEST_GLOBAL(be_u32, kSoundBusVoice, 0x82774490);
REX_GUEST_GLOBAL(be_f32, kSeMixLevel, 0x827744DC);
} // namespace addr

namespace {

constexpr i32 kCtlTypeA = 0;

// A level runs -1 to 1 and reaches the mixer as (level + 1) scaled per bus.
constexpr f64 kSeBusScale = 0.75;
constexpr f64 kSeMixScale = 0.5;
constexpr f64 kVoiceBusScale = 0.65;
constexpr f64 kScreenPosXScale = 100.0;
constexpr f64 kScreenPosYScale = -100.0;

template <auto Global> i32 LoadInt() { return bd::mem::global_load(Global); }

template <auto Global> bool StoreInt(i32 value) {
  return LoadInt<Global>() != value && bd::mem::global_store(Global, value);
}

template <auto Global> f64 LoadFloat() {
  return static_cast<f64>(bd::mem::global_load(Global));
}

template <auto Global> bool StoreFloat(f64 value) {
  const auto next = static_cast<f32>(value);
  return bd::mem::global_load(Global) != next &&
         bd::mem::global_store(Global, next);
}

// Set while a setter writes its own cvar, so the change callback does not push
// the value back into the engine before the setter has compared against it.
bool s_selfWrite = false;

template <typename T> void WriteCvar(rex::Setting<T> &setting, T value) {
  s_selfWrite = true;
  (void)setting.Set(value);
  s_selfWrite = false;
}

// Base of the block bdSaveBlockRestoreConfig will read, or 0 when the content
// task does not exist yet.
u32 ReadBlockBase() {
  const u32 task = bd::mem::global_load(addr::kContentTask);
  if (!task)
    return 0;
  const auto *content = bd::mem::try_at<const ContentTask>(task);
  if (!content)
    return 0;
  const bool second = i32(content->blockSelector) != 0;
  return task + static_cast<u32>(second ? offsetof(ContentTask, writeBlock)
                                        : offsetof(ContentTask, readBlock));
}

// A volume global is inert until its bus is restarted with the level.
void ApplyMixer() {
  const f64 music = bd::cvars::Get().opt_music_volume.Get();
  const f64 se = bd::cvars::Get().opt_se_volume.Get();
  SoundStartWithVolume(bd::mem::global_load(addr::kSoundBusMusic),
                       music + 1.0);
  SoundStartWithVolume(bd::mem::global_load(addr::kSoundBusDefault),
                       (se + 1.0) * kSeBusScale);
  SoundStartWithVolume(bd::mem::global_load(addr::kSoundBusVoice),
                       (se + 1.0) * kVoiceBusScale);
  bd::mem::global_store(addr::kSeMixLevel,
                        static_cast<f32>((se + 1.0) * kSeMixScale));
}

// These copies are what gets read back, never the globals.
void ApplyMirrors() {
  Config::Get().SetCamRollInv(static_cast<u32>(bd::cvars::Get().opt_camera.Get()));

  VisualRender render = VisualRender::Get();
  if (!render)
    return;

  const auto brightness = static_cast<f32>(bd::cvars::Get().opt_brightness.Get());
  for (u32 i = 0; i < VisualRender::kBrightnessChannels; ++i)
    render.SetBrightness(i, brightness);
  render.SetScreenPosX(
      static_cast<f32>(bd::cvars::Get().opt_screen_pos_x.Get() * kScreenPosXScale));
  render.SetScreenPosY(
      static_cast<f32>(bd::cvars::Get().opt_screen_pos_y.Get() * kScreenPosYScale));
}

// field is null for an option the config range of the save block does not
// hold, and apply is null for one the engine reads straight from its global.
template <typename T, typename Field> struct OptionRow {
  Option option;
  rex::Setting<T> bd::cvars::Table::*setting;
  T (*load)();
  bool (*store)(T);
  Field SaveConfigBlock_t::*field;
  void (*apply)();
};

using IntRow = OptionRow<i32, be_i32>;
using FloatRow = OptionRow<f64, be_f32>;

using bd::cvars::Table;

// opt_ctl_normal_type stays out: binding_registry reads it, and the engine's
// two controller types are forced to type A.
constexpr IntRow kIntRows[] = {
    {Option::MsgSpeed, &Table::opt_msg_speed, &LoadInt<addr::kMsgSpeed>,
     &StoreInt<addr::kMsgSpeed>, &SaveConfigBlock_t::msgSpeed, nullptr},
    {Option::MsgSize, &Table::opt_msg_size, &LoadInt<addr::kMsgSize>,
     &StoreInt<addr::kMsgSize>, &SaveConfigBlock_t::msgSize, nullptr},
    {Option::VoiceType, &Table::opt_voice_type, &LoadInt<globals::kVoiceType>,
     &StoreInt<globals::kVoiceType>, nullptr, nullptr},
    {Option::Ruby, &Table::opt_ruby, &LoadInt<addr::kRuby>,
     &StoreInt<addr::kRuby>, &SaveConfigBlock_t::ruby, nullptr},
    {Option::Subtitles, &Table::opt_subtitles, &LoadInt<addr::kSubtitles>,
     &StoreInt<addr::kSubtitles>, &SaveConfigBlock_t::subtitles, nullptr},
    // The save block carries this one as fltVoice, outside the config range.
    {Option::AudioHints, &Table::opt_audio_hints, &LoadInt<addr::kAudioHints>,
     &StoreInt<addr::kAudioHints>, nullptr, nullptr},
    {Option::BattleHints, &Table::opt_battle_hints,
     &LoadInt<addr::kBattleHints>, &StoreInt<addr::kBattleHints>,
     &SaveConfigBlock_t::battleHints, nullptr},
    {Option::SkipEvents, &Table::opt_skip_events, &LoadInt<addr::kSkipEvents>,
     &StoreInt<addr::kSkipEvents>, &SaveConfigBlock_t::skipEvents, nullptr},
    {Option::Camera, &Table::opt_camera, &LoadInt<addr::kCamera>,
     &StoreInt<addr::kCamera>, &SaveConfigBlock_t::camera, &ApplyMirrors},
    {Option::TargetFirst, &Table::opt_target_first,
     &LoadInt<addr::kTargetFirst>, &StoreInt<addr::kTargetFirst>,
     &SaveConfigBlock_t::targetFirst, nullptr},
};

// The Voice volume global and save field follow SeVolume, outside the table.
constexpr FloatRow kFloatRows[] = {
    {Option::MusicVolume, &Table::opt_music_volume,
     &LoadFloat<addr::kMusicVolume>, &StoreFloat<addr::kMusicVolume>,
     &SaveConfigBlock_t::musicVolume, &ApplyMixer},
    {Option::SeVolume, &Table::opt_se_volume, &LoadFloat<addr::kSeVolume>,
     &StoreFloat<addr::kSeVolume>, &SaveConfigBlock_t::seVolume, &ApplyMixer},
    {Option::Brightness, &Table::opt_brightness, &LoadFloat<addr::kBrightness>,
     &StoreFloat<addr::kBrightness>, &SaveConfigBlock_t::brightness,
     &ApplyMirrors},
    {Option::ScreenPosX, &Table::opt_screen_pos_x,
     &LoadFloat<addr::kScreenPosX>, &StoreFloat<addr::kScreenPosX>,
     &SaveConfigBlock_t::screenPosX, &ApplyMirrors},
    {Option::ScreenPosY, &Table::opt_screen_pos_y,
     &LoadFloat<addr::kScreenPosY>, &StoreFloat<addr::kScreenPosY>,
     &SaveConfigBlock_t::screenPosY, &ApplyMirrors},
};

constexpr u32 kFirstFloat = static_cast<u32>(Option::MusicVolume);

constexpr bool RowsInOrder() {
  for (u32 i = 0; i < std::size(kIntRows); ++i)
    if (kIntRows[i].option != static_cast<Option>(i))
      return false;
  for (u32 i = 0; i < std::size(kFloatRows); ++i)
    if (kFloatRows[i].option != static_cast<Option>(kFirstFloat + i))
      return false;
  return std::size(kIntRows) == kFirstFloat;
}
static_assert(RowsInOrder());

const IntRow &IntRowOf(Option o) { return kIntRows[static_cast<u32>(o)]; }

const FloatRow &FloatRowOf(Option o) {
  return kFloatRows[static_cast<u32>(o) - kFirstFloat];
}

constexpr u32 OptionBit(Option o) { return 1u << static_cast<u32>(o); }

// Pushes the global set into the engine globals. A no-op before the address
// space exists.
void PushToEngine() {
  auto &cvars = bd::cvars::Get();
  for (const IntRow &row : kIntRows)
    row.store((cvars.*row.setting).Get());
  StoreInt<addr::kCtlNormalType>(kCtlTypeA);
  StoreInt<addr::kCtlMechattType>(kCtlTypeA);

  for (const FloatRow &row : kFloatRows)
    row.store((cvars.*row.setting).Get());
  StoreFloat<addr::kVoiceVolume>(cvars.opt_se_volume.Get());
}

} // namespace

GameOptions &GameOptions::Get() {
  static GameOptions s;
  return s;
}

// Lays the global set over the block the engine is about to read, so whatever the
// save file carried is replaced before bdSaveBlockRestoreConfig consults it.
// Every mirror the restore performs stays the engine's.
void GameOptions::WriteBlock() {
  const u32 base = ReadBlockBase();
  if (!base)
    return;

  auto *block = bd::mem::try_at<SaveBlock_t>(base);
  if (!block)
    return;
  SaveConfigBlock_t *cfg = &block->config;
  auto &cvars = bd::cvars::Get();

  for (const IntRow &row : kIntRows)
    if (row.field)
      cfg->*row.field = (cvars.*row.setting).Get();
  for (const FloatRow &row : kFloatRows)
    cfg->*row.field = static_cast<f32>((cvars.*row.setting).Get());
  cfg->voiceVolume = static_cast<f32>(cvars.opt_se_volume.Get());

  block->ctlNormalType = kCtlTypeA;
  block->ctlMechattType = kCtlTypeA;
  block->fltVoice = cvars.opt_audio_hints.Get();
}

void GameOptions::SyncVoiceType() {
  const i32 voice = Value<Option::VoiceType>();
  if (voice != bd::cvars::Get().opt_voice_type.Get())
    WriteCvar(bd::cvars::Get().opt_voice_type, voice);
}

void GameOptions::ApplyCameraSpeed() {
  Config::Get().SetCamRollSpd(
      static_cast<f32>(bd::cvars::Get().camera_speed.Get()));
}

void GameOptions::Init() {
  // The engine has not booted yet, so this pushes nothing. It is the change
  // callback that matters here: a console or config file write reaches the
  // engine globals the same way a menu edit does.
  auto &cvars = bd::cvars::Get();
  for (const IntRow &row : kIntRows)
    watches_.push_back((cvars.*row.setting).OnChange(
        [this, o = row.option](const i32 &) { OnSettingChanged(o); }));
  for (const FloatRow &row : kFloatRows)
    watches_.push_back((cvars.*row.setting).OnChange(
        [this, o = row.option](const f64 &) { OnSettingChanged(o); }));
  watches_.push_back(
      cvars.camera_speed.Bind([this](const f64 &) { ApplyCameraSpeed(); }));
}

void GameOptions::Shutdown() { watches_.clear(); }

void GameOptions::OnSettingChanged(Option o) {
  // With no title loaded, the bdGameConfigInit detour pushes the value at the
  // next launch.
  if (s_selfWrite || !bd::mem::memory())
    return;
  PushToEngine();
  if (pending_.fetch_or(OptionBit(o)) == 0)
    Game::Get().PostTask([this] { RunAppliers(); }, StepPhase::Before);
}

void GameOptions::Apply() {
  PushToEngine();
  ApplyMixer();
  ApplyMirrors();
}

void GameOptions::RunAppliers() {
  const u32 pending = pending_.exchange(0);
  if (!pending)
    return;
  for (const IntRow &row : kIntRows)
    if (row.apply && (pending & OptionBit(row.option)))
      row.apply();
  for (const FloatRow &row : kFloatRows)
    if (row.apply && (pending & OptionBit(row.option)))
      row.apply();
}

i32 GameOptions::IntValue(Option o) const { return IntRowOf(o).load(); }

f64 GameOptions::FloatValue(Option o) const { return FloatRowOf(o).load(); }

i32 GameOptions::IntDefault(Option o) const {
  const std::string text =
      (bd::cvars::Get().*IntRowOf(o).setting).GetDefaultText();
  return static_cast<i32>(std::strtol(text.c_str(), nullptr, 10));
}

f64 GameOptions::FloatDefault(Option o) const {
  const std::string text =
      (bd::cvars::Get().*FloatRowOf(o).setting).GetDefaultText();
  return std::strtod(text.c_str(), nullptr);
}

bool GameOptions::SetInt(Option o, i32 v) {
  const IntRow &row = IntRowOf(o);
  WriteCvar(bd::cvars::Get().*row.setting, v);
  const bool changed = row.store(v);
  if (row.apply)
    row.apply();
  return changed;
}

bool GameOptions::SetFloat(Option o, f64 v) {
  const FloatRow &row = FloatRowOf(o);
  WriteCvar(bd::cvars::Get().*row.setting, v);
  bool changed = row.store(v);
  if (o == Option::SeVolume)
    changed = StoreFloat<addr::kVoiceVolume>(v) || changed;
  if (row.apply)
    row.apply();
  return changed;
}

bool GameOptions::SetEngineVoiceType(i32 v) {
  return StoreInt<globals::kVoiceType>(v);
}

} // namespace bd::engine

REX_DETOUR(bdSaveBlockRestoreConfig, void, ()) {
  bd::engine::GameOptions::Get().WriteBlock();
  original();
  bd::engine::GameOptions::Get().SyncVoiceType();
}

// The original writes the engine's defaults over the whole set, on every
// return to the title as well as at boot.
REX_DETOUR(bdGameConfigInit, void, (i32 mode)) {
  original(mode);
  bd::engine::GameOptions::Get().Apply();
}
