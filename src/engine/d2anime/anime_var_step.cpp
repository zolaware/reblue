/**
 * @file    engine/d2anime/anime_var_step.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "engine/d2anime/anime_var_step.h"

#include <algorithm>
#include <cstddef>

#include <rex/ppc/hook.h>
#include <rex/ppc/midasm.h>
#include <rex/types.h>

#include "core/mem.h"
#include "engine/d2anime/anime_data.h"
#include "engine/d2anime/anime_var.h"
#include "engine/graphics/frame_clock.h"
#include "engine/graphics/tick_step.h"

// Each copies a variable's floats into the elements bound to it. The first
// takes the variable, its list of bound elements and the value.
REX_IMPORT(__imp__AnimeVar_ApplyFloatKeyframes, ApplyFloat_VarStep,
           void(u32, u32, f64));
REX_IMPORT(__imp__AnimeVar_nearby_D008, ApplyElement_VarStep, void(u32));
REX_IMPORT(__imp__AnimeVar_ApplyColorKeyframes, ApplyColor_VarStep, void(u32));

namespace bd::engine {

namespace {

struct VarStep {
  u32 anime = 0;
  u32 var = 0;
  u32 component = 0;
  TickStep<1> step;
};

// The steps of one tick. They go with it, so no address outlives its tick.
std::vector<VarStep> g_steps;
u64 g_stepsTick = ~0ull;

be_f32 *ValueOf(u32 address, u32 component) {
  auto *var = mem::try_at<AnimeVar_t>(address);
  if (!var)
    return nullptr;
  return var->Is(AnimeVarType::Float) ? &var->value : &var->element[component];
}

void Store(u32 address, u32 component, f32 value) {
  *ValueOf(address, component) = value;
  const auto *var = mem::at<const AnimeVar_t>(address);
  if (var->Is(AnimeVarType::Float))
    ApplyFloat_VarStep(address, address + offsetof(AnimeVar_t, element), value);
  else if (var->Is(AnimeVarType::Element))
    ApplyElement_VarStep(address);
  else if (var->Is(AnimeVarType::Color))
    ApplyColor_VarStep(address);
}

} // namespace

void RecordVarStep(u32 anime, u32 var, u32 component, f32 before, f32 after) {
  if (!anime || !var)
    return;
  if (g_stepsTick != TickCount()) {
    g_steps.clear();
    g_stepsTick = TickCount();
  }
  auto it = std::ranges::find_if(g_steps, [&](const VarStep &s) {
    return s.anime == anime && s.var == var && s.component == component;
  });
  if (it == g_steps.end())
    it = g_steps.insert(it, {anime, var, component, {}});
  it->step.Record({before}, {after});
}

VarStepScope::VarStepScope(u32 anime) {
  if (!anime || !InterpolationActive())
    return;
  for (const VarStep &s : g_steps) {
    const be_f32 *value =
        s.anime == anime ? ValueOf(s.var, s.component) : nullptr;
    if (!value)
      continue;
    const f32 held = *value;
    const auto lent = s.step.Blend({held});
    if (!lent)
      continue;
    loans_.push_back({s.var, s.component, held, lent->front()});
    Store(s.var, s.component, lent->front());
  }
}

VarStepScope::~VarStepScope() {
  for (const Loan &loan : loans_) {
    const be_f32 *value = ValueOf(loan.var, loan.component);
    if (value && f32(*value) == loan.lent)
      Store(loan.var, loan.component, loan.held);
  }
}

} // namespace bd::engine

// The bar of the button-mashing scenes, before its new length is set. It drains
// by less than 5 a tick, so a larger fall is a cut and shows at once.
// ActEv03 sets the same length again on every frame, which changes nothing.
REX_MIDASM_HOOK(bdActEvMeterHook, (u32 anime, f64 length)) {
  constexpr f64 kMaxDrop = 5.0;
  if (!bd::engine::InterpolationActive())
    return;
  const u32 address = bd::engine::AnimeData(anime).FindVar("MeterLength");
  const auto *var = bd::mem::at<const bd::engine::AnimeVar_t>(address);
  if (!var || !var->Is(bd::engine::AnimeVarType::Float))
    return;
  const f32 before = var->value;
  if (before - length <= kMaxDrop)
    bd::engine::RecordVarStep(anime, address, 0, before,
                              static_cast<f32>(length));
}
REX_MIDASM_AT(bdActEvMeterHook, kbdActEvMeterHook_1, before, r3, f1);
REX_MIDASM_AT(bdActEvMeterHook, kbdActEvMeterHook_2, before, r3, f1);
REX_MIDASM_AT(bdActEvMeterHook, kbdActEvMeterHook_3, before, r3, f1);
REX_MIDASM_AT(bdActEvMeterHook, kbdActEvMeterHook_4, before, r3, f1);
REX_MIDASM_AT(bdActEvMeterHook, kbdActEvMeterHook_5, before, r3, f1);
