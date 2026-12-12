/**
 * @file    engine/game/loader.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#include "engine/game/loader.h"

#include <cstddef>

#include <rex/ppc/context.h>
#include <rex/ppc/midasm.h>

#include "engine/cutscene/sofdec_player.h"
#include "engine/d2anime/d2anime_task.h"

namespace bd::engine {

namespace {

constexpr size_t kSlotScan = 8;

struct LoaderSlot_t {
  /* 0x00 */ be_u32 state;
  /* 0x04 */ u8 _pad04[0x78];
};
static_assert(offsetof(LoaderSlot_t, state) == 0x00);
REX_STATIC_ASSERT_SIZE(LoaderSlot_t, 0x7C);

struct Loader_t {
  /* 0x00 */ u8 _pad00[0x84];
  /* 0x84 */ be_f32 iconFade;
  /* 0x88 */ be_u32 nowLoading;
  /* 0x8C */ u8 _pad8C[0x04];
  /* 0x90 */ LoaderSlot_t slots[kSlotScan];
};
static_assert(offsetof(Loader_t, iconFade) == 0x84);
static_assert(offsetof(Loader_t, nowLoading) == 0x88);
static_assert(offsetof(Loader_t, slots) == 0x90);

} // namespace

bool Loader::NowLoading() const {
  return NowLoadingAnime().IsVisible();
}

D2AnimeTask Loader::NowLoadingAnime() const {
  const auto *self = Self<Loader_t>();
  return D2AnimeTask(self ? static_cast<u32>(self->nowLoading) : 0);
}

// Mirrors the per-slot test in bdAssetSlotCheckLoaded: (state - 1) <= 2.
bool Loader::AnySlotLoading() const {
  const auto *self = Self<Loader_t>();
  if (!self)
    return false;
  for (const LoaderSlot_t &slot : self->slots)
    if (static_cast<u32>(slot.state) - 1u <= 2u)
      return true;
  return false;
}

bool Loader::SetIconFade(f32 v) {
  auto *self = Self<Loader_t>();
  if (!self)
    return false;
  self->iconFade = v;
  return true;
}

} // namespace bd::engine

// Loader::vf03, ahead of the show/hide test on the loading icon fade.
// r31 = the Loader.
REX_MIDASM_HOOK(bdLoaderIconMovieHideHook, (u32 loader)) {
  if (!bd::engine::SofdecPlayer::Playing())
    return;
  bd::engine::Loader(loader).SetIconFade(0.0f);
}
REX_MIDASM_AT(bdLoaderIconMovieHideHook, kbdLoaderIconMovieHideHook, before,
              r31);
