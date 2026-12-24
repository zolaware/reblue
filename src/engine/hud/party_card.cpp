/**
 * @file    engine/hud/party_card.cpp
 * @brief   Blends the HP and MP cards and their ailment icons between ticks.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include <array>
#include <cmath>
#include <cstddef>

#include <rex/ppc/context.h>
#include <rex/ppc/hook.h>
#include <rex/ppc/midasm.h>
#include <rex/types.h>

#include "core/mem.h"
#include "engine/d2anime/anime_var.h"
#include "engine/d2anime/anime_var_step.h"
#include "engine/graphics/frame_clock.h"
#include "engine/graphics/tick_step.h"
#include "engine/hud/design_canvas.h"
#include "gpu/output.h"

namespace bd::engine {

namespace {

// PartyPanelRow_t::flashState once a hit, a heal or a hop is over.
constexpr u32 kFlashIdle = 3;

// One card of a PartyPanel and the layout variables it drives.
struct PartyPanelRow_t {
  /* 0x000 */ be_u32 posVar;
  /* 0x004 */ u8 _pad004[0x3C - 0x04];
  /* 0x03C */ be_u32 hpBarVar;
  /* 0x040 */ u8 _pad040[0x68 - 0x40];
  /* 0x068 */ be_u32 mpBarVar;
  /* 0x06C */ u8 _pad06C[0x94 - 0x6C];
  /* 0x094 */ be_u32 spBarVar;
  /* 0x098 */ u8 _pad098[0xA8 - 0x98];
  /* 0x0A8 */ be_u32 spColorVar;
  /* 0x0AC */ be_u32 spAlphaVar;
  /* 0x0B0 */ u8 _pad0B0[0xBC - 0xB0];
  /* 0x0BC */ be_i32 spPulseTicks;
  /* 0x0C0 */ be_u32 winColorVar;
  /* 0x0C4 */ u8 _pad0C4[0x140 - 0xC4];
  /* 0x140 */ be_u32 varBag;
  /* 0x144 */ u8 _pad144[0x150 - 0x144];
  /* 0x150 */ be_i32 flashTicks;
  /* 0x154 */ be_u32 flashState;
  /* 0x158 */ be_u32 easing; // zero sets the values at once
  /* 0x15C */ u8 _pad15C[0x160 - 0x15C];
};
static_assert(offsetof(PartyPanelRow_t, hpBarVar) == 0x03C);
static_assert(offsetof(PartyPanelRow_t, mpBarVar) == 0x068);
static_assert(offsetof(PartyPanelRow_t, spBarVar) == 0x094);
static_assert(offsetof(PartyPanelRow_t, spColorVar) == 0x0A8);
static_assert(offsetof(PartyPanelRow_t, spPulseTicks) == 0x0BC);
static_assert(offsetof(PartyPanelRow_t, varBag) == 0x140);
static_assert(offsetof(PartyPanelRow_t, flashTicks) == 0x150);
REX_STATIC_ASSERT_SIZE(PartyPanelRow_t, 0x160);

struct StatusIconTex_t {
  /* 0x00 */ u8 _pad00[0x20];
  /* 0x20 */ be_u32 ticks; // also picks the icon, so it stays whole
};
static_assert(offsetof(StatusIconTex_t, ticks) == 0x20);

// One icon's turn, and one full bob.
constexpr u32 kIconTicks = 50;

u32 IconPhase(u32 icons) {
  const auto *self = mem::at<const StatusIconTex_t>(icons);
  return self ? self->ticks % kIconTicks : 0;
}

// The engine's own blink and bob curves.
f32 IconAlphaAt(u32 phase) {
  if (phase < 10)
    return phase * 25.0f;
  return phase < 40 ? 255.0f : (kIconTicks - phase) * 25.0f;
}

f64 IconBobAt(f64 phase) { return std::sin(phase * 0.04 * 3.14159265) * 5.0; }

enum class CardPart { Position, Bar, Gauge, Flash, Pulse };

struct CardValue {
  CardPart part;
  u32 var;
  u32 component;
};

using CardValues = std::array<CardValue, 12>;

CardValues ValuesOf(const PartyPanelRow_t &row) {
  const u32 flash = row.winColorVar;
  const u32 pulse = row.spColorVar;
  return {{{CardPart::Position, row.posVar, 1},
           {CardPart::Bar, row.hpBarVar, 0},
           {CardPart::Bar, row.mpBarVar, 0},
           {CardPart::Gauge, row.spBarVar, 0},
           {CardPart::Flash, flash, 0},
           {CardPart::Flash, flash, 1},
           {CardPart::Flash, flash, 2},
           {CardPart::Flash, flash, 3},
           {CardPart::Pulse, pulse, 0},
           {CardPart::Pulse, pulse, 1},
           {CardPart::Pulse, pulse, 2},
           {CardPart::Pulse, pulse, 3}}};
}

