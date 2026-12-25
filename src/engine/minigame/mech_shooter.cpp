/**
 * @file    engine/minigame/mech_shooter.cpp
 * @brief   Blends the gauges and markers of the mech shooter between ticks.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include <cstddef>

#include <rex/ppc/context.h>
#include <rex/ppc/hook.h>
#include <rex/ppc/midasm.h>
#include <rex/types.h>

#include "core/mem.h"
#include "engine/d2anime/anime_data.h"
#include "engine/d2anime/anime_var.h"
#include "engine/d2anime/anime_var_step.h"
#include "engine/d2anime/d2anime_task.h"
#include "engine/graphics/camera_view.h"
#include "engine/graphics/frame_clock.h"
#include "engine/graphics/tick_step.h"
#include "engine/task.h"

namespace bd::engine {

namespace {

// mgMS::GuageElement<float>. Its step moves current towards target.
struct Gauge_t {
  /* 0x00 */ be_f32 target;
  /* 0x04 */ be_f32 current;
  /* 0x08 */ be_f32 max;
  /* 0x0C */ u8 _pad0C[0x1C];

  f32 Fill() const { return f32(current) / f32(max); }
};
static_assert(offsetof(Gauge_t, current) == 0x04);
static_assert(offsetof(Gauge_t, max) == 0x08);
REX_STATIC_ASSERT_SIZE(Gauge_t, 0x28);

struct GaugeLayout_t {
  /* 0x00 */ u8 _pad00[0x14];
  /* 0x14 */ be_f32 hpWidth;
  /* 0x18 */ be_f32 enemyWidth;
  /* 0x1C */ be_f32 heatWidth;
};
static_assert(offsetof(GaugeLayout_t, hpWidth) == 0x14);
static_assert(offsetof(GaugeLayout_t, enemyWidth) == 0x18);
static_assert(offsetof(GaugeLayout_t, heatWidth) == 0x1C);

struct GaugeRender_t {
  /* 0x000 */ Task_t base;
  /* 0x068 */ u8 _pad068[0x10];
  /* 0x078 */ u8 active; // zero skips the whole Update
  /* 0x079 */ u8 _pad079[0x03];
  /* 0x07C */ Gauge_t hp;
  /* 0x0A4 */ be_u32 enemy; // Gauge_t, zero without an enemy bar
  /* 0x0A8 */ Gauge_t heat;
  /* 0x0D0 */ u8 _pad0D0[0x50];
  /* 0x120 */ be_u32 hud; // D2AnimeTask
  /* 0x124 */ u8 _pad124[0x04];
  /* 0x128 */ be_u32 layout; // GaugeLayout_t
};
static_assert(offsetof(GaugeRender_t, active) == 0x078);
static_assert(offsetof(GaugeRender_t, hp) == 0x07C);
static_assert(offsetof(GaugeRender_t, enemy) == 0x0A4);
static_assert(offsetof(GaugeRender_t, heat) == 0x0A8);
static_assert(offsetof(GaugeRender_t, hud) == 0x120);
static_assert(offsetof(GaugeRender_t, layout) == 0x128);

TickSteps<2> g_crosshairs;

// Notes the step of one float variable, from `before` to its value now.
void RecordFloat(const AnimeData &hud, const char *name, f32 before) {
  const u32 address = hud.FindVar(name);
  const auto *var = mem::at<const AnimeVar_t>(address);
  if (var && var->Is(AnimeVarType::Float))
    RecordVarStep(hud.Address(), address, 0, before, var->value);
}

} // namespace

} // namespace bd::engine

REX_DETOUR(mgMS__GuageRender__Update, void, (u32 task)) {
  using namespace bd::engine;
  const auto *render = InterpolationActive()
                           ? bd::mem::at<const GaugeRender_t>(task)
                           : nullptr;
  const auto *layout =
      render ? bd::mem::at<const GaugeLayout_t>(render->layout) : nullptr;
  if (!layout || !render->active) {
    original(task);
    return;
  }
  const AnimeData hud = D2AnimeTask(render->hud).AnimeData();
  const auto *enemy = bd::mem::at<const Gauge_t>(render->enemy);
  const f32 hpFill = render->hp.Fill();
  const f32 heatFill = render->heat.Fill();
  const f32 enemyFill = enemy ? enemy->Fill() : 0.0f;

  // A hit shakes the whole panel.
  const u32 panelVar = hud.FindVar("MchPos");
  const auto *panel = bd::mem::at<const AnimeVar_t>(panelVar);
  const f32 panelX = panel ? f32(panel->element[0]) : 0.0f;
  const f32 panelY = panel ? f32(panel->element[1]) : 0.0f;

  original(task);

  // A bar moves from the gauge's value before its step, not from the width it
  // last had. A value the game set directly then shows at once.
  RecordFloat(hud, "HpMeter", hpFill * layout->hpWidth);
  RecordFloat(hud, "HeatMeter", heatFill * layout->heatWidth);
  if (enemy)
    RecordFloat(hud, "EnmHpMeter", enemyFill * layout->enemyWidth);
  if (panel && panel->Is(AnimeVarType::Element)) {
    RecordVarStep(hud.Address(), panelVar, 0, panelX, panel->element[0]);
    RecordVarStep(hud.Address(), panelVar, 1, panelY, panel->element[1]);
  }
}

// f12 and f13 hold the crosshair's screen position on its way to the sprite.
// The lock-on search has already taken the tick's own position.
REX_MIDASM_HOOK(bdMechatCrosshairHook,
                (PPCRegister & x, PPCRegister & y, u32 target)) {
  if (!bd::engine::InterpolationActive())
    return;
  auto &step = bd::engine::g_crosshairs.At(target);
  step.Sample({static_cast<f32>(x.f64), static_cast<f32>(y.f64)});
  if (bd::engine::CameraView::MainCut())
    step.Snap();
  const auto shown = step.Now();
  x.f64 = shown[0];
  y.f64 = shown[1];
}
REX_MIDASM_AT(bdMechatCrosshairHook, kbdMechatCrosshairHook, before, f12, f13,
              r31);
