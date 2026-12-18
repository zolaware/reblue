/**
 * @file    engine/cutscene/sofdec_player.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#include "engine/cutscene/sofdec_player.h"

#include <atomic>
#include <chrono>
#include <cstddef>
#include <optional>

#include <rex/ppc/hook.h>
#include <rex/ppc/context.h>
#include <rex/kernel/thread_state.h>
#include <rex/types.h>
#include <rex/ppc/midasm.h>

#include "core/mem.h"
#include "engine/game/game.h"
#include "engine/graphics/frame_clock.h"

REX_IMPORT(__imp__bdMoviePause, MoviePause, u32(u32));
REX_IMPORT(__imp__bdMovieResume, MovieResume, u32(u32));

namespace bd::engine {

namespace {

struct SofdecPlayer_t {
  /* 0x00 */ u8 _pad00[0x8C];
  /* 0x8C */ be_i32 status;
  /* 0x90 */ u8 paused;
};
static_assert(offsetof(SofdecPlayer_t, status) == 0x8C);
static_assert(offsetof(SofdecPlayer_t, paused) == 0x90);

struct PlayTask_t {
  /* 0x00 */ u8 _pad00[0x68];
  /* 0x68 */ be_u32 player;
};
static_assert(offsetof(PlayTask_t, player) == 0x68);

constexpr i32 kNoStatus = -1;

constexpr i32 kStatusPreparing = 1;
constexpr i32 kStatusAdvancing = 2;

constexpr i64 kHoldNs = 250'000'000;

struct HostState {
  std::atomic<i64> untilNs{0};
  std::atomic<u32> player{0};
  std::atomic<u32> held{0};
};

std::optional<HostState> g_host;

u32 PlayTaskPlayer(u32 address) {
  const auto *task = bd::mem::at<PlayTask_t>(address);
  return task ? static_cast<u32>(task->player) : 0;
}

i64 NowNs() {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

void OnPresent(u32 address) {
  const SofdecPlayer player(address);
  if (!player)
    return;
  const i32 status = player.Status();
  const bool playing =
      (status == kStatusPreparing || status == kStatusAdvancing) &&
      (!player.Paused() ||
       address == g_host->held.load(std::memory_order_relaxed));
  g_host->player.store(address, std::memory_order_relaxed);
  g_host->untilNs.store(playing ? NowNs() + kHoldNs : 0,
                        std::memory_order_relaxed);
}

} // namespace

bool SofdecPlayer::Playing() {
  return g_host && NowNs() < g_host->untilNs.load(std::memory_order_relaxed);
}

void SofdecPlayer::AttachTitle() {
  g_host.emplace();
}

void SofdecPlayer::DetachTitle() {
  g_host.reset();
}

i32 SofdecPlayer::Status() const {
  const auto *self = Self<SofdecPlayer_t>();
  return self ? static_cast<i32>(self->status) : kNoStatus;
}

bool SofdecPlayer::Paused() const {
  const auto *self = Self<SofdecPlayer_t>();
  return self && self->paused != 0;
}

bool SofdecPlayer::Pause() {
  const u32 address = Address();
  if (!address || Paused())
    return false;
  const auto memory = bd::mem::view();
  if (!memory)
    return false;
  g_host->held.store(address, std::memory_order_relaxed);
  if (MoviePause(address))
    return true;
  g_host->held.store(0, std::memory_order_relaxed);
  return false;
}

bool SofdecPlayer::Resume() {
  const u32 address = Address();
  bool resumed = false;
  const auto memory = bd::mem::view();
  if (address && memory &&
      g_host->held.load(std::memory_order_relaxed) == address && Playing() &&
      g_host->player.load(std::memory_order_relaxed) == address && Paused()) {
    resumed = MovieResume(address) != 0;
  }
  g_host->held.store(0, std::memory_order_relaxed);
  return resumed;
}

engine::SofdecPlayer Game::SofdecPlayer() const {
  return engine::SofdecPlayer(
      engine::SofdecPlayer::Playing()
          ? g_host->player.load(std::memory_order_relaxed)
          : 0);
}

} // namespace bd::engine

REX_MIDASM_HOOK(bdMoviePlaybackHook, (u32 playTask)) { bd::engine::OnPresent(playTask); }
REX_MIDASM_AT(bdMoviePlaybackHook, kbdMoviePlaybackHook, before, r31);

REX_MIDASM_BRANCH(bdMovieTaskDrawTickGateHook, (u32 playTask, PPCRegister &r11)) {
  if (bd::engine::TickDue())
    return false;
  const u32 player = bd::engine::PlayTaskPlayer(playTask);
  if (!player)
    return false;
  r11.u32 = player;
  return true;
}
REX_MIDASM_AT(bdMovieTaskDrawTickGateHook, kbdMovieTaskDrawTickGateHook, before,
              kbdMovieTaskDrawTickGateHook_Target, r31, r11);
