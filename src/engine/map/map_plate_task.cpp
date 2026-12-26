/**
 * @file    engine/map/map_plate_task.cpp
 * @brief   The plate that names an area as the player enters it.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#include <cmath>
#include <cstddef>

#include <rex/ppc/hook.h>
#include <rex/types.h>

#include "core/mem.h"
#include "engine/graphics/frame_clock.h"
#include "engine/task.h"

namespace bd::engine {

namespace {

constexpr u32 kPlateStyleWorld = 1;
constexpr u32 kPlateStateFadeOut = 3;
constexpr u32 kPlateStateFadedOut = 4;

struct MapPlateTask_t {
  /* 0x000 */ Task_t base;
  /* 0x068 */ u8 unk_0x068[0x10];
  /* 0x078 */ be_u32 style;
  /* 0x07C */ u8 unk_0x07C[0x3C];
  /* 0x0B8 */ be_f32 nameAlpha;
  /* 0x0BC */ u8 unk_0x0BC[0x10];
  /* 0x0CC */ be_f32 subNameWidth;
  /* 0x0D0 */ u8 unk_0x0D0[0x04];
  /* 0x0D4 */ be_f32 subNameAlpha;
  /* 0x0D8 */ u8 unk_0x0D8[0x10];
  /* 0x0E8 */ be_f32 lineWidth;
  /* 0x0EC */ u8 unk_0x0EC[0x04];
  /* 0x0F0 */ be_f32 lineAlpha;
  /* 0x0F4 */ be_u32 state;
  /* 0x0F8 */ u8 unk_0x0F8[0x28];
};
static_assert(offsetof(MapPlateTask_t, style) == 0x078);
static_assert(offsetof(MapPlateTask_t, nameAlpha) == 0x0B8);
static_assert(offsetof(MapPlateTask_t, subNameWidth) == 0x0CC);
static_assert(offsetof(MapPlateTask_t, subNameAlpha) == 0x0D4);
static_assert(offsetof(MapPlateTask_t, lineWidth) == 0x0E8);
static_assert(offsetof(MapPlateTask_t, lineAlpha) == 0x0F0);
static_assert(offsetof(MapPlateTask_t, state) == 0x0F4);
REX_STATIC_ASSERT_SIZE(MapPlateTask_t, 0x120);

// What Update leaves for Draw.
struct PlateLook {
  f32 nameAlpha = 0.0f;
  f32 subNameWidth = 0.0f;
  f32 subNameAlpha = 0.0f;
  f32 lineWidth = 0.0f;
  f32 lineAlpha = 0.0f;
  u32 state = 0;

  static PlateLook Of(const MapPlateTask_t &plate) {
    return {.nameAlpha = plate.nameAlpha,
            .subNameWidth = plate.subNameWidth,
            .subNameAlpha = plate.subNameAlpha,
            .lineWidth = plate.lineWidth,
            .lineAlpha = plate.lineAlpha,
            .state = plate.state};
  }

  void Store(MapPlateTask_t &plate) const {
    plate.nameAlpha = nameAlpha;
    plate.subNameWidth = subNameWidth;
    plate.subNameAlpha = subNameAlpha;
    plate.lineWidth = lineWidth;
    plate.lineAlpha = lineAlpha;
    plate.state = state;
  }

  bool operator==(const PlateLook &) const = default;
};

// The last Update. The engine keeps one plate and drops it for the next.
struct PlateStep {
  u32 plate = 0;
  u64 tick = ~0ull;
  PlateLook from;
  PlateLook to;
};
PlateStep g_plateStep;

PlateLook LerpLook(const PlateLook &from, const PlateLook &to, u32 style,
                   f32 alpha) {
  PlateLook look = to;
  look.nameAlpha = std::lerp(from.nameAlpha, to.nameAlpha, alpha);
  look.subNameAlpha = std::lerp(from.subNameAlpha, to.subNameAlpha, alpha);
  look.lineAlpha = std::lerp(from.lineAlpha, to.lineAlpha, alpha);
  // The plate on the world map takes its full width at once.
  if (style != kPlateStyleWorld) {
    look.subNameWidth = std::lerp(from.subNameWidth, to.subNameWidth, alpha);
    look.lineWidth = std::lerp(from.lineWidth, to.lineWidth, alpha);
  }
  // Off the world map, Draw skips a faded out plate, which would cut the fade a
  // tick short.
  if (from.state == kPlateStateFadeOut && to.state == kPlateStateFadedOut)
    look.state = from.state;
  return look;
}

} // namespace

} // namespace bd::engine

REX_DETOUR(MapPlateTask__Update, void, (u32 task)) {
  const auto *plate = bd::mem::at<bd::engine::MapPlateTask_t>(task);
  if (!plate) {
    original(task);
    return;
  }
  const bd::engine::PlateLook from = bd::engine::PlateLook::Of(*plate);
  original(task);
  bd::engine::g_plateStep = {.plate = task,
                             .tick = bd::engine::TickCount(),
                             .from = from,
                             .to = bd::engine::PlateLook::Of(*plate)};
}

// Draw only reads these. Update alone counts the ticks and changes the state.
REX_DETOUR(MapPlateTask__Draw, void, (u32 task)) {
  auto *plate = bd::engine::InterpolationActive()
                    ? bd::mem::at<bd::engine::MapPlateTask_t>(task)
                    : nullptr;
  const bd::engine::PlateStep &step = bd::engine::g_plateStep;
  // A plate changed or replaced since its Update is drawn as it is.
  if (!plate || step.plate != task || step.tick != bd::engine::TickCount() ||
      step.to != bd::engine::PlateLook::Of(*plate)) {
    original(task);
    return;
  }
  bd::engine::LerpLook(step.from, step.to, plate->style, bd::engine::Alpha())
      .Store(*plate);
  original(task);
  step.to.Store(*plate);
}
