/**
 * @file    core/settings.h
 * @license BSD 3-Clause, see LICENSE
 */
#pragma once

#include <string>

#include <rex/types.h>

namespace bd {

enum class UpdateChannel : i32 { Stable, Nightly };

const char *ToString(UpdateChannel channel);

UpdateChannel GetUpdateChannel();

std::string GetUpdateURL();

// The ratio BD's render target is fit to inside the window. Every mode but
// Original reprojects the scene to hold the vertical view while the 2D layer
// stays centered on its design canvas. Auto takes the window's own ratio, and
// Stretch fills it without reprojecting, so the picture distorts.
enum class AspectMode : i32 {
  Original = 0, // 16:9
  Standard = 1, // 4:3
  Wide = 2,     // 16:10
  Ultrawide = 3,
  SuperUltrawide = 4,
  Auto = 5,
  Stretch = 6,
};

enum class BloomQuality : i32 {
  Low = 0,
  Medium = 1,
  High = 2,
};

enum class ReflectionQuality : i32 {
  Low = 0,
  Medium = 1,
  High = 2,
};

// The near sun shadow map: off, or 2, 4 or 8 times sharper than Shadow
// Quality 1x around the player.
enum class EnhancedShadows : i32 {
  Off = 0,
  Low = 1,
  Medium = 2,
  High = 3,
};

enum class QualityPreset : u32 {
  Low = 0,
  Medium = 1,
  High = 2,
  Ultra = 3,
  Custom = 4,
};
inline constexpr u32 kQualityPresetCount = 4; // Custom is a state, not a target

// Catalog keys, so the menu and the installer label a preset from one place.
constexpr const char *ToString(QualityPreset preset) {
  switch (preset) {
  case QualityPreset::Low:
    return "opt.preset.low";
  case QualityPreset::Medium:
    return "opt.preset.medium";
  case QualityPreset::High:
    return "opt.preset.high";
  case QualityPreset::Ultra:
    return "opt.preset.ultra";
  case QualityPreset::Custom:
    return "opt.preset.custom";
  }
  return "";
}

constexpr const char *ToString(BloomQuality quality) {
  return ToString(static_cast<QualityPreset>(quality));
}

constexpr const char *ToString(ReflectionQuality quality) {
  return ToString(static_cast<QualityPreset>(quality));
}

constexpr const char *ToString(EnhancedShadows level) {
  return level == EnhancedShadows::Off
             ? "opt.off"
             : ToString(static_cast<QualityPreset>(static_cast<i32>(level) - 1));
}

// How many times sharper than Shadow Quality 1x the near map is.
constexpr i32 EnhancedShadowsSharpness(EnhancedShadows level) {
  return level == EnhancedShadows::Off ? 1 : 1 << static_cast<i32>(level);
}

// The near map has the Shadow Quality step's resolution, so the sharper it is
// the less it covers. Below half the 1x shadow area it is a patch under the
// player's feet, so a step allows the levels that keep at least that:
// 1024 Low, 2048 Medium, 4096 and up High.
constexpr EnhancedShadows MaxEnhancedShadows(i32 shadowDimension) {
  constexpr i32 kTexelsPerHalfReach = 512;
  EnhancedShadows best = EnhancedShadows::Off;
  for (i32 level = 1; level <= static_cast<i32>(EnhancedShadows::High);
       ++level) {
    const auto l = static_cast<EnhancedShadows>(level);
    if (EnhancedShadowsSharpness(l) * kTexelsPerHalfReach <= shadowDimension)
      best = l;
  }
  return best;
}

// The level in effect: the chosen one, lowered to what the step allows. The
// choice itself is kept, so raising Shadow Quality brings it back.
constexpr EnhancedShadows EffectiveEnhancedShadows(EnhancedShadows chosen,
                                                   i32 shadowDimension) {
  const EnhancedShadows max = MaxEnhancedShadows(shadowDimension);
  return static_cast<i32>(chosen) < static_cast<i32>(max) ? chosen : max;
}

inline constexpr f64 kMaxShadowDistance = 6.0;

// The eight settings a preset spans, in cost order from Low. The AA path is
// the expensive one, so Low and Medium stay on multisampling and High and
// Ultra step onto supersampling on top of it. The 8192 shadow map costs real
// VRAM and fill, so it is Ultra only. Anisotropic filtering is near-free on
// modern GPUs and the menus offer it as a plain on/off, so every preset takes
// the full level.
struct PresetBundle {
  i32 superSampling;
  i32 msaa;
  i32 anisotropy;
  f64 shadowDistance;
  i32 shadowDimension;
  BloomQuality bloomQuality;
  ReflectionQuality reflectionQuality;
  EnhancedShadows enhancedShadows;
};

inline constexpr PresetBundle kPresets[kQualityPresetCount] = {
    /* Low    */ {1, 0, 16, 1.0, 1024, BloomQuality::Low,
                  ReflectionQuality::Low, EnhancedShadows::Low},
    /* Medium */ {1, 4, 16, 3.0, 4096, BloomQuality::Medium,
                  ReflectionQuality::Medium, EnhancedShadows::High},
    /* High   */ {2, 4, 16, 3.0, 4096, BloomQuality::High,
                  ReflectionQuality::High, EnhancedShadows::High},
    /* Ultra  */ {2, 8, 16, 4.0, 8192, BloomQuality::High,
                  ReflectionQuality::High, EnhancedShadows::High},
};
// Every preset takes the highest level its Shadow Quality allows.
static_assert([] {
  for (const PresetBundle &p : kPresets)
    if (p.enhancedShadows != MaxEnhancedShadows(p.shadowDimension))
      return false;
  return true;
}());

// Every default in core/cvar_table.h that a preset spans comes from this
// bundle, so the settings a fresh install boots on are a named tier rather than
// a set of values that happens to sit near one. The installer reads the same row
// the menu does, so the wizard opens on Medium instead of Custom.
inline constexpr QualityPreset kDefaultPreset = QualityPreset::Medium;
inline constexpr PresetBundle kDefaultSettings =
    kPresets[static_cast<u32>(kDefaultPreset)];

enum class HudMode : i32 {
  Always = 0,
  AutoHide = 1,
  Hidden = 2,
};

inline constexpr i32 kMouseCursorOpacityMin = 20;
inline constexpr i32 kMouseCursorOpacityMax = 100;

inline constexpr f64 kCameraSpeedMin = 0.5;
inline constexpr f64 kCameraSpeedMax = 5.0;

inline constexpr f64 kHudFadeDelayMin = 1.0;
inline constexpr f64 kHudFadeDelayMax = 30.0;

} // namespace bd
