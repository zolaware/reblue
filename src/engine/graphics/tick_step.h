/**
 * @file    engine/graphics/tick_step.h
 * @brief   Values the engine steps once per tick, blended for the frames drawn
 *          in between.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <array>
#include <cmath>
#include <cstddef>
#include <optional>
#include <unordered_map>

#include <rex/types.h>

#include "engine/graphics/frame_clock.h"

namespace bd::engine {

// N floats at the start and at the end of one tick's step. They belong
// together: they are blended all at once or not at all.
template <size_t N> struct TickStep {
  using Values = std::array<f32, N>;

  static constexpr u64 kLiveTicks = 4;

  Values from{};
  Values to{};
  u64 tick = ~0ull - 1; // so that no tick follows it
  u64 rewrittenTick = ~0ull;

  // Around the code that steps the values. A second step in the same tick
  // continues the first, unless something else wrote the values in between.
  void Record(const Values &before, const Values &after) {
    const u64 now = TickCount();
    if (tick != now || before != to)
      from = before;
    to = after;
    tick = now;
  }

  // Where the values are drawn, for a step there is no hook around. Returns
  // true on the first draw of a tick, which is when to test for a jump. An
  // object not drawn in the tick before starts at its live values, and so does
  // one whose values also change between ticks. That one stays live for a
  // while, since a tick with a single frame does not show the change.
  bool Sample(const Values &live) {
    const u64 now = TickCount();
    if (tick == now) {
      if (live != to) {
        from = to = live;
        rewrittenTick = now;
      }
      return false;
    }
    from = tick + 1 == now && now - rewrittenTick > kLiveTicks ? to : live;
    to = live;
    tick = now;
    return true;
  }

  // Shows a jump at once.
  void Snap() { from = to; }

  bool Current() const { return InterpolationActive() && tick == TickCount(); }

  Values Now() const {
    const f32 alpha = Alpha();
    Values out;
    for (size_t i = 0; i < N; ++i)
      out[i] = std::lerp(from[i], to[i], alpha);
    return out;
  }

  // The values to draw this frame, or nothing when the live ones are right: no
  // step in this tick, or a write since it.
  std::optional<Values> Blend(const Values &live) const {
    if (!Current() || from == to || live != to)
      return std::nullopt;
    return Now();
  }
};

// One step per object, by address or task UID. Game thread. The render thread
// may call Find on a table that is only filled outside of InTickUpdate, since
// the engine draws its tasks while the render thread waits.
template <size_t N> class TickSteps {
public:
  // Drops the objects the last tick did not touch.
  TickStep<N> &At(u64 key) {
    const u64 now = TickCount();
    if (pruned_ != now) {
      std::erase_if(steps_, [now](const auto &kv) {
        return now - kv.second.tick > 1;
      });
      pruned_ = now;
      last_ = nullptr;
    }
    if (!last_ || lastKey_ != key) {
      last_ = &steps_[key];
      lastKey_ = key;
    }
    return *last_;
  }

  const TickStep<N> *Find(u64 key) const {
    const auto it = steps_.find(key);
    return it != steps_.end() ? &it->second : nullptr;
  }

private:
  std::unordered_map<u64, TickStep<N>> steps_;
  u64 pruned_ = ~0ull;
  // An object enters the render list of several views in a row.
  TickStep<N> *last_ = nullptr;
  u64 lastKey_ = 0;
};

template <size_t N> using GuestFloats = std::array<be_f32 *, N>;

template <size_t N>
std::array<f32, N> LoadFloats(const GuestFloats<N> &fields) {
  std::array<f32, N> out;
  for (size_t i = 0; i < N; ++i)
    out[i] = *fields[i];
  return out;
}

// Puts the blended values into guest memory for the length of one draw. A field
// the draw writes itself keeps what the draw wrote.
template <size_t N> class DrawLoan {
public:
  DrawLoan(const GuestFloats<N> &fields, const TickStep<N> &step)
      : fields_(fields), held_(LoadFloats(fields)), lent_(step.Blend(held_)) {
    if (!lent_)
      return;
    for (size_t i = 0; i < N; ++i)
      *fields_[i] = (*lent_)[i];
  }

  ~DrawLoan() {
    if (!lent_)
      return;
    for (size_t i = 0; i < N; ++i) {
      if (f32(*fields_[i]) == (*lent_)[i])
        *fields_[i] = held_[i];
    }
  }

  DrawLoan(const DrawLoan &) = delete;
  DrawLoan &operator=(const DrawLoan &) = delete;

private:
  GuestFloats<N> fields_;
  std::array<f32, N> held_;
  std::optional<std::array<f32, N>> lent_;
};

} // namespace bd::engine