f32 ReadVar(u32 address, u32 component = 0) {
  const auto *var = mem::at<const AnimeVar_t>(address);
  if (!var)
    return 0.0f;
  return var->Is(AnimeVarType::Float) ? var->value : var->element[component];
}

// The card's y by its pos variable, for the icons that read it themselves.
TickSteps<1> g_cardY;

// One card on either side of its step.
class CardStep {
public:
  explicit CardStep(const PartyPanelRow_t &row)
      : row_(row), values_(ValuesOf(row)), flashState_(row.flashState),
        flashTicks_(row.flashTicks), pulseTicks_(row.spPulseTicks),
        gaugeShown_(ReadVar(row.spAlphaVar) > 0.0f) {
    for (size_t i = 0; i < values_.size(); ++i)
      before_[i] = ReadVar(values_[i].var, values_[i].component);
  }

  void Record() const {
    for (size_t i = 0; i < values_.size(); ++i) {
      const CardValue &value = values_[i];
      const f32 before = before_[i];
      const f32 after = ReadVar(value.var, value.component);
      if (before == after || !Glides(value.part))
        continue;
      RecordVarStep(row_.varBag, value.var, value.component, before, after);
      if (value.part == CardPart::Position)
        g_cardY.At(value.var).Record({before}, {after});
    }
  }

private:
  // Whatever does not glide jumps in the original too.
  bool Glides(CardPart part) const {
    const bool idle = flashState_ == kFlashIdle;
    const bool gauge = gaugeShown_ && ReadVar(row_.spAlphaVar) > 0.0f;
    switch (part) {
    case CardPart::Position:
      // A hit drops a raised card at once.
      return idle || flashTicks_ > 0;
    case CardPart::Flash:
      // The red flash starts at full strength, and an idle card only shows the
      // target highlight.
      return !idle && flashTicks_ > 0;
    case CardPart::Gauge:
      return gauge;
    case CardPart::Pulse:
      return gauge && pulseTicks_ > 0 && row_.spPulseTicks != pulseTicks_;
    case CardPart::Bar:
      break;
    }
    return true;
  }

  const PartyPanelRow_t &row_;
  CardValues values_;
  std::array<f32, std::tuple_size_v<CardValues>> before_{};
  u32 flashState_;
  i32 flashTicks_;
  i32 pulseTicks_;
  bool gaugeShown_;
};

} // namespace

} // namespace bd::engine

REX_DETOUR(PartyPanel_StepRow, void, (u32 address)) {
  const auto *row =
      bd::engine::InterpolationActive()
          ? bd::mem::at<const bd::engine::PartyPanelRow_t>(address)
          : nullptr;
  if (!row || !row->easing) {
    original(address);
    return;
  }
  const bd::engine::CardStep step(*row);
  original(address);
  step.Record();
}

// Drawn ahead of the card, from the same variable.
REX_DETOUR(StatusIconTex__DrawIcon, void, (u32 icons, u32 icon, u32 pos)) {
  auto *at = bd::mem::at<bd::engine::AnimeVarPos_t>(pos);
  const auto *step = bd::engine::g_cardY.Find(
      pos - offsetof(bd::engine::AnimeVar_t, value));
  if (!at || !step) {
    original(icons, icon, pos);
    return;
  }
  const bd::engine::DrawLoan<1> loan({&at->y}, *step);
  original(icons, icon, pos);
}

// Phase 0 already shows the next icon, so its alpha stays at zero.
REX_MIDASM_HOOK(bdStatusAilmentIconBlinkHook,
                (PPCRegister &alpha, u32 icons)) {
  const u32 phase = bd::engine::IconPhase(icons);
  if (!phase || !bd::engine::InterpolationActive())
    return;
  alpha.u64 = static_cast<u32>(std::lerp(bd::engine::IconAlphaAt(phase - 1),
                                         bd::engine::IconAlphaAt(phase),
                                         bd::engine::Alpha()));
}
REX_MIDASM_AT(bdStatusAilmentIconBlinkHook, kbdStatusAilmentIconBlinkHook,
              before, r9, r29);

// The engine cuts the bob to whole pixels of the design canvas, which keeps the
// icon sharp. The blended bob keeps to those of the output.
REX_MIDASM_HOOK(bdStatusAilmentIconBobHook, (PPCRegister &bob, u32 icons)) {
  if (!bd::engine::InterpolationActive())
    return;
  f32 scaleX = 1.0f;
  f32 scaleY = 1.0f;
  bd::gpu::Output::HostScale(scaleX, scaleY);
  scaleY *= bd::engine::DesignCanvas::ScaleY();
  const f64 phase = bd::engine::IconPhase(icons) - 1.0 + bd::engine::Alpha();
  bob.f64 = std::round(bd::engine::IconBobAt(phase) * scaleY) / scaleY;
}
REX_MIDASM_AT(bdStatusAilmentIconBobHook, kbdStatusAilmentIconBobHook, before,
              f0, r29);
