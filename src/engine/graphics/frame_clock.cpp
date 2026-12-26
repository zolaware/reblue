/**
 * @file    engine/graphics/frame_clock.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "engine/graphics/frame_clock.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>

#include <rex/gpu/graphics_system.h>
#include <rex/module.h>
#include <rex/ppc/context.h>
#include <rex/ppc/hook.h>
#include <rex/ppc/midasm.h>
#include <rex/types.h>

#include "core/mem.h"
#include "engine/cutscene/cutscene_pause.h"
#include "engine/cutscene/sofdec_player.h"
#include "engine/graphics/frame_interp.h"
#include "engine/settings/settings.h"
#include "engine/task.h"

namespace bd::engine {
namespace {

constexpr double kMaxReportedDelta = 1.0 / 15.0;
constexpr double kMaxBacklog = kTickSeconds * 4.0;

using Clock = std::chrono::steady_clock;

double g_lastTime = 0.0;
double g_frameTime = 0.0;
double g_lastDelta = kTickSeconds;
double g_accum = 0.0;
float g_alpha = 0.0f;
bool g_tickDue = true;
u64 g_tickCount = 0;
bool g_inTickUpdate = false;
constexpr int kDeltaWindow = 8;
constexpr double kDeltaHitchRatio = 3.0;
double g_deltaRing[kDeltaWindow] = {};
int g_deltaCount = 0;
int g_deltaNext = 0;

std::atomic<bool> g_interpActive{false};

double DeltaMean() {
  double sum = 0.0;
  for (int i = 0; i < g_deltaCount; ++i)
    sum += g_deltaRing[i];
  return sum / g_deltaCount;
}

double SmoothDelta(double dt) {
  if (g_deltaCount == kDeltaWindow && dt > DeltaMean() * kDeltaHitchRatio) {
    g_deltaCount = 0;
    g_deltaNext = 0;
    return dt;
  }
  g_deltaRing[g_deltaNext] = dt;
  g_deltaNext = (g_deltaNext + 1) % kDeltaWindow;
  if (g_deltaCount < kDeltaWindow)
    ++g_deltaCount;
  return DeltaMean();
}

double NowSeconds() {
  static const Clock::time_point kEpoch = Clock::now();
  return std::chrono::duration<double>(Clock::now() - kEpoch).count();
}

} // namespace

bool InterpolationActive() {
  return g_interpActive.load(std::memory_order_relaxed);
}

void Advance() {
  auto *graphics = REX_GRAPHICS();
  const i32 fps =
      graphics ? static_cast<i32>(graphics->GetSettings().frame_limit.Get())
               : 0;
  g_interpActive.store((fps == 0 || fps > 30) && !SofdecPlayer::Playing(),
                       std::memory_order_relaxed);
  const double now = NowSeconds();
  if (CutscenePause::Get().Frozen()) {
    g_lastTime = now;
    g_lastDelta = 0.0;
    g_tickDue = false;
    return;
  }
  const double raw =
      (g_lastTime > 0.0) ? std::max(now - g_lastTime, 0.0) : kTickSeconds;
  g_lastTime = now;
  const double dt = SmoothDelta(std::min(raw, kMaxReportedDelta));
  g_lastDelta = dt;
  g_frameTime += dt;

  if (!InterpolationActive()) {
    g_tickDue = true;
    g_alpha = 0.0f;
    g_accum = 0.0;
  } else {
    g_accum = std::min(g_accum + dt, kMaxBacklog);
    g_tickDue = g_accum >= kTickSeconds;
    if (g_tickDue)
      g_accum -= kTickSeconds;
    g_alpha =
        static_cast<float>(std::clamp(g_accum / kTickSeconds, 0.0, 0.9999));
  }

  if (g_tickDue)
    ++g_tickCount;
}

namespace {

struct RenderClock {
  double time = 0.0;
  double delta = kTickSeconds;
  float alpha = 0.0f;
  bool tickDue = true;
  u64 tick = 0;
  u64 frame = 0;
};
RenderClock g_render;
thread_local bool t_renderThread = false;

} // namespace

void PublishRenderClock() {
  if (t_renderThread)
    return;
  g_render.time = g_frameTime;
  g_render.delta = g_lastDelta;
  g_render.alpha = g_alpha;
  g_render.tickDue = g_tickDue;
  g_render.tick = g_tickCount;
  ++g_render.frame;
}

void BindRenderThread() { t_renderThread = true; }
bool IsRenderThread() { return t_renderThread; }
u64 RenderFrame() { return g_render.frame; }

void BeginTickUpdate() { g_inTickUpdate = true; }
void EndTickUpdate() { g_inTickUpdate = false; }
bool InTickUpdate() { return g_inTickUpdate; }

bool TickDue() { return t_renderThread ? g_render.tickDue : g_tickDue; }
float Alpha() {
  if (!InterpolationActive())
    return 0.0f;
  return t_renderThread ? g_render.alpha : g_alpha;
}
u64 TickCount() { return t_renderThread ? g_render.tick : g_tickCount; }
double FrameTime() { return t_renderThread ? g_render.time : g_frameTime; }
double FrameDelta() { return t_renderThread ? g_render.delta : g_lastDelta; }

namespace {

// A frame's share of the fixed tick the engine steps these by.
double FrameStepRatio() {
  return InterpolationActive() || CutscenePause::Get().Frozen()
             ? FrameDelta() / kTickSeconds
             : 1.0;
}

struct PadVibrationCore_t {
  /* 0x00 */ Task_t base;
  /* 0x68 */ be_i32 padIndex;
  /* 0x6C */ be_f32 leftMotor;
  /* 0x70 */ be_f32 rightMotor;
  /* 0x74 */ u8 _pad74[0x78 - 0x74];
};
static_assert(offsetof(PadVibrationCore_t, padIndex) == 0x68);
static_assert(offsetof(PadVibrationCore_t, leftMotor) == 0x6C);
static_assert(offsetof(PadVibrationCore_t, rightMotor) == 0x70);
REX_STATIC_ASSERT_SIZE(PadVibrationCore_t, 0x78);

} // namespace

} // namespace bd::engine

