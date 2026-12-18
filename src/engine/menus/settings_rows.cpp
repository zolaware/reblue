/**
 * @file    engine/menus/settings_rows.cpp
 * @brief   Every config menu row, as data.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "engine/menus/settings_rows.h"

#include "core/cvar_table.h"
#include "core/i18n.h"
#include "core/logging.h"
#include "core/settings.h"

#include <cmath>
#include <cstdlib>
#include <iterator>
#include <string>
#include <type_traits>

#include <rex/types.h>
#include <rex/module.h>
#include <rex/ui/ui_system.h>
#include <rex/gpu/graphics_system.h>
#include <rex/hid/input_system.h>
#include <rex/apu/audio_system.h>

#include "audio/audio.h"
#include "engine/cheats.h"
#include "engine/settings/config.h"
#include "engine/settings/game_options.h"
#include "engine/settings/settings.h"
#include "engine/text/language.h"
#include "gpu/gpu.h"
#include "platform/platform.h"

namespace bd::engine {
namespace {

// Camp__Config__MainTask__BuildRows zeroes FontSizeAlpha for locale 1 through 5
// and 9, leaving Japanese and the three CJK locales.
bool TextSizeHidden() {
  const u32 locale = I18N::Get().Locale();
  return locale != engine::kLocaleJP &&
         (locale < engine::kLocaleKR || locale > engine::kLocaleCN);
}

// The same pass zeroes KanaAlpha whenever the locale is not Japanese.
bool RubyHidden() { return I18N::Get().Locale() != engine::kLocaleJP; }

// The stock screen zeroes VoiceAlpha unconditionally, so the disc offers the
// voice track on its load screen alone. reblue shows the row whenever
// bd_boot.ini's [Voice] list gives it something to choose between.
bool VoiceLanguageHidden() { return engine::Language().VoiceCount() < 2; }

constexpr f64 kShadowDistanceEpsilon = 0.01;

QualityPreset Preset() {
  auto &c = bd::cvars::Get();
  for (u32 i = 0; i < kQualityPresetCount; ++i) {
    const PresetBundle &p = kPresets[i];
    if (c.supersampling.Get() == p.superSampling && c.msaa.Get() == p.msaa &&
        c.anisotropy.Get() == p.anisotropy &&
        std::abs(c.shadow_distance.Get() - p.shadowDistance) <
            kShadowDistanceEpsilon &&
        c.shadow_dimension.Get() == p.shadowDimension &&
        c.bloom_quality.Get() == static_cast<i32>(p.bloomQuality) &&
        c.reflection_quality.Get() == static_cast<i32>(p.reflectionQuality) &&
        EffectiveEnhancedShadows(
            static_cast<EnhancedShadows>(c.enhanced_shadows.Get()),
            c.shadow_dimension.Get()) == p.enhancedShadows) {
      return static_cast<QualityPreset>(i);
    }
  }
  return QualityPreset::Custom;
}

bool SetShadowQuality(f64 distance, i32 dimension) {
  auto &c = bd::cvars::Get();
  const bool dist = c.shadow_distance.Set(distance).has_value();
  const bool dim = c.shadow_dimension.Set(dimension).has_value();
  return dist && dim;
}

bool SetPreset(QualityPreset preset) {
  const u32 i = static_cast<u32>(preset);
  if (i >= kQualityPresetCount)
    return false;
  const PresetBundle &p = kPresets[i];
  auto &c = bd::cvars::Get();
  bool ok = c.supersampling.Set(p.superSampling).has_value();
  ok = c.msaa.Set(p.msaa).has_value() && ok;
  ok = c.anisotropy.Set(p.anisotropy).has_value() && ok;
  ok = SetShadowQuality(p.shadowDistance, p.shadowDimension) && ok;
  ok = c.bloom_quality.Set(static_cast<i32>(p.bloomQuality)).has_value() && ok;
  ok = c.enhanced_shadows.Set(static_cast<i32>(p.enhancedShadows))
           .has_value() &&
       ok;
  ok = c.reflection_quality.Set(static_cast<i32>(p.reflectionQuality))
           .has_value() &&
       ok;
  REXBD_DEBUG("config quality preset = {}", bd::ToString(preset));
  return ok;
}

double DisplayModeNum() {
  auto *ui = REX_UI();
  if (!ui || !ui->GetSettings().fullscreen.Get())
    return 0.0;
  return ui->GetSettings().fullscreen_exclusive.Get() ? 2.0 : 1.0;
}

// Auto resets ui.resolution, which is that setting's default.
constexpr double kResolutionAuto = 0.0;

double RenderResolutionNum() {
  i32 w = 0, h = 0;
  return gpu::Output::ConfiguredResolution(w, h)
             ? static_cast<double>(w)
             : 0.0;
}

bool SetRenderResolution(const char *preset) {
  (void)CvarReset("ui.video_mode_width");
  (void)CvarReset("ui.video_mode_height");
  bool ok = true;
  if (!preset || !*preset) {
    (void)CvarReset("ui.resolution");
  } else {
    auto *ui = REX_UI();
    ok = ui && ui->GetSettings()
                   .resolution.Set(rex::SettingLayer::kRuntime, preset)
                   .has_value();
  }
  gpu::Output::Recompute();
  return ok;
}

// num writes ui.fullscreen and num2 writes ui.fullscreen_exclusive.
constexpr SettingOption kDisplayMode[] = {
    {.text = "Windowed", .num = 0, .key = "opt.windowed", .num2 = 0},
    {.text = "Borderless", .num = 1, .key = "opt.borderless", .num2 = 0},
    {.text = "Fullscreen", .num = 2, .key = "opt.fullscreen", .num2 = 1}};
constexpr SettingOption kResolution[] = {
    {.text = "Auto", .num = kResolutionAuto, .value = "", .key = "opt.auto"},
    {.text = "854x480", .num = 854, .value = "854x480"},
    {.text = "960x540", .num = 960, .value = "960x540"},
    {.text = "1280x720", .num = 1280, .value = "1280x720"},
    {.text = "1600x900", .num = 1600, .value = "1600x900"},
    {.text = "1920x1080", .num = 1920, .value = "1920x1080"},
    {.text = "2560x1440", .num = 2560, .value = "2560x1440"},
    {.text = "3200x1800", .num = 3200, .value = "3200x1800"},
    {.text = "3840x2160", .num = 3840, .value = "3840x2160"}};
// Smallest to largest. The row lists those that fit the selected display, and
// adds the display's own size as Native.
constexpr SettingOption kWindowSize[] = {
    {.text = "Auto", .num = 0, .key = "opt.auto", .num2 = 0},
    {.text = "1280x720", .num = 1280, .num2 = 720},
    {.text = "1600x900", .num = 1600, .num2 = 900},
    {.text = "1920x1080", .num = 1920, .num2 = 1080},
    {.text = "2560x1440", .num = 2560, .num2 = 1440},
    {.text = "3200x1800", .num = 3200, .num2 = 1800},
    {.text = "3840x2160", .num = 3840, .num2 = 2160}};
// Auto first, then narrowest to widest, ending at the one mode that gives up on
// aspect ratio. Everything but Stretch reprojects to hold the vertical view, so a
// wider ratio shows more to the sides rather than distorting.
constexpr SettingOption kAspect[] = {
    {.text = "Auto", .num = 5, .key = "opt.auto"},
    {.text = "4:3", .num = 1},
    {.text = "16:10", .num = 2},
    {.text = "16:9", .num = 0},
    {.text = "21:9", .num = 3},
    {.text = "32:9", .num = 4},
    {.text = "Stretch", .num = 6, .key = "opt.stretch"}};
// Horizontal degrees at 16:9. 45 is the game's own framing, and num is what
// each step widens it by.
constexpr SettingOption kFOV[] = {
    {.text = "45", .num = 0},   {.text = "50", .num = 5},
    {.text = "55", .num = 10},  {.text = "60", .num = 15},
    {.text = "65", .num = 20},  {.text = "70", .num = 25},
    {.text = "75", .num = 30},  {.text = "80", .num = 35},
    {.text = "85", .num = 40},  {.text = "90", .num = 45},
    {.text = "95", .num = 50},  {.text = "100", .num = 55},
    {.text = "105", .num = 60}, {.text = "110", .num = 65},
    {.text = "115", .num = 70}, {.text = "120", .num = 75}};
constexpr SettingOption kFPS[] = {
    {.text = "30", .num = 30},
    {.text = "60", .num = 60},
    {.text = "90", .num = 90},
    {.text = "120", .num = 120},
    {.text = "Unlimited", .num = 0, .key = "opt.unlimited"}};
constexpr SettingOption kOnOff[] = {
    {.text = "Off", .num = 0, .key = "opt.off"},
    {.text = "On", .num = 1, .key = "opt.on"}};
// On and Off for a row over a setting named for its off state.
constexpr SettingOption kOnOffInverted[] = {
    {.text = "Off", .num = 1, .key = "opt.off"},
    {.text = "On", .num = 0, .key = "opt.on"}};
constexpr SettingOption kDifficulty[] = {
    {.text = "Normal",
     .num = static_cast<double>(engine::Difficulty::Normal),
     .key = "settings.gameplay.difficulty.normal"},
    {.text = "Hard",
     .num = static_cast<double>(engine::Difficulty::Hard),
     .key = "settings.gameplay.difficulty.hard"},
    {.text = "Impossible",
     .num = static_cast<double>(engine::Difficulty::Impossible),
     .key = "settings.gameplay.difficulty.impossible"}};
constexpr SettingOption kUpdateChannel[] = {
    {.text = "Stable",
     .num = static_cast<double>(UpdateChannel::Stable),
     .key = "settings.gameplay.update_channel.stable"},
    {.text = "Nightly",
     .num = static_cast<double>(UpdateChannel::Nightly),
     .key = "settings.gameplay.update_channel.nightly"}};
// Which block of the button glyph sheet every prompt draws from. num is the
// GlyphSet value engine/input/glyph_set.h declares.
constexpr SettingOption kGlyphSet[] = {
    {.text = "Auto", .num = 0, .key = "opt.auto"},
    {.text = "Controller", .num = 1, .key = "opt.controller"},
    {.text = "Keyboard", .num = 2, .key = "opt.keyboard"}};
// Which controller those prompts draw. num is the PadSet value
// engine/input/glyph_set.h declares. Auto reads the connected pad, and falls
// back to the 360, whose art is the one the disc ships.
constexpr SettingOption kPadGlyphSet[] = {
    {.text = "Auto", .num = -1, .key = "opt.auto"},
    {.text = "Xbox 360", .num = 0, .key = "opt.pad_xbox360"},
    {.text = "Xbox", .num = 1, .key = "opt.pad_xbox"},
    {.text = "PlayStation", .num = 2, .key = "opt.pad_playstation"},
    {.text = "Switch", .num = 3, .key = "opt.pad_switch"},
    {.text = "Steam Deck", .num = 4, .key = "opt.pad_steamdeck"}};
// Stock game options. num is the guest value, not the widget index: the guest's
// page one refresh inverts several of these when it picks an index, but a row
// here matches on value, so On stays 1 and Off stays 0.
constexpr SettingOption kTextSpeed[] = {{.text = "Slow", .num = 0, .key = "opt.slow"},
                                 {.text = "Normal",
                                  .num = 1,
                                  .key = "opt.normal"},
                                 {.text = "Fast", .num = 2, .key = "opt.fast"},
                                 {.text = "Very Fast",
                                  .num = 3,
                                  .key = "opt.very_fast"}};
constexpr SettingOption kTextSize[] = {{.text = "Small", .num = 0, .key = "opt.small"},
                                {.text = "Normal",
                                 .num = 1,
                                 .key = "opt.normal"},
                                {.text = "Large", .num = 2, .key = "opt.large"}};
constexpr SettingOption kTargetFirst[] = {
    {.text = "Lowest HP", .num = 0, .key = "opt.lowest_hp"},
    {.text = "Left", .num = 1, .key = "opt.left"},
    {.text = "Center", .num = 2, .key = "opt.center"},
    {.text = "Right", .num = 3, .key = "opt.right"}};

// The guest stores these sliders as -1 through 1 and the rows show 0 to 100.
// The stock screen steps 0.05, which is 2.5% and reads as an uneven 2, 3, 2, 3
// once rounded for display, so reblue steps a whole percent instead. Nothing
// requires matching the guest's step size: the value is written directly and
// its applicator takes any float.
constexpr double kStockSliderStep = 1.0;
constexpr double ToPercent(double v) { return (v + 1.0) * 50.0; }
constexpr double FromPercent(double v) { return v / 50.0 - 1.0; }

// Percent runs 0 to 100, so this is a rounding that stays constexpr.
constexpr double SnapPercent(double v) {
  return static_cast<double>(static_cast<int>(v + 0.5));
}

// Every stock row binds to one GameOptions option, so the option is the only
// part worth writing per row.
template <engine::Option O> constexpr SettingBinding OptInt() {
  return {.get =
              [] {
                return static_cast<double>(
                    engine::GameOptions::Get().Value<O>());
              },
          .set =
              [](double v) {
                return engine::GameOptions::Get().SetValue<O>(
                    static_cast<i32>(v));
              },
          .defaultValue = [] {
            return static_cast<double>(
                engine::GameOptions::Get().DefaultValue<O>());
          }};
}

template <engine::Option O> constexpr SettingBinding OptPercent() {
  return {.get = [] { return ToPercent(engine::GameOptions::Get().Value<O>()); },
          .set = [](double v) {
            // Snapped, so the row shows whole percents whatever odd value
            // the save started from.
            return engine::GameOptions::Get().SetValue<O>(
                FromPercent(SnapPercent(v)));
          },
          .defaultValue = [] {
            return ToPercent(engine::GameOptions::Get().DefaultValue<O>());
          }};
}

// A bd row writes from code, at the title layer until launch. An SDK row
// writes at the runtime layer, where the registry's text path put it.
enum class RowWrite { FromCode, Runtime };

template <typename T> double SettingNum(const std::string &text) {
  if constexpr (std::is_same_v<T, bool>)
    return text == "true" ? 1.0 : 0.0;
  else
    return std::strtod(text.c_str(), nullptr);
}

// A restart-bound setting reads as the value the run started with until the
// next start. Its row shows the value that start will use.
template <typename T> double ReadSetting(const rex::Setting<T> *setting) {
  if (!setting)
    return 0.0;
  if constexpr (std::is_same_v<T, bool>)
    return setting->GetPending() ? 1.0 : 0.0;
  else
    return static_cast<double>(setting->GetPending());
}

template <typename T> double ReadDefault(const rex::Setting<T> *setting) {
  return setting ? SettingNum<T>(setting->GetDefaultText()) : 0.0;
}

template <typename T>
bool WriteSetting(rex::Setting<T> *setting, double v, RowWrite how) {
  if (!setting)
    return false;
  T value{};
  if constexpr (std::is_same_v<T, bool>)
    value = v != 0.0;
  else
    value = static_cast<T>(v);
  const rex::Result<void> written =
      how == RowWrite::Runtime ? setting->Set(rex::SettingLayer::kRuntime, value)
                               : setting->Set(value);
  return written.has_value();
}

template <typename M> struct MemberSetting;
template <typename Owner, typename S> struct MemberSetting<S Owner::*> {
  using type = S;
};
template <auto Member>
using SettingOf = typename MemberSetting<decltype(Member)>::type;

template <auto Member> SettingOf<Member> *BdSetting() {
  return &(cvars::Get().*Member);
}

template <auto Member> rex::SettingBase *BdBase() { return BdSetting<Member>(); }

template <auto Member> SettingOf<Member> *UISetting() {
  auto *ui = REX_UI();
  return ui ? &(ui->GetSettings().*Member) : nullptr;
}

template <auto Member> SettingOf<Member> *AudioSetting() {
  auto *audio = REX_AUDIO();
  return audio ? &(audio->GetSettings().*Member) : nullptr;
}

template <auto Member> SettingOf<Member> *InputSetting() {
  auto *input = REX_INPUT();
  return input ? &(input->GetSettings().*Member) : nullptr;
}

template <auto Member> SettingOf<Member> *GraphicsSetting() {
  auto *graphics = REX_GRAPHICS();
  return graphics ? &(graphics->GetSettings().*Member) : nullptr;
}

using rex::apu::AudioSettings;
using rex::gpu::GraphicsSettings;
using rex::hid::InputSettings;
using rex::ui::UISettings;

// Setting is a captureless function returning the setting, null when the
// system that owns it is absent, which leaves the row inert.
template <auto Setting> double ReadRow() { return ReadSetting(Setting()); }

template <auto Setting> double DefaultRow() { return ReadDefault(Setting()); }

double DisplayModeDefault() {
  auto *ui = REX_UI();
  if (!ui || ReadDefault(&ui->GetSettings().fullscreen) == 0.0)
    return 0.0;
  return ReadDefault(&ui->GetSettings().fullscreen_exclusive) != 0.0 ? 2.0
                                                                       : 1.0;
}

template <auto Setting, RowWrite How = RowWrite::FromCode>
constexpr SettingBinding CvarRow() {
  return {.get = ReadRow<Setting>,
          .set = [](double v) { return WriteSetting(Setting(), v, How); },
          .defaultValue = DefaultRow<Setting>};
}

// Two SDK settings one option writes together, from its num and num2. The
// first decides the result and the second follows it unchecked.
template <auto First, auto Second> constexpr auto CvarPair() {
  return +[](double first, double second) {
    if (!WriteSetting(First(), first, RowWrite::Runtime))
      return false;
    (void)WriteSetting(Second(), second, RowWrite::Runtime);
    return true;
  };
}

// The compass, the dungeon minimap and the party cards. Battle is unaffected.
constexpr SettingOption kHudMode[] = {
    {.text = "Off", .num = 2, .key = "opt.off"},
    {.text = "Auto-Hide", .num = 1, .key = "opt.auto_hide"},
    {.text = "On", .num = 0, .key = "opt.on"}};
constexpr SettingOption kMSAA[] = {{.text = "Off", .num = 0, .key = "opt.off"},
                                   {.text = "2x", .num = 2},
                                   {.text = "4x", .num = 4},
                                   {.text = "8x", .num = 8}};
constexpr SettingOption kSuperSampling[] = {
    {.text = "Off", .num = 1, .key = "opt.off"},
    {.text = "On", .num = 2, .key = "opt.on"}};
// bd.anisotropy keeps its 0..16 range for anyone who wants a middle step, but
// the menus offer the two ends of it.
constexpr i32 kAnisotropyOn = 16;
constexpr SettingOption kAniso[] = {
    {.text = "Off", .num = 0, .key = "opt.off"},
    {.text = "On", .num = kAnisotropyOn, .key = "opt.on"}};
constexpr SettingOption kBloomQuality[] = {
    {.text = "Low",
     .num = static_cast<double>(static_cast<i32>(BloomQuality::Low)),
     .key = bd::ToString(BloomQuality::Low)},
    {.text = "Medium",
     .num = static_cast<double>(static_cast<i32>(BloomQuality::Medium)),
     .key = bd::ToString(BloomQuality::Medium)},
    {.text = "High",
     .num = static_cast<double>(static_cast<i32>(BloomQuality::High)),
     .key = bd::ToString(BloomQuality::High)}};
constexpr SettingOption kReflectionQuality[] = {
    {.text = "Low",
     .num = static_cast<double>(static_cast<i32>(ReflectionQuality::Low)),
     .key = bd::ToString(ReflectionQuality::Low)},
    {.text = "Medium",
     .num =
         static_cast<double>(static_cast<i32>(ReflectionQuality::Medium)),
     .key = bd::ToString(ReflectionQuality::Medium)},
    {.text = "High",
     .num = static_cast<double>(static_cast<i32>(ReflectionQuality::High)),
     .key = bd::ToString(ReflectionQuality::High)}};
constexpr SettingOption EnhancedShadowsOption(EnhancedShadows level,
                                              const char *text) {
  return {.text = text,
          .num = static_cast<double>(static_cast<i32>(level)),
          .key = bd::ToString(level)};
}
constexpr SettingOption kEnhancedShadows[] = {
    EnhancedShadowsOption(EnhancedShadows::Off, "Off"),
    EnhancedShadowsOption(EnhancedShadows::Low, "Low"),
    EnhancedShadowsOption(EnhancedShadows::Medium, "Medium"),
    EnhancedShadowsOption(EnhancedShadows::High, "High")};
constexpr SettingOption kShadowQuality[] = {
    {.text = "1x", .num = 1.0, .num2 = 1024},
    {.text = "2x", .num = 2.0, .num2 = 2048},
    {.text = "3x", .num = 3.0, .num2 = 4096},
    {.text = "4x", .num = 4.0, .num2 = 8192},
    {.text = "5x", .num = 5.0, .num2 = 8192},
    {.text = "6x", .num = 6.0, .num2 = 8192}};
// Quality Preset row: "Custom" (index kPresetCustom) is a read-only state
// shown when the current settings match no bundle, never a selectable target.
// Keys come from bd::ToString so this row and the installer's tier buttons
// cannot drift apart.
constexpr int kPresetCustom = static_cast<int>(QualityPreset::Custom);
constexpr SettingOption kPresetOpts[] = {
    {.text = "Low", .num = 0, .key = bd::ToString(QualityPreset::Low)},
    {.text = "Medium",
     .num = 1,
     .key = bd::ToString(QualityPreset::Medium)},
    {.text = "High", .num = 2, .key = bd::ToString(QualityPreset::High)},
    {.text = "Ultra",
     .num = 3,
     .key = bd::ToString(QualityPreset::Ultra)},
    {.text = "Custom",
     .num = 4,
     .key = bd::ToString(QualityPreset::Custom)}};

template <size_t N> constexpr int OptCount(const SettingOption (&)[N]) {
  return static_cast<int>(N);
}

// The stock game options first, in the order the guest's own page one lists
// them, then reblue's rows.
constexpr SettingRow kGameSettings[] = {
    {.label = "settings.gameplay.text_speed.label",
     .group = "menu.header.text",
     .desc = "settings.gameplay.text_speed.desc",
     .binding = OptInt<engine::Option::MsgSpeed>(),
     .options = kTextSpeed,
     .count = OptCount(kTextSpeed)},
    {.label = "settings.gameplay.text_size.label",
     .group = "menu.header.text",
     .desc = "settings.gameplay.text_size.desc",
     .binding = OptInt<engine::Option::MsgSize>(),
     .options = kTextSize,
     .count = OptCount(kTextSize),
     .hidden = TextSizeHidden},
    {.label = "settings.gameplay.ruby.label",
     .group = "menu.header.text",
     .desc = "settings.gameplay.ruby.desc",
     .binding = OptInt<engine::Option::Ruby>(),
     .options = kOnOff,
     .count = OptCount(kOnOff),
     .hidden = RubyHidden},
    {.label = "settings.gameplay.subtitles.label",
     .group = "menu.header.text",
     .desc = "settings.gameplay.subtitles.desc",
     .binding = OptInt<engine::Option::Subtitles>(),
     .options = kOnOff,
     .count = OptCount(kOnOff)},
    {.label = "settings.gameplay.ui_language.label",
     .group = "menu.header.text",
     .desc = "settings.gameplay.ui_language.desc",
     .binding = {.setText =
                     [](const char *code) {
                       return bd::cvars::Get().language.Set(code).has_value();
                     }},
     .ui = RowUi::SliderSteps,
     .restart = BdBase<&cvars::Table::language>,
     .special = SettingSpecial::Language},
    {.label = "settings.gameplay.voice_language.label",
     .group = "menu.header.text",
     .desc = "settings.gameplay.voice_language.desc",
     .binding = OptInt<engine::Option::VoiceType>(),
     .ui = RowUi::SliderSteps,
     .special = SettingSpecial::VoiceLanguage,
     .hidden = VoiceLanguageHidden},
    {.label = "settings.gameplay.audio_hints.label",
     .group = "menu.header.battle_field",
     .desc = "settings.gameplay.audio_hints.desc",
     .binding = OptInt<engine::Option::AudioHints>(),
     .options = kOnOff,
     .count = OptCount(kOnOff)},
    {.label = "settings.gameplay.battle_hints.label",
     .group = "menu.header.battle_field",
     .desc = "settings.gameplay.battle_hints.desc",
     .binding = OptInt<engine::Option::BattleHints>(),
     .options = kOnOff,
     .count = OptCount(kOnOff)},
    {.label = "settings.gameplay.skip_events.label",
     .group = "menu.header.battle_field",
     .desc = "settings.gameplay.skip_events.desc",
     .binding = OptInt<engine::Option::SkipEvents>(),
     .options = kOnOff,
     .count = OptCount(kOnOff)},
    {.label = "settings.gameplay.show_tutorials.label",
     .group = "menu.header.battle_field",
     .desc = "settings.gameplay.show_tutorials.desc",
     .binding = CvarRow<BdSetting<&cvars::Table::disable_tutorials>>(),
     .options = kOnOffInverted,
     .count = OptCount(kOnOffInverted)},
    {.label = "settings.gameplay.target_first.label",
     .group = "menu.header.battle_field",
     .desc = "settings.gameplay.target_first.desc",
     .binding = OptInt<engine::Option::TargetFirst>(),
     .options = kTargetFirst,
     .count = OptCount(kTargetFirst)},
    {.label = "settings.gameplay.save_anywhere.label",
     .group = "menu.header.battle_field",
     .desc = "settings.gameplay.save_anywhere.desc",
     .binding = CvarRow<BdSetting<&cvars::Table::save_anywhere>>(),
     .options = kOnOff,
     .count = OptCount(kOnOff)},
    {.label = "settings.gameplay.difficulty.label",
     .group = "menu.header.battle_field",
     .desc = "settings.gameplay.difficulty.desc",
     .binding = {.get =
                     [] {
                       return static_cast<double>(
                           engine::Config::Get().Difficulty());
                     },
                 .set =
                     [](double v) {
                       return engine::Config::Get().SetDifficulty(
                           static_cast<engine::Difficulty>(
                               static_cast<u32>(v)));
                     }},
     .options = kDifficulty,
     .count = OptCount(kDifficulty),
     .surface = RowSurface::InGame},
    {.label = "settings.display.fov.label",
     .group = "menu.header.battle_field",
     .desc = "settings.display.fov.desc",
     .binding = CvarRow<BdSetting<&cvars::Table::fov_offset>>(),
     .ui = RowUi::SliderSteps,
     .options = kFOV,
     .count = OptCount(kFOV),
     .commit = RowCommit::Preview},
    {.label = "settings.gameplay.update_check.label",
     .group = "menu.header.system",
     .desc = "settings.gameplay.update_check.desc",
     .binding = CvarRow<BdSetting<&cvars::Table::update_check>>(),
     .options = kOnOff,
     .count = OptCount(kOnOff)},
    {.label = "settings.gameplay.update_channel.label",
     .group = "menu.header.system",
     .desc = "settings.gameplay.update_channel.desc",
     .binding = {.get =
                     [] {
                       return static_cast<double>(
                           bd::GetUpdateChannel());
                     },
                 .set =
                     [](double v) {
                       return bd::cvars::Get().update_channel.Set(std::string(bd::ToString(static_cast<UpdateChannel>(static_cast<i32>(v))))).has_value();
                     },
                 .defaultValue =
                     [] {
                       const bool nightly =
                           bd::cvars::Get().update_channel.GetDefaultText() ==
                           bd::ToString(UpdateChannel::Nightly);
                       return static_cast<double>(
                           nightly ? UpdateChannel::Nightly
                                   : UpdateChannel::Stable);
                     }},
     .options = kUpdateChannel,
     .count = OptCount(kUpdateChannel)},
    {.label = "settings.gameplay.developer_mode.label",
     .group = "menu.header.system",
     .desc = "settings.gameplay.developer_mode.desc",
     .binding = CvarRow<BdSetting<&cvars::Table::devmode>>(),
     .options = kOnOff,
     .count = OptCount(kOnOff),
     .restart = BdBase<&cvars::Table::devmode>},
};

constexpr SettingRow kUISettings[] = {
    {.label = "settings.gameplay.hud.label",
     .group = "menu.header.hud",
     .desc = "settings.gameplay.hud.desc",
     .binding = {.get =
                     [] {
                       return static_cast<double>(
                           bd::cvars::Get().hud_mode.Get());
                     },
                 .set =
                     [](double v) {
                       return bd::cvars::Get().hud_mode.Set(static_cast<i32>(v)).has_value();
                     },
                 .defaultValue =
                     DefaultRow<BdSetting<&cvars::Table::hud_mode>>},
     .options = kHudMode,
     .count = OptCount(kHudMode)},
    {.label = "settings.gameplay.hud_fade_delay.label",
     .group = "menu.header.hud",
     .desc = "settings.gameplay.hud_fade_delay.desc",
     .binding = CvarRow<BdSetting<&cvars::Table::hud_fade_delay>>(),
     .ui = RowUi::Slider,
     .smin = kHudFadeDelayMin,
     .smax = kHudFadeDelayMax,
     .sstep = 1.0,
     .sfmt = "%.0f"},
    {.label = "settings.display.cursor_auto_hide.label",
     .group = "menu.header.hud",
     .desc = "settings.display.cursor_auto_hide.desc",
     .binding = {.get =
                     [] {
                       auto *ui = REX_UI();
                       return ui ? ui->GetSettings().cursor_timeout.Get() : 0.0;
                     },
                 .set =
                     [](double v) {
                       auto *ui = REX_UI();
                       return ui && ui->GetSettings()
                                        .cursor_timeout
                                        .Set(rex::SettingLayer::kRuntime,
                                             static_cast<f64>(static_cast<i32>(v)))
                                        .has_value();
                     },
                 .defaultValue =
                     DefaultRow<UISetting<&UISettings::cursor_timeout>>},
     .ui = RowUi::Slider,
     .smin = 0.0,
     .smax = 30.0,
     .sstep = 1.0,
     .sfmt = "%.0f"},
    {.label = "settings.gameplay.show_custom_minimaps.label",
     .group = "menu.header.maps",
     .desc = "settings.gameplay.show_custom_minimaps.desc",
     .binding = CvarRow<BdSetting<&cvars::Table::show_custom_minimaps>>(),
     .options = kOnOff,
     .count = OptCount(kOnOff)},
    {.label = "settings.gameplay.map_gimmick_markers.label",
     .group = "menu.header.maps",
     .desc = "settings.gameplay.map_gimmick_markers.desc",
     .binding = CvarRow<BdSetting<&cvars::Table::map_gimmick_markers>>(),
     .options = kOnOff,
     .count = OptCount(kOnOff)},
    {.label = "settings.gameplay.map_exit_markers.label",
     .group = "menu.header.maps",
     .desc = "settings.gameplay.map_exit_markers.desc",
     .binding = CvarRow<BdSetting<&cvars::Table::map_exit_markers>>(),
     .options = kOnOff,
     .count = OptCount(kOnOff)},
    {.label = "settings.gameplay.glyph_set.label",
     .group = "menu.header.button_icons",
     .desc = "settings.gameplay.glyph_set.desc",
     .binding = CvarRow<BdSetting<&cvars::Table::glyph_set>>(),
     .options = kGlyphSet,
     .count = OptCount(kGlyphSet)},
    {.label = "settings.gameplay.pad_glyphs.label",
     .group = "menu.header.button_icons",
     .desc = "settings.gameplay.pad_glyphs.desc",
     .binding = CvarRow<BdSetting<&cvars::Table::glyph_pad>>(),
     .ui = RowUi::SliderSteps,
     .options = kPadGlyphSet,
     .count = OptCount(kPadGlyphSet)},
};

constexpr SettingRow kVideoSettings[] = {
    {.label = "settings.display.display_mode.label",
     .group = "menu.header.window",
     .desc = "settings.display.display_mode.desc",
     .binding = {.get = DisplayModeNum,
                 .setPair = CvarPair<UISetting<&UISettings::fullscreen>,
                                     UISetting<&UISettings::fullscreen_exclusive>>(),
                 .defaultValue = DisplayModeDefault},
     .options = kDisplayMode,
     .count = OptCount(kDisplayMode),
     .commit = RowCommit::Display},
    {.label = "settings.display.monitor.label",
     .group = "menu.header.window",
     .desc = "settings.display.monitor.desc",
     .binding = CvarRow<UISetting<&UISettings::monitor>, RowWrite::Runtime>(),
     .ui = RowUi::SliderSteps,
     .special = SettingSpecial::Monitor,
     .commit = RowCommit::Display},
    {.label = "settings.display.resolution.label",
     .group = "menu.header.window",
     .desc = "settings.display.resolution.desc",
     .binding = {.get = RenderResolutionNum,
                 .setText = SetRenderResolution,
                 .defaultValue = [] { return kResolutionAuto; }},
     .ui = RowUi::SliderSteps,
     .options = kResolution,
     .count = OptCount(kResolution),
     .commit = RowCommit::Display},
    {.label = "settings.display.window_size.label",
     .group = "menu.header.window",
     .desc = "settings.display.window_size.desc",
     .binding = {.get = ReadRow<UISetting<&UISettings::window_width>>,
                 .setPair = CvarPair<UISetting<&UISettings::window_width>,
                                     UISetting<&UISettings::window_height>>(),
                 .defaultValue =
                     DefaultRow<UISetting<&UISettings::window_width>>},
     .ui = RowUi::SliderSteps,
     .options = kWindowSize,
     .count = OptCount(kWindowSize),
     .windowedGated = true,
     .special = SettingSpecial::WindowSize,
     .commit = RowCommit::Display},
    {.label = "settings.display.aspect_ratio.label",
     .group = "menu.header.window",
     .desc = "settings.display.aspect_ratio.desc",
     .binding = CvarRow<BdSetting<&cvars::Table::aspect_ratio>>(),
     .ui = RowUi::SliderSteps,
     .options = kAspect,
     .count = OptCount(kAspect)},
    {.label = "settings.display.fps_limit.label",
     .group = "menu.header.window",
     .desc = "settings.display.fps_limit.desc",
     .binding = {
         .get =
             [] {
               return static_cast<double>(bd::gpu::GetFPSLimit());
             },
         .set =
             [](double v) {
               return bd::gpu::SetFPSLimit(static_cast<i32>(v));
             },
         .defaultValue =
             DefaultRow<GraphicsSetting<&GraphicsSettings::frame_limit>>},
     .ui = RowUi::SliderSteps,
     .options = kFPS,
     .count = OptCount(kFPS)},
    {.label = "settings.display.vsync.label",
     .group = "menu.header.window",
     .desc = "settings.display.vsync.desc",
     .binding = {
         .get = [] { return bd::gpu::IsVsyncEnabled() ? 1.0 : 0.0; },
         .set =
             [](double v) { return bd::gpu::SetVsync(v != 0.0); },
         .defaultValue = DefaultRow<GraphicsSetting<&GraphicsSettings::vsync>>},
     .options = kOnOff,
     .count = OptCount(kOnOff)},
    {.label = "settings.display.brightness.label",
     .group = "menu.header.window",
     .desc = "settings.display.brightness.desc",
     .binding = OptPercent<engine::Option::Brightness>(),
     .ui = RowUi::Slider,
     .smin = 0.0,
     .smax = 100.0,
     .sstep = kStockSliderStep,
     .sfmt = "%.0f%%",
     .commit = RowCommit::Preview},
    {.label = "settings.graphics.quality_preset.label",
     .group = "menu.header.quality",
     .desc = "settings.graphics.quality_preset.desc",
     .binding = {.get =
                     [] {
                       return static_cast<double>(
                           static_cast<u32>(Preset()));
                     },
                 .set =
                     [](double v) {
                       return SetPreset(
                           static_cast<QualityPreset>(
                               static_cast<u32>(v)));
                     }},
     .options = kPresetOpts,
     .count = OptCount(kPresetOpts),
     .optionDisabled =
         [](const SettingOption &o) {
           return static_cast<int>(o.num) == kPresetCustom &&
                  Preset() != QualityPreset::Custom;
         }},
    {.label = "settings.graphics.msaa.label",
     .group = "menu.header.quality",
     .desc = "settings.graphics.msaa.desc",
     .binding = CvarRow<BdSetting<&cvars::Table::msaa>>(),
     .options = kMSAA,
     .count = OptCount(kMSAA)},
    {.label = "settings.graphics.supersampling.label",
     .group = "menu.header.quality",
     .desc = "settings.graphics.supersampling.desc",
     .binding = CvarRow<BdSetting<&cvars::Table::supersampling>>(),
     .options = kSuperSampling,
     .count = OptCount(kSuperSampling)},
    {.label = "settings.graphics.anisotropic.label",
     .group = "menu.header.quality",
     .desc = "settings.graphics.anisotropic.desc",
     .binding = {.get =
                     [] {
                       return bd::cvars::Get().anisotropy.Get() > 0
                                  ? static_cast<double>(kAnisotropyOn)
                                  : 0.0;
                     },
                 .set =
                     [](double v) {
                       return bd::cvars::Get().anisotropy.Set(static_cast<i32>(v)).has_value();
                     },
                 .defaultValue =
                     [] {
                       return DefaultRow<
                                  BdSetting<&cvars::Table::anisotropy>>() > 0.0
                                  ? static_cast<double>(kAnisotropyOn)
                                  : 0.0;
                     }},
     .options = kAniso,
     .count = OptCount(kAniso)},
    {.label = "settings.graphics.shadow_quality.label",
     .group = "menu.header.quality",
     .desc = "settings.graphics.shadow_quality.desc",
     .binding = {.get = [] { return bd::cvars::Get().shadow_distance.Get(); },
                 .setPair =
                     [](double distance, double dimension) {
                       return SetShadowQuality(distance,
                                               static_cast<i32>(dimension));
                     },
                 .defaultValue =
                     DefaultRow<BdSetting<&cvars::Table::shadow_distance>>},
     .ui = RowUi::SliderSteps,
     .options = kShadowQuality,
     .count = OptCount(kShadowQuality),
     // Written as it is adjusted, so the Enhanced Shadows row below shows the
     // levels the new step allows right away.
     .commit = RowCommit::Preview},
    // Shows the level in effect and grays out the ones Shadow Quality does
    // not allow. The chosen level stays saved, so raising Shadow Quality
    // brings it back.
    {.label = "settings.graphics.enhanced_shadows.label",
     .group = "menu.header.quality",
     .desc = "settings.graphics.enhanced_shadows.desc",
     .binding = {.get =
                     [] {
                       const auto &c = bd::cvars::Get();
                       return static_cast<double>(static_cast<i32>(
                           EffectiveEnhancedShadows(
                               static_cast<EnhancedShadows>(
                                   c.enhanced_shadows.Get()),
                               c.shadow_dimension.Get())));
                     },
                 .set =
                     [](double v) {
                       return bd::cvars::Get()
                           .enhanced_shadows.Set(static_cast<i32>(v))
                           .has_value();
                     },
                 .defaultValue =
                     DefaultRow<BdSetting<&cvars::Table::enhanced_shadows>>},
     .ui = RowUi::SliderSteps,
     .options = kEnhancedShadows,
     .count = OptCount(kEnhancedShadows),
     .optionDisabled =
         [](const SettingOption &o) {
           return static_cast<i32>(o.num) >
                  static_cast<i32>(MaxEnhancedShadows(
                      bd::cvars::Get().shadow_dimension.Get()));
         },
     .commit = RowCommit::Preview},
    {.label = "settings.graphics.reflections.label",
     .group = "menu.header.quality",
     .desc = "settings.graphics.reflections.desc",
     .binding = CvarRow<BdSetting<&cvars::Table::reflection_quality>>(),
     .ui = RowUi::SliderSteps,
     .options = kReflectionQuality,
     .count = OptCount(kReflectionQuality)},
    {.label = "settings.graphics.bloom.label",
     .group = "menu.header.quality",
     .desc = "settings.graphics.bloom.desc",
     .binding = CvarRow<BdSetting<&cvars::Table::bloom_quality>>(),
     .ui = RowUi::SliderSteps,
     .options = kBloomQuality,
     .count = OptCount(kBloomQuality)},
    // Counted in percent, so the row reads as how much of the effect is left
    // rather than as the multiplier the setting stores.
    {.label = "settings.graphics.depth_of_field.label",
     .group = "menu.header.quality",
     .desc = "settings.graphics.depth_of_field.desc",
     .binding = {.get =
                     [] { return bd::cvars::Get().dof_strength.Get() * 100.0; },
                 .set =
                     [](double v) {
                       return bd::cvars::Get().dof_strength.Set(v / 100.0).has_value();
                     },
                 .defaultValue =
                     [] {
                       return DefaultRow<
                                  BdSetting<&cvars::Table::dof_strength>>() *
                              100.0;
                     }},
     .ui = RowUi::Slider,
     .smin = 0.0,
     .smax = 100.0,
     .sstep = 5.0,
     .sfmt = "%.0f%%"},
};

constexpr SettingRow kAudioSettings[] = {
    {.label = "settings.audio.master_volume.label",
     .group = "menu.header.volume",
     .desc = "settings.audio.master_volume.desc",
     .binding = CvarRow<AudioSetting<&AudioSettings::gain>, RowWrite::Runtime>(),
     .ui = RowUi::Slider,
     .smin = 0.0,
     .smax = 2.0,
     .sstep = 0.05,
     .sfmt = "%.2f",
     .commit = RowCommit::Preview},
    {.label = "settings.audio.music.label",
     .group = "menu.header.volume",
     .desc = "settings.audio.music.desc",
     .binding = OptPercent<engine::Option::MusicVolume>(),
     .ui = RowUi::Slider,
     .smin = 0.0,
     .smax = 100.0,
     .sstep = kStockSliderStep,
     .sfmt = "%.0f%%",
     .commit = RowCommit::Preview},
    // One row, two buses: the stock screen steps the effect and voice levels
    // together and reblue keeps that rather than splitting them.
    {.label = "settings.audio.sound_effects.label",
     .group = "menu.header.volume",
     .desc = "settings.audio.sound_effects.desc",
     .binding = OptPercent<engine::Option::SeVolume>(),
     .ui = RowUi::Slider,
     .smin = 0.0,
     .smax = 100.0,
     .sstep = kStockSliderStep,
     .sfmt = "%.0f%%",
     .commit = RowCommit::Preview},
    {.label = "settings.audio.mute_unfocused.label",
     .group = "menu.header.volume",
     .desc = "settings.audio.mute_unfocused.desc",
     .binding = CvarRow<AudioSetting<&AudioSettings::mute_unfocused>,
                        RowWrite::Runtime>(),
     .options = kOnOff,
     .count = OptCount(kOnOff)},
    {.label = "settings.audio.center_level.label",
     .group = "menu.header.speakers",
     .desc = "settings.audio.center_level.desc",
     .binding = CvarRow<AudioSetting<&AudioSettings::center>, RowWrite::Runtime>(),
     .ui = RowUi::Slider,
     .smin = 0.0,
     .smax = 2.0,
     .sstep = 0.05,
     .sfmt = "%.2f"},
    {.label = "settings.audio.surround_level.label",
     .group = "menu.header.speakers",
     .desc = "settings.audio.surround_level.desc",
     .binding =
         CvarRow<AudioSetting<&AudioSettings::surround>, RowWrite::Runtime>(),
     .ui = RowUi::Slider,
     .smin = 0.0,
     .smax = 2.0,
     .sstep = 0.05,
     .sfmt = "%.2f"},
    {.label = "settings.audio.lfe_level.label",
     .group = "menu.header.speakers",
     .desc = "settings.audio.lfe_level.desc",
     .binding = CvarRow<AudioSetting<&AudioSettings::lfe>, RowWrite::Runtime>(),
     .ui = RowUi::Slider,
     .smin = 0.0,
     .smax = 2.0,
     .sstep = 0.05,
     .sfmt = "%.2f"},
};

constexpr SettingRow kControlsSettings[] = {
    {.label = "settings.controls.bindings.label",
     .group = "menu.header.bindings",
     .desc = "settings.controls.bindings.desc",
     .ui = RowUi::Action,
     .action = SettingAction::Keybinds},
    {.label = "settings.binds.mouse_input",
     .group = "menu.header.bindings",
     .desc = "settings.binds.mouse_input_desc",
     .binding = CvarRow<BdSetting<&cvars::Table::mouse_input>>(),
     .options = kOnOff,
     .count = OptCount(kOnOff)},
    {.label = "settings.binds.keyboard_input",
     .group = "menu.header.bindings",
     .desc = "settings.binds.keyboard_input_desc",
     .binding = CvarRow<BdSetting<&cvars::Table::keyboard_input>>(),
     .options = kOnOff,
     .count = OptCount(kOnOff)},
    {.label = "settings.gameplay.camera_invert_x.label",
     .group = "menu.header.camera",
     .desc = "settings.gameplay.camera_invert_x.desc",
     .binding = CvarRow<BdSetting<&cvars::Table::camera_invert_x>>(),
     .options = kOnOff,
     .count = OptCount(kOnOff)},
    {.label = "settings.gameplay.camera_invert_y.label",
     .group = "menu.header.camera",
     .desc = "settings.gameplay.camera_invert_y.desc",
     .binding = CvarRow<BdSetting<&cvars::Table::camera_invert_y>>(),
     .options = kOnOff,
     .count = OptCount(kOnOff)},
    {.label = "settings.gameplay.camera_recenter.label",
     .group = "menu.header.camera",
     .desc = "settings.gameplay.camera_recenter.desc",
     .binding = CvarRow<BdSetting<&cvars::Table::camera_recenter>>(),
     .options = kOnOff,
     .count = OptCount(kOnOff)},
    {.label = "settings.controls.camera_speed.label",
     .group = "menu.header.controller",
     .desc = "settings.controls.camera_speed.desc",
     .binding = CvarRow<BdSetting<&cvars::Table::camera_speed>>(),
     .ui = RowUi::Slider,
     .smin = kCameraSpeedMin,
     .smax = kCameraSpeedMax,
     .sstep = 0.10,
     .sfmt = "%.2f"},
    {.label = "settings.controls.vibration.label",
     .group = "menu.header.controller",
     .desc = "settings.controls.vibration.desc",
     .binding = {.get =
                     [] {
                       return bd::engine::IsVibrationEnabled() ? 1.0 : 0.0;
                     },
                 .set =
                     [](double v) {
                       return bd::engine::SetVibration(v != 0.0);
                     },
                 .defaultValue =
                     DefaultRow<InputSetting<&InputSettings::vibration>>},
     .options = kOnOff,
     .count = OptCount(kOnOff)},
    {.label = "settings.controls.background_input.label",
     .group = "menu.header.controller",
     .desc = "settings.controls.background_input.desc",
     .binding = CvarRow<InputSetting<&InputSettings::background_input>,
                        RowWrite::Runtime>(),
     .options = kOnOff,
     .count = OptCount(kOnOff)},
    {.label = "settings.controls.mouse_sensitivity.label",
     .group = "menu.header.keyboard_mouse",
     .desc = "settings.controls.mouse_sensitivity.desc",
     .binding = CvarRow<InputSetting<&InputSettings::mnk_sensitivity>,
                        RowWrite::Runtime>(),
     .ui = RowUi::Slider,
     .smin = 0.25,
     .smax = 10.0,
     .sstep = 0.25},
    {.label = "settings.controls.mouse_cursor_opacity.label",
     .group = "menu.header.keyboard_mouse",
     .desc = "settings.controls.mouse_cursor_opacity.desc",
     .binding = CvarRow<BdSetting<&cvars::Table::mouse_cursor_opacity>>(),
     .ui = RowUi::Slider,
     .smin = static_cast<double>(kMouseCursorOpacityMin),
     .smax = static_cast<double>(kMouseCursorOpacityMax),
     .sstep = 5.0,
     .sfmt = "%.0f"},
    {.label = "settings.controls.mouse_cursor_sfx.label",
     .group = "menu.header.keyboard_mouse",
     .desc = "settings.controls.mouse_cursor_sfx.desc",
     .binding = CvarRow<BdSetting<&cvars::Table::mouse_cursor_sfx>>(),
     .options = kOnOff,
     .count = OptCount(kOnOff)},
    {.label = "settings.controls.mouse_edge_scroll.label",
     .group = "menu.header.keyboard_mouse",
     .desc = "settings.controls.mouse_edge_scroll.desc",
     .binding = CvarRow<BdSetting<&cvars::Table::mouse_edge_scroll>>(),
     .options = kOnOff,
     .count = OptCount(kOnOff)},
};

// The one row that is an action rather than a state. "+1" reads as something
// applied once, which is what it is: the row fires and puts itself back to Off,
// so an On/Off pair would sit there claiming a state it does not hold.
constexpr SettingOption kActionOnce[] = {
    {.text = "Off", .num = 0, .key = "opt.off"},
    {.text = "+1", .num = 1}};

// Multiplier steps, not free values: a menu row cycles a fixed list, and these
// are the ones worth offering. The setting behind each row still takes
// anything.
constexpr SettingOption kCheatMult[] = {
    {.text = "Off", .num = 1, .key = "opt.off"},
    {.text = "2x", .num = 2},
    {.text = "5x", .num = 5},
    {.text = "10x", .num = 10}};
constexpr SettingOption kRewardMult[] = {
    {.text = "Off", .num = 1, .key = "opt.off"},
    {.text = "2x", .num = 2},
    {.text = "3x", .num = 3},
    {.text = "5x", .num = 5}};
constexpr SettingOption kStatBonus[] = {
    {.text = "Off", .num = 0, .key = "opt.off"},
    {.text = "+999", .num = 999},
    {.text = "+9999", .num = 9999}};

constexpr double DefaultOff() { return 0.0; }
constexpr double DefaultMult() { return 1.0; }

// Every row here writes through the engine layer rather than at guest memory
// directly, so a pin is a value the game could have stored itself.
constexpr SettingRow kCheatSettings[] = {
    {.label = "settings.cheats.invincible.label",
     .group = "menu.header.cheats_battle",
     .binding = {.get = [] { return engine::Cheats::Get().Invincible() ? 1.0 : 0.0; },
                 .set = [](double v) { return engine::Cheats::Get().SetInvincible(v != 0.0); },
                 .defaultValue = DefaultOff},
     .options = kOnOff,
     .count = OptCount(kOnOff)},
    {.label = "settings.cheats.infinite_mp.label",
     .group = "menu.header.cheats_battle",
     .binding = {.get = [] { return engine::Cheats::Get().InfiniteMP() ? 1.0 : 0.0; },
                 .set = [](double v) { return engine::Cheats::Get().SetInfiniteMP(v != 0.0); },
                 .defaultValue = DefaultOff},
     .options = kOnOff,
     .count = OptCount(kOnOff)},
    {.label = "settings.cheats.status_immune.label",
     .group = "menu.header.cheats_battle",
     .binding = {.get = [] { return engine::Cheats::Get().StatusImmune() ? 1.0 : 0.0; },
                 .set = [](double v) { return engine::Cheats::Get().SetStatusImmune(v != 0.0); },
                 .defaultValue = DefaultOff},
     .options = kOnOff,
     .count = OptCount(kOnOff)},
    {.label = "settings.cheats.one_hit_kill.label",
     .group = "menu.header.cheats_battle",
     .binding = {.get = [] { return engine::Cheats::Get().OneHitKill() ? 1.0 : 0.0; },
                 .set = [](double v) { return engine::Cheats::Get().SetOneHitKill(v != 0.0); },
                 .defaultValue = DefaultOff},
     .options = kOnOff,
     .count = OptCount(kOnOff)},
    {.label = "settings.cheats.attack_mult.label",
     .group = "menu.header.cheats_power",
     .binding = {.get = [] { return static_cast<double>(engine::Cheats::Get().AttackMult()); },
                 .set = [](double v) { return engine::Cheats::Get().SetAttackMult(static_cast<i32>(v)); },
                 .defaultValue = DefaultMult},
     .options = kCheatMult,
     .count = OptCount(kCheatMult)},
    {.label = "settings.cheats.magic_attack_mult.label",
     .group = "menu.header.cheats_power",
     .binding = {.get = [] { return static_cast<double>(engine::Cheats::Get().MagicAttackMult()); },
                 .set = [](double v) { return engine::Cheats::Get().SetMagicAttackMult(static_cast<i32>(v)); },
                 .defaultValue = DefaultMult},
     .options = kCheatMult,
     .count = OptCount(kCheatMult)},
    {.label = "settings.cheats.defence_mult.label",
     .group = "menu.header.cheats_power",
     .binding = {.get = [] { return static_cast<double>(engine::Cheats::Get().DefenceMult()); },
                 .set = [](double v) { return engine::Cheats::Get().SetDefenceMult(static_cast<i32>(v)); },
                 .defaultValue = DefaultMult},
     .options = kCheatMult,
     .count = OptCount(kCheatMult)},
    {.label = "settings.cheats.magic_defence_mult.label",
     .group = "menu.header.cheats_power",
     .binding = {.get = [] { return static_cast<double>(engine::Cheats::Get().MagicDefenceMult()); },
                 .set = [](double v) { return engine::Cheats::Get().SetMagicDefenceMult(static_cast<i32>(v)); },
                 .defaultValue = DefaultMult},
     .options = kCheatMult,
     .count = OptCount(kCheatMult)},
    {.label = "settings.cheats.agility_mult.label",
     .group = "menu.header.cheats_power",
     .binding = {.get = [] { return static_cast<double>(engine::Cheats::Get().AgilityMult()); },
                 .set = [](double v) { return engine::Cheats::Get().SetAgilityMult(static_cast<i32>(v)); },
                 .defaultValue = DefaultMult},
     .options = kCheatMult,
     .count = OptCount(kCheatMult)},
    {.label = "settings.cheats.stat_bonus.label",
     .group = "menu.header.cheats_power",
     .binding = {.get = [] { return static_cast<double>(engine::Cheats::Get().StatBonus()); },
                 .set = [](double v) { return engine::Cheats::Get().SetStatBonus(static_cast<i32>(v)); },
                 .defaultValue = DefaultOff},
     .options = kStatBonus,
     .count = OptCount(kStatBonus)},
    {.label = "settings.cheats.exp_mult.label",
     .group = "menu.header.cheats_progress",
     .binding = {.get = [] { return static_cast<double>(engine::Cheats::Get().ExpMult()); },
                 .set = [](double v) { return engine::Cheats::Get().SetExpMult(static_cast<i32>(v)); },
                 .defaultValue = DefaultMult},
     .options = kRewardMult,
     .count = OptCount(kRewardMult)},
    {.label = "settings.cheats.sp_mult.label",
     .group = "menu.header.cheats_progress",
     .binding = {.get = [] { return static_cast<double>(engine::Cheats::Get().SpMult()); },
                 .set = [](double v) { return engine::Cheats::Get().SetSpMult(static_cast<i32>(v)); },
                 .defaultValue = DefaultMult},
     .options = kRewardMult,
     .count = OptCount(kRewardMult)},
    {.label = "settings.cheats.gold_mult.label",
     .group = "menu.header.cheats_progress",
     .binding = {.get = [] { return static_cast<double>(engine::Cheats::Get().GoldMult()); },
                 .set = [](double v) { return engine::Cheats::Get().SetGoldMult(static_cast<i32>(v)); },
                 .defaultValue = DefaultMult},
     .options = kRewardMult,
     .count = OptCount(kRewardMult)},
    {.label = "settings.cheats.medals_mult.label",
     .group = "menu.header.cheats_progress",
     .binding = {.get = [] { return static_cast<double>(engine::Cheats::Get().MedalsMult()); },
                 .set = [](double v) { return engine::Cheats::Get().SetMedalsMult(static_cast<i32>(v)); },
                 .defaultValue = DefaultMult},
     .options = kRewardMult,
     .count = OptCount(kRewardMult)},
    {.label = "settings.cheats.infinite_gold.label",
     .group = "menu.header.cheats_progress",
     .binding = {.get = [] { return engine::Cheats::Get().InfiniteGold() ? 1.0 : 0.0; },
                 .set = [](double v) { return engine::Cheats::Get().SetInfiniteGold(v != 0.0); },
                 .defaultValue = DefaultOff},
     .options = kOnOff,
     .count = OptCount(kOnOff)},
    {.label = "settings.cheats.infinite_medals.label",
     .group = "menu.header.cheats_progress",
     .binding = {.get = [] { return engine::Cheats::Get().InfiniteMedals() ? 1.0 : 0.0; },
                 .set = [](double v) { return engine::Cheats::Get().SetInfiniteMedals(v != 0.0); },
                 .defaultValue = DefaultOff},
     .options = kOnOff,
     .count = OptCount(kOnOff)},
    {.label = "settings.cheats.unlock_classes.label",
     .group = "menu.header.cheats_progress",
     .binding = {.get = [] { return engine::Cheats::Get().UnlockClasses() ? 1.0 : 0.0; },
                 .set = [](double v) { return engine::Cheats::Get().SetUnlockClasses(v != 0.0); },
                 .defaultValue = DefaultOff},
     .options = kOnOff,
     .count = OptCount(kOnOff)},
    {.label = "settings.cheats.give_all_items.label",
     .group = "menu.header.cheats_items",
     .binding = {.get = [] { return engine::Cheats::Get().GiveAllItems() ? 1.0 : 0.0; },
                 .set = [](double v) { return engine::Cheats::Get().SetGiveAllItems(v != 0.0); },
                 .defaultValue = DefaultOff},
     .options = kActionOnce,
     .count = OptCount(kActionOnce)},
    {.label = "settings.cheats.give_heal.label",
     .group = "menu.header.cheats_items",
     .binding = {.get = [] { return engine::Cheats::Get().Grant(CheatItemCategory::kHeal) ? 1.0 : 0.0; },
                 .set = [](double v) { return engine::Cheats::Get().SetGrant(CheatItemCategory::kHeal, v != 0.0); },
                 .defaultValue = DefaultOff},
     .options = kActionOnce,
     .count = OptCount(kActionOnce)},
    {.label = "settings.cheats.give_usable.label",
     .group = "menu.header.cheats_items",
     .binding = {.get = [] { return engine::Cheats::Get().Grant(CheatItemCategory::kUsable) ? 1.0 : 0.0; },
                 .set = [](double v) { return engine::Cheats::Get().SetGrant(CheatItemCategory::kUsable, v != 0.0); },
                 .defaultValue = DefaultOff},
     .options = kActionOnce,
     .count = OptCount(kActionOnce)},
    {.label = "settings.cheats.give_spellbook.label",
     .group = "menu.header.cheats_items",
     .binding = {.get = [] { return engine::Cheats::Get().Grant(CheatItemCategory::kSpellbook) ? 1.0 : 0.0; },
                 .set = [](double v) { return engine::Cheats::Get().SetGrant(CheatItemCategory::kSpellbook, v != 0.0); },
                 .defaultValue = DefaultOff},
     .options = kActionOnce,
     .count = OptCount(kActionOnce)},
    {.label = "settings.cheats.give_arm.label",
     .group = "menu.header.cheats_items",
     .binding = {.get = [] { return engine::Cheats::Get().Grant(CheatItemCategory::kArm) ? 1.0 : 0.0; },
                 .set = [](double v) { return engine::Cheats::Get().SetGrant(CheatItemCategory::kArm, v != 0.0); },
                 .defaultValue = DefaultOff},
     .options = kActionOnce,
     .count = OptCount(kActionOnce)},
    {.label = "settings.cheats.give_finger.label",
     .group = "menu.header.cheats_items",
     .binding = {.get = [] { return engine::Cheats::Get().Grant(CheatItemCategory::kFinger) ? 1.0 : 0.0; },
                 .set = [](double v) { return engine::Cheats::Get().SetGrant(CheatItemCategory::kFinger, v != 0.0); },
                 .defaultValue = DefaultOff},
     .options = kActionOnce,
     .count = OptCount(kActionOnce)},
    {.label = "settings.cheats.give_ear.label",
     .group = "menu.header.cheats_items",
     .binding = {.get = [] { return engine::Cheats::Get().Grant(CheatItemCategory::kEar) ? 1.0 : 0.0; },
                 .set = [](double v) { return engine::Cheats::Get().SetGrant(CheatItemCategory::kEar, v != 0.0); },
                 .defaultValue = DefaultOff},
     .options = kActionOnce,
     .count = OptCount(kActionOnce)},
    {.label = "settings.cheats.give_neck.label",
     .group = "menu.header.cheats_items",
     .binding = {.get = [] { return engine::Cheats::Get().Grant(CheatItemCategory::kNeck) ? 1.0 : 0.0; },
                 .set = [](double v) { return engine::Cheats::Get().SetGrant(CheatItemCategory::kNeck, v != 0.0); },
                 .defaultValue = DefaultOff},
     .options = kActionOnce,
     .count = OptCount(kActionOnce)},
    {.label = "settings.cheats.give_chest.label",
     .group = "menu.header.cheats_items",
     .binding = {.get = [] { return engine::Cheats::Get().Grant(CheatItemCategory::kChest) ? 1.0 : 0.0; },
                 .set = [](double v) { return engine::Cheats::Get().SetGrant(CheatItemCategory::kChest, v != 0.0); },
                 .defaultValue = DefaultOff},
     .options = kActionOnce,
     .count = OptCount(kActionOnce)},
    {.label = "settings.cheats.give_valuable.label",
     .group = "menu.header.cheats_items",
     .binding = {.get = [] { return engine::Cheats::Get().Grant(CheatItemCategory::kValuable) ? 1.0 : 0.0; },
                 .set = [](double v) { return engine::Cheats::Get().SetGrant(CheatItemCategory::kValuable, v != 0.0); },
                 .defaultValue = DefaultOff},
     .options = kActionOnce,
     .count = OptCount(kActionOnce)},
    {.label = "settings.cheats.infinite_items.label",
     .group = "menu.header.cheats_items",
     .binding = {.get = [] { return engine::Cheats::Get().InfiniteItems() ? 1.0 : 0.0; },
                 .set = [](double v) { return engine::Cheats::Get().SetInfiniteItems(v != 0.0); },
                 .defaultValue = DefaultOff},
     .options = kOnOff,
     .count = OptCount(kOnOff)},
    {.label = "settings.cheats.unlock_achievements.label",
     .group = "menu.header.cheats_encyclopedia",
     .binding = {.get = [] { return engine::Cheats::Get().UnlockAchievements() ? 1.0 : 0.0; },
                 .set = [](double v) { return engine::Cheats::Get().SetUnlockAchievements(v != 0.0); },
                 .defaultValue = DefaultOff},
     .options = kActionOnce,
     .count = OptCount(kActionOnce)},
    {.label = "settings.cheats.reset_achievements.label",
     .group = "menu.header.cheats_encyclopedia",
     .binding = {.get = [] { return engine::Cheats::Get().ResetAchievements() ? 1.0 : 0.0; },
                 .set = [](double v) { return engine::Cheats::Get().SetResetAchievements(v != 0.0); },
                 .defaultValue = DefaultOff},
     .options = kActionOnce,
     .count = OptCount(kActionOnce)},
    {.label = "settings.cheats.reset_all.label",
     .group = "menu.header.cheats_general",
     .desc = "settings.cheats.reset_all.desc",
     .ui = RowUi::Action,
     .action = SettingAction::ResetCheats},
};

// Order matches SettingsPage, which is also sidebar order.
constexpr SettingsPageTable kPages[kSettingsPageCount] = {
    {"settings.page.game", kGameSettings,
     static_cast<int>(std::size(kGameSettings))},
    {"settings.page.ui", kUISettings, static_cast<int>(std::size(kUISettings))},
    {"settings.page.video", kVideoSettings,
     static_cast<int>(std::size(kVideoSettings))},
    {"settings.page.audio", kAudioSettings,
     static_cast<int>(std::size(kAudioSettings))},
    {"settings.page.controls", kControlsSettings,
     static_cast<int>(std::size(kControlsSettings))},
    {"settings.page.cheats", kCheatSettings,
     static_cast<int>(std::size(kCheatSettings))},
    // Extras opens a side list of screens and holds no rows.
    {"settings.page.extras", nullptr, 0},
};

} // namespace

const SettingsPageTable &SettingsRowTable(SettingsPage page) {
  return kPages[static_cast<int>(page)];
}

} // namespace bd::engine
