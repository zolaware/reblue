/**
 * @file    engine/gfx/light_system.cpp
 * @brief   Effect light interpolation and the changed list hold.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "engine/gfx/light_system.h"

#include <algorithm>
#include <optional>
#include <unordered_map>
#include <vector>

#include <rex/kernel/memory_view.h>
#include <rex/ppc/hook.h>
#include <rex/types.h>

#include "core/guest_global.h"
#include "core/memory_helpers.h"
#include "engine/frame_clock.h"
#include "engine/frame_interp.h"
#include "engine/interp_track.h"

namespace bd::engine {

namespace addr {
REX_GUEST_GLOBAL(LightEntry_t[kLightMaxEntries], kLightEntries, 0x82E18694);
REX_GUEST_GLOBAL(be_u32[kLightMaxEntries], kLightChangedList, 0x82E1DFA8);
REX_GUEST_GLOBAL(be_u32, kLightChangedCount, 0x82E1E458);
inline constexpr u32 kLightSystem =
    kLightEntries.GetAddress() - offsetof(LightSystem_t, live);
} // namespace addr
static_assert(addr::kLightSystem + offsetof(LightSystem_t, live) +
                  offsetof(LightHalf_t, changed) ==
              addr::kLightChangedList.GetAddress());
static_assert(addr::kLightSystem + offsetof(LightSystem_t, live) +
                  offsetof(LightHalf_t, changedCount) ==
              addr::kLightChangedCount.GetAddress());

namespace {

constexpr u32 kLightChangedFlag = 0x40;

struct EffLightHistory {
  float prev[kLightValueFloats];
  float curr[kLightValueFloats];
  u64 tick = 0;
};

bool InLightTable(u32 entry) {
  return entry >= addr::kLightEntries.GetAddress() &&
         entry < addr::kLightEntries.GetAddress() +
                     kLightMaxEntries * sizeof(LightEntry_t);
}

void SetChangedFlags(u32 count, bool set) {
  auto *list = mem::at<be_u32>(addr::kLightChangedList.GetAddress());
  if (!list)
    return;
  for (u32 i = 0; i < count; ++i) {
    const u32 entry = static_cast<u32>(list[i]);
    if (!InLightTable(entry))
      continue;
    if (auto *e = mem::at<LightEntry_t>(entry)) {
      const u32 v = e->flags;
      e->flags = set ? (v | kLightChangedFlag) : (v & ~kLightChangedFlag);
    }
  }
}

} // namespace

struct LightSystem::HostState {
  std::unordered_map<u32, EffLightHistory> effLights;
  u64 prunedTick = 0;

  // Records the values an effect light step left in its table entry.
  void Capture(u32 entry) {
    auto *e = mem::try_at<LightEntry_t>(entry);
    if (!e)
      return;
    const u64 tick = TickCount();
    auto [it, inserted] = effLights.try_emplace(entry);
    EffLightHistory &h = it->second;
    float live[kLightValueFloats];
    e->Values(live);
    if (inserted)
      std::copy_n(live, kLightValueFloats, h.prev);
    else if (h.tick != tick)
      std::copy_n(h.curr, kLightValueFloats, h.prev);
    std::copy_n(live, kLightValueFloats, h.curr);
    h.tick = tick;
  }

  // Writes the frame's blend into each light stepped this tick, except the
  // one casting the shadow. lerped receives the entries it wrote.
  void Lerp(u32 lightSystem, std::vector<u32> &lerped) const {
    if (lightSystem != addr::kLightSystem)
      return;
    const u64 tick = TickCount();
    const auto *system = mem::try_at<const LightSystem_t>(lightSystem);
    const i32 shadowIndex = system ? i32(system->shadowIndex[0]) : -1;
    const float alpha = FrameInterp::Get().CutThisTick() ? 1.0f : Alpha();
    for (const auto &[entry, h] : effLights) {
      if (h.tick != tick ||
          i32((entry - addr::kLightEntries.GetAddress()) /
              sizeof(LightEntry_t)) == shadowIndex)
        continue;
      auto *e = mem::try_at<LightEntry_t>(entry);
      if (!e)
        continue;
      float out[kLightValueFloats];
      LerpElements(h.prev, h.curr, alpha, out, int(kLightValueFloats));
      e->SetValues(out);
      lerped.push_back(entry);
    }
  }

  void Restore(const std::vector<u32> &lerped) const {
    for (const u32 entry : lerped) {
      const auto it = effLights.find(entry);
      auto *e = mem::try_at<LightEntry_t>(entry);
      if (e && it != effLights.end())
        e->SetValues(it->second.curr);
    }
  }

  void Prune(u64 tick) {
    if (prunedTick == tick)
      return;
    prunedTick = tick;
    std::erase_if(effLights, [tick](const auto &kv) {
      return tick - kv.second.tick > kEffHistoryLinger;
    });
  }
};

namespace {

std::optional<LightSystem::HostState> g_host;

} // namespace

void LightEntry_t::Values(float out[kLightValueFloats]) const {
  ReadFloats(pos, out, 3);
  ReadFloats(color, out + 3, 3);
  out[6] = luminance;
  out[7] = intensity;
}

void LightEntry_t::SetValues(const float in[kLightValueFloats]) {
  WriteFloats(pos, in, 3);
  WriteFloats(color, in + 3, 3);
  luminance = in[6];
  intensity = in[7];
}

void LightSystem::ClearChangedList() {
  u32 count = mem::global_load_fast(addr::kLightChangedCount);
  if (count > kLightMaxEntries)
    count = kLightMaxEntries;
  SetChangedFlags(count, false);
  mem::global_store_fast(addr::kLightChangedCount, 0u);
}

void LightSystem::AttachTitle() {
  g_host.emplace();
}

void LightSystem::DetachTitle() {
  g_host.reset();
}

} // namespace bd::engine

REX_DETOUR(bdEffectLightStep, void, (u32 record, f32 step)) {
  original(record, step);
  if (!bd::engine::InterpolationActive())
    return;
  const u32 entry = bd::mem::try_load<u32>(record);
  if (!bd::engine::InLightTable(entry))
    return;
  bd::engine::g_host->Capture(entry);
}

REX_DETOUR(bdLightListUpdateSnapshot, void, (u32 lightSystem)) {
  namespace addr = bd::engine::addr;
  const bool interp = bd::engine::InterpolationActive();
  u32 held = interp ? bd::mem::global_load_fast(addr::kLightChangedCount) : 0;
  if (held > bd::engine::kLightMaxEntries)
    held = 0;
  std::vector<u32> lerped;
  if (interp) {
    bd::engine::g_host->Lerp(lightSystem, lerped);
    bd::engine::g_host->Prune(bd::engine::TickCount());
  }
  original(lightSystem);
  bd::engine::g_host->Restore(lerped);
  if (held == 0)
    return;
  bd::engine::SetChangedFlags(held, true);
  bd::mem::global_store_fast(addr::kLightChangedCount, held);
}