REX_MIDASM_BRANCH(bdFrameClockGateHook, ()) { return !bd::engine::TickDue(); }
REX_MIDASM_AT(bdFrameClockGateHook, kbdFrameClockGateHook, before,
              kbdFrameClockGateHook_Target);

REX_MIDASM_BRANCH(bdCharaBoneChainGateHook, ()) {
  return !bd::engine::TickDue() &&
         (bd::engine::InterpolationActive() ||
          bd::engine::CutscenePause::Get().Frozen());
}
REX_MIDASM_AT(bdCharaBoneChainGateHook, kbdCharaBoneChainGateHook, before,
              kbdCharaBoneChainGateHook_Target);

REX_MIDASM_BRANCH(bdTickGateHook, ()) { return !bd::engine::TickDue(); }
REX_MIDASM_AT(bdTickGateHook, kbdTickGateHook_1, before,
              kbdTickGateHook_1_Target);
REX_MIDASM_AT(bdTickGateHook, kbdTickGateHook_2, before,
              kbdTickGateHook_2_Target);
REX_MIDASM_AT(bdTickGateHook, kbdTickGateHook_3, before,
              kbdTickGateHook_3_Target);
REX_MIDASM_AT(bdTickGateHook, kbdTickGateHook_4, before,
              kbdTickGateHook_4_Target);
REX_MIDASM_AT(bdTickGateHook, kbdTickGateHook_5, before,
              kbdTickGateHook_5_Target);
REX_MIDASM_AT(bdTickGateHook, kbdTickGateHook_6, before,
              kbdTickGateHook_6_Target);
REX_MIDASM_AT(bdTickGateHook, kbdTickGateHook_7, before,
              kbdTickGateHook_7_Target);
REX_MIDASM_AT(bdTickGateHook, kbdTickGateHook_8, before,
              kbdTickGateHook_8_Target);
REX_MIDASM_AT(bdTickGateHook, kbdTickGateHook_9, before,
              kbdTickGateHook_9_Target);
REX_MIDASM_AT(bdTickGateHook, kbdTickGateHook_10, before,
              kbdTickGateHook_10_Target);
REX_MIDASM_AT(bdTickGateHook, kbdTickGateHook_11, before,
              kbdTickGateHook_11_Target);
REX_MIDASM_AT(bdTickGateHook, kbdTickGateHook_12, before,
              kbdTickGateHook_12_Target);
REX_MIDASM_AT(bdTickGateHook, kbdTickGateHook_13, before,
              kbdTickGateHook_13_Target);
REX_MIDASM_AT(bdTickGateHook, kbdTickGateHook_14, before,
              kbdTickGateHook_14_Target);
REX_MIDASM_AT(bdTickGateHook, kbdTickGateHook_15, before,
              kbdTickGateHook_15_Target);
// The motion blur compares the camera with the one a tick ago, so its history
// moves once per tick. The blur itself is still worked out on every frame.
REX_MIDASM_AT(bdTickGateHook, kbdTickGateHook_16, before,
              kbdTickGateHook_16_Target);
// ActEv03 steps its party cards while it draws.
REX_MIDASM_AT(bdTickGateHook, kbdTickGateHook_17, before,
              kbdTickGateHook_17_Target);
