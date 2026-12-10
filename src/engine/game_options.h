/**
 * @file    engine/game_options.h
 * @brief   The stock game options: the values BD kept in the save block, read
 *          and written as the engine globals the engine actually consults.
 * @license BSD 3-Clause, see LICENSE
 */
#pragma once

#include <atomic>
#include <type_traits>
#include <vector>

#include <rex/types.h>
#include <rex/utility.h>

namespace bd::engine {

// The integer options come first. MusicVolume and everything after it hold f64.
enum class Option : u32 {
  MsgSpeed,
  MsgSize,
  VoiceType,
  Ruby,
  Subtitles,
  AudioHints,
  BattleHints,
  SkipEvents,
  Camera,
  TargetFirst,
  // The stock Sound Effects row steps the Default bus and the Voice bus by
  // the same amount, so SeVolume drives both.
  MusicVolume,
  SeVolume,
  Brightness,
  ScreenPosX,
  ScreenPosY,
};

template <Option O>
using OptionValue = std::conditional_t<(O >= Option::MusicVolume), f64, i32>;

// Every accessor reads as zero before the engine address space exists, and
// reads the engine's defaults between then and bdGameConfigInit.
class GameOptions {
public:
  static GameOptions &Get();

  // Once at startup, after rex::Init has applied the config file.
  void Init();

  // Drops the setting watches Init made.
  void Shutdown();

  // After the title unloaded, with the posted tasks cleared. The next setting
  // change posts its appliers again.
  void ResetPending() { pending_.store(0); }

  // Lays the global set over the engine globals, the mixer buses and the
  // renderer's copies.
  void Apply();

  // Overwrites the config range of the save block the engine is about to read.
  // Called from the bdSaveBlockRestoreConfig hook, which then lets the original
  // run so the engine applies its own mirrors.
  void WriteBlock();

  // The load screen has a voice picker of its own, and it writes the engine
  // global after the restore. Called from the same hook once the original has
  // run, so the global set takes that choice instead of pushing the previous
  // one back the next time an option changes.
  void SyncVoiceType();

  void ApplyCameraSpeed();

  template <Option O> auto Value() const {
    if constexpr (std::is_same_v<OptionValue<O>, f64>)
      return FloatValue(O);
    else
      return IntValue(O);
  }

  template <Option O> bool SetValue(OptionValue<O> v) {
    if constexpr (std::is_same_v<OptionValue<O>, f64>)
      return SetFloat(O, v);
    else
      return SetInt(O, v);
  }

  template <Option O> auto DefaultValue() const {
    if constexpr (std::is_same_v<OptionValue<O>, f64>)
      return FloatDefault(O);
    else
      return IntDefault(O);
  }

  // The new game voice pick writes the engine global alone, the way the
  // engine's own cursor does there, so a pick backed out of is not persisted.
  bool SetEngineVoiceType(i32 v);

private:
  GameOptions() = default;
  GameOptions(const GameOptions &) = delete;
  GameOptions &operator=(const GameOptions &) = delete;

  i32 IntValue(Option o) const;
  f64 FloatValue(Option o) const;
  i32 IntDefault(Option o) const;
  f64 FloatDefault(Option o) const;
  bool SetInt(Option o, i32 v);
  bool SetFloat(Option o, f64 v);
  void OnSettingChanged(Option o);

  // Runs the appliers of the options a console or config file write changed.
  // Posted to the engine thread, since an applier calls into the engine.
  void RunAppliers();

  std::atomic<u32> pending_{0};
  std::vector<rex::ScopeGuard> watches_;
};

} // namespace bd::engine
