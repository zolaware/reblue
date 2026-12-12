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
#include "gpu/gpu.h"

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
  const i32 fps = bd::gpu::GetFPSLimit();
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
}

void BindRenderThread() { t_renderThread = true; }
bool IsRenderThread() { return t_renderThread; }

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
REX_MIDASM_AT(bdFrameClockGateHook, 0x82134DB4, before, 0x82134DB8);

REX_MIDASM_BRANCH(bdCharaBoneChainGateHook, ()) {
  return !bd::engine::TickDue() &&
         (bd::engine::InterpolationActive() ||
          bd::engine::CutscenePause::Get().Frozen());
}
REX_MIDASM_AT(bdCharaBoneChainGateHook, 0x821681D4, before, 0x821681D8);

REX_MIDASM_BRANCH(bdTickGateHook, ()) { return !bd::engine::TickDue(); }
REX_MIDASM_AT(bdTickGateHook, 0x82433570, before, 0x82433574);
REX_MIDASM_AT(bdTickGateHook, 0x8239CC18, before, 0x8239CC1C);
REX_MIDASM_AT(bdTickGateHook, 0x8212957C, before, 0x821295A0);
REX_MIDASM_AT(bdTickGateHook, 0x82129590, before, 0x821295A0);
REX_MIDASM_AT(bdTickGateHook, 0x821295C0, before, 0x821295D0);
REX_MIDASM_AT(bdTickGateHook, 0x823E9388, before, 0x823E938C);
REX_MIDASM_AT(bdTickGateHook, 0x82381030, before, 0x82381034);
REX_MIDASM_AT(bdTickGateHook, 0x82380610, before, 0x82380614);
REX_MIDASM_AT(bdTickGateHook, 0x82129448, before, 0x82129450);
REX_MIDASM_AT(bdTickGateHook, 0x821294C4, before, 0x821294C8);
REX_MIDASM_AT(bdTickGateHook, 0x821C2E00, before, 0x821C2E08);
REX_MIDASM_AT(bdTickGateHook, 0x821C2E20, before, 0x821C2E54);
REX_MIDASM_AT(bdTickGateHook, 0x82355000, before, 0x82355018);
REX_MIDASM_AT(bdTickGateHook, 0x8216FAF8, before, 0x8216FB00);
REX_MIDASM_AT(bdTickGateHook, 0x82440AC4, before, 0x82440AD8);

REX_MIDASM_HOOK(bdFrameStepScaleHook, (PPCRegister &step)) {
  step.f64 *= bd::engine::FrameStepRatio();
}
REX_MIDASM_AT(bdFrameStepScaleHook, 0x824543D0, before, f0);
REX_MIDASM_AT(bdFrameStepScaleHook, 0x82455588, before, f0);
REX_MIDASM_AT(bdFrameStepScaleHook, 0x82453A94, before, f0);
REX_MIDASM_AT(bdFrameStepScaleHook, 0x8221E5A0, before, f0);
REX_MIDASM_AT(bdFrameStepScaleHook, 0x8221E5A4, before, f13);
REX_MIDASM_AT(bdFrameStepScaleHook, 0x8221E5B4, before, f12);
REX_MIDASM_AT(bdFrameStepScaleHook, 0x8221E5B8, before, f11);
REX_MIDASM_AT(bdFrameStepScaleHook, 0x8221E5DC, before, f13);
REX_MIDASM_AT(bdFrameStepScaleHook, 0x8221E5E8, before, f13);
REX_MIDASM_AT(bdFrameStepScaleHook, 0x8221E5F4, before, f12);
REX_MIDASM_AT(bdFrameStepScaleHook, 0x8221E600, before, f11);
REX_MIDASM_AT(bdFrameStepScaleHook, 0x8239CBBC, before, f10);
REX_MIDASM_AT(bdFrameStepScaleHook, 0x821295DC, before, f0);
REX_MIDASM_AT(bdFrameStepScaleHook, 0x8212964C, before, f0);
REX_MIDASM_AT(bdFrameStepScaleHook, 0x823E9760, before, f14);
REX_MIDASM_AT(bdFrameStepScaleHook, 0x821C2A00, before, f0);
REX_MIDASM_AT(bdFrameStepScaleHook, 0x821C2A34, before, f0);
REX_MIDASM_AT(bdFrameStepScaleHook, 0x822062B4, before, f0);
REX_MIDASM_AT(bdFrameStepScaleHook, 0x822062E0, before, f0);
REX_MIDASM_AT(bdFrameStepScaleHook, 0x821A1384, before, f0);
REX_MIDASM_AT(bdFrameStepScaleHook, 0x82463FFC, before, f0);
REX_MIDASM_AT(bdFrameStepScaleHook, 0x82321350, before, f13);
REX_MIDASM_AT(bdFrameStepScaleHook, 0x8232135C, before, f0);

REX_MIDASM_HOOK(bdFrameStepSumHook, (PPCRegister &sum, f64 step)) {
  sum.f64 -= step * (1.0 - bd::engine::FrameStepRatio());
}
REX_MIDASM_AT(bdFrameStepSumHook, 0x821A13B0, before, f0, f30);

REX_MIDASM_HOOK(bdFrameFactorScaleHook, (PPCRegister &factor)) {
  if (factor.f64 > 0.0)
    factor.f64 = std::pow(factor.f64, bd::engine::FrameStepRatio());
}
REX_MIDASM_AT(bdFrameFactorScaleHook, 0x82151268, before, f13);
REX_MIDASM_AT(bdFrameFactorScaleHook, 0x82151284, before, f0);

REX_MIDASM_HOOK(bdPopUpAgeLerpHook, (PPCRegister &age)) {
  if (bd::engine::InterpolationActive())
    age.f64 += bd::engine::Alpha();
}
REX_MIDASM_AT(bdPopUpAgeLerpHook, 0x823EFFE0, before, f13);
REX_MIDASM_AT(bdPopUpAgeLerpHook, 0x823F028C, before, f13);
REX_MIDASM_AT(bdPopUpAgeLerpHook, 0x823F048C, before, f12);
REX_MIDASM_AT(bdPopUpAgeLerpHook, 0x823F05B8, before, f0);

REX_MIDASM_HOOK(bdTickCounterLerpHook, (PPCRegister &counter, u32 owner)) {
  bd::engine::FrameInterp::Get().LerpTickCounter(owner, counter.f64);
}
REX_MIDASM_AT(bdTickCounterLerpHook, 0x82359564, after, f12, r3);
REX_MIDASM_AT(bdTickCounterLerpHook, 0x82386F28, after, f12, r3);
REX_MIDASM_AT(bdTickCounterLerpHook, 0x82369688, after, f12, r31);
REX_MIDASM_AT(bdTickCounterLerpHook, 0x8238108C, after, f0, r31);
REX_MIDASM_AT(bdTickCounterLerpHook, 0x8238066C, after, f0, r31);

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
REX_MIDASM_AT(PadVibrationCore__DrawSkip, 0x82190D48, before, r3);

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