// ActEv07 sways the camera while it draws, and on every frame once Shu is
// defeated.
REX_MIDASM_AT(bdTickGateHook, kbdTickGateHook_18, before,
              kbdTickGateHook_18_Target);
// The star over an empty search point fades while it draws. Only the store is
// skipped, so the frames in between draw the next tick's value.
REX_MIDASM_AT(bdTickGateHook, kbdTickGateHook_19, before,
              kbdTickGateHook_19_Target);

REX_MIDASM_HOOK(bdFrameStepScaleHook, (PPCRegister &step)) {
  step.f64 *= bd::engine::FrameStepRatio();
}
REX_MIDASM_AT(bdFrameStepScaleHook, kbdFrameStepScaleHook_1, before, f0);
REX_MIDASM_AT(bdFrameStepScaleHook, kbdFrameStepScaleHook_2, before, f0);
REX_MIDASM_AT(bdFrameStepScaleHook, kbdFrameStepScaleHook_3, before, f0);
REX_MIDASM_AT(bdFrameStepScaleHook, kbdFrameStepScaleHook_4, before, f0);
REX_MIDASM_AT(bdFrameStepScaleHook, kbdFrameStepScaleHook_5, before, f13);
REX_MIDASM_AT(bdFrameStepScaleHook, kbdFrameStepScaleHook_6, before, f12);
REX_MIDASM_AT(bdFrameStepScaleHook, kbdFrameStepScaleHook_7, before, f11);
REX_MIDASM_AT(bdFrameStepScaleHook, kbdFrameStepScaleHook_8, before, f13);
REX_MIDASM_AT(bdFrameStepScaleHook, kbdFrameStepScaleHook_9, before, f13);
REX_MIDASM_AT(bdFrameStepScaleHook, kbdFrameStepScaleHook_10, before, f12);
REX_MIDASM_AT(bdFrameStepScaleHook, kbdFrameStepScaleHook_11, before, f11);
REX_MIDASM_AT(bdFrameStepScaleHook, kbdFrameStepScaleHook_12, before, f10);
REX_MIDASM_AT(bdFrameStepScaleHook, kbdFrameStepScaleHook_13, before, f0);
REX_MIDASM_AT(bdFrameStepScaleHook, kbdFrameStepScaleHook_14, before, f0);
REX_MIDASM_AT(bdFrameStepScaleHook, kbdFrameStepScaleHook_15, before, f14);
REX_MIDASM_AT(bdFrameStepScaleHook, kbdFrameStepScaleHook_16, before, f0);
REX_MIDASM_AT(bdFrameStepScaleHook, kbdFrameStepScaleHook_17, before, f0);
REX_MIDASM_AT(bdFrameStepScaleHook, kbdFrameStepScaleHook_18, before, f0);
REX_MIDASM_AT(bdFrameStepScaleHook, kbdFrameStepScaleHook_19, before, f0);
REX_MIDASM_AT(bdFrameStepScaleHook, kbdFrameStepScaleHook_20, before, f0);
REX_MIDASM_AT(bdFrameStepScaleHook, kbdFrameStepScaleHook_21, before, f0);
REX_MIDASM_AT(bdFrameStepScaleHook, kbdFrameStepScaleHook_22, before, f13);
REX_MIDASM_AT(bdFrameStepScaleHook, kbdFrameStepScaleHook_23, before, f0);
// The heat haze loads its step once, ahead of the loop that adds it.
REX_MIDASM_AT(bdFrameStepScaleHook, kbdFrameStepScaleHook_24, after, f13);

// The engine takes this step with the menu shut too, and skips the draw only
// when it leaves the blend below zero, so a shut menu keeps the full step.
REX_MIDASM_HOOK(bdEncounterMenuCloseHook, (PPCRegister &step, f64 blend)) {
  if (blend > 0.0)
    step.f64 *= bd::engine::FrameStepRatio();
}
REX_MIDASM_AT(bdEncounterMenuCloseHook, kbdEncounterMenuCloseHook, before, f0,
              f13);

REX_MIDASM_HOOK(bdFrameStepSumHook, (PPCRegister &sum, f64 step)) {
  sum.f64 -= step * (1.0 - bd::engine::FrameStepRatio());
}
REX_MIDASM_AT(bdFrameStepSumHook, kbdFrameStepSumHook, before, f0, f30);

REX_MIDASM_HOOK(bdFrameFactorScaleHook, (PPCRegister &factor)) {
  if (factor.f64 > 0.0)
    factor.f64 = std::pow(factor.f64, bd::engine::FrameStepRatio());
}
REX_MIDASM_AT(bdFrameFactorScaleHook, kbdFrameFactorScaleHook_1, before, f13);
REX_MIDASM_AT(bdFrameFactorScaleHook, kbdFrameFactorScaleHook_2, before, f0);

// The charge line halves the distance left to its target on every draw. The
// engine still applies the half, so this scales it to a frame's share.
REX_MIDASM_HOOK(bdFrameHalvingScaleHook, (PPCRegister &step)) {
  step.f64 *= 2.0 * (1.0 - std::pow(0.5, bd::engine::FrameStepRatio()));
}
REX_MIDASM_AT(bdFrameHalvingScaleHook, kbdFrameHalvingScaleHook_1, before, f0);
REX_MIDASM_AT(bdFrameHalvingScaleHook, kbdFrameHalvingScaleHook_2, before, f13);

// The NTSC filter rolls a new random offset each time it is applied. The first
// use in a tick rolls, and the rest of the tick keeps the offset still in the
// filter's shader constant.
REX_MIDASM_BRANCH(bdNtscFilterJitterHoldHook, ()) {
  static u64 rolledTick = 0;
  const u64 tick = bd::engine::TickCount();
  const bool rolled = rolledTick == tick;
  rolledTick = tick;
  return rolled && (bd::engine::InterpolationActive() ||
                    bd::engine::CutscenePause::Get().Frozen());
}
REX_MIDASM_AT(bdNtscFilterJitterHoldHook, kbdNtscFilterJitterHoldHook, before,
              kbdNtscFilterJitterHoldHook_Target);

REX_MIDASM_HOOK(bdPopUpAgeLerpHook, (PPCRegister &age)) {
  if (bd::engine::InterpolationActive())
    age.f64 += bd::engine::Alpha();
}
REX_MIDASM_AT(bdPopUpAgeLerpHook, kbdPopUpAgeLerpHook_1, before, f13);
REX_MIDASM_AT(bdPopUpAgeLerpHook, kbdPopUpAgeLerpHook_2, before, f13);
REX_MIDASM_AT(bdPopUpAgeLerpHook, kbdPopUpAgeLerpHook_3, before, f12);
REX_MIDASM_AT(bdPopUpAgeLerpHook, kbdPopUpAgeLerpHook_4, before, f0);

REX_MIDASM_HOOK(bdTickCounterLerpHook, (PPCRegister &counter, u32 owner)) {
  bd::engine::FrameInterp::Get().LerpTickCounter(owner, counter.f64);
}
REX_MIDASM_AT(bdTickCounterLerpHook, kbdTickCounterLerpHook_1, after, f12, r3);
REX_MIDASM_AT(bdTickCounterLerpHook, kbdTickCounterLerpHook_2, after, f12, r3);
REX_MIDASM_AT(bdTickCounterLerpHook, kbdTickCounterLerpHook_3, after, f12, r31);
REX_MIDASM_AT(bdTickCounterLerpHook, kbdTickCounterLerpHook_4, after, f0, r31);
REX_MIDASM_AT(bdTickCounterLerpHook, kbdTickCounterLerpHook_5, after, f0, r31);

REX_MIDASM_RETURN_IF(PadVibrationCore__DrawSkip, (u32 core)) {
  if (!bd::engine::TickDue())
    return true;
  if (!bd::engine::IsVibrationEnabled()) {
    if (auto *pad = bd::mem::at<bd::engine::PadVibrationCore_t>(core)) {
      pad->leftMotor = 0.0f;
      pad->rightMotor = 0.0f;
    }
  }
  return false;
}
REX_MIDASM_AT(PadVibrationCore__DrawSkip, kPadVibrationCore__DrawSkip, before,
              r3);

REX_DETOUR(bdFrameSubmitAndDebugHUD, void, (u32 arg0)) {
  bd::engine::FrameInterp::Get().OnFrameSubmit();
  bd::engine::PublishRenderClock();
  original(arg0);
}

REX_DETOUR(bdRenderStep, void, (u32 arg0)) {
  bd::engine::BindRenderThread();
  original(arg0);
}

u32 rex_QueryPerformanceCounter_hook(u32 lpPerformanceCount) {
  if (lpPerformanceCount) {
    auto *out = bd::mem::at<be_i64>(lpPerformanceCount);
    if (out)
      *out = std::chrono::steady_clock::now().time_since_epoch().count();
  }
  return 1;
}
REX_HOOK(rex_QueryPerformanceCounter, rex_QueryPerformanceCounter_hook);

u32 rex_QueryPerformanceFrequency_hook(u32 lpFrequency) {
  if (lpFrequency) {
    constexpr i64 kFreq = std::chrono::steady_clock::period::den /
                          std::chrono::steady_clock::period::num;
    auto *out = bd::mem::at<be_i64>(lpFrequency);
    if (out)
      *out = kFreq;
  }
  return 1;
}
REX_HOOK(rex_QueryPerformanceFrequency, rex_QueryPerformanceFrequency_hook);
