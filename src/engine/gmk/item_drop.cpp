/**
 * @file    engine/gmk/item_drop.cpp
 * @brief   Replay of the item drop name between logic ticks.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "engine/gmk/item_drop.h"

#include <algorithm>
#include <optional>

#include <rex/ppc/context.h>
#include <rex/ppc/hook.h>
#include <rex/ppc/midasm.h>
#include <rex/types.h>

#include "core/mem.h"
#include "engine/graphics/frame_clock.h"
#include "engine/graphics/guest_prim.h"
#include "engine/graphics/interp_track.h"

REX_IMPORT(__imp__bdPushTextPrim, ItemDropPushText,
           void(f64, f64, f64, f64, f64, u32, u32, u32, u32));

namespace bd::engine {

namespace {

constexpr u32 kItemDropTextChars = 96;
constexpr u32 kItemDropTextPrims = 2;
constexpr u32 kAlphaShift = 24;
constexpr u32 kColorRGBMask = 0x00FFFFFF;

struct ItemDropTextPrim {
  f64 x = 0.0, y = 0.0, z = 0.0, w = 0.0, h = 0.0;
  u32 color = 0;
  u32 mode = 0;
};

bool CopyWideString(u32 srcVa, u32 dstVa) {
  auto *src = mem::try_at<const be_u16>(srcVa);
  auto *dst = mem::at<be_u16>(dstVa);
  if (!src || !dst)
    return false;
  for (u32 i = 0; i + 1 < kItemDropTextChars; ++i) {
    const u16 c = src[i];
    dst[i] = c;
    if (c == 0)
      return i > 0;
  }
  dst[kItemDropTextChars - 1] = 0;
  return true;
}

// The two text prims Gmk__ItemDrop__Update pushes once per tick, which the
// frames between ticks push again with the position and alpha blended.
struct ItemDropTextCapture {
  u64 tick = ~0ull;
  u32 count = 0;
  Scratch text;
  double time = 0.0;
  bool prevValid = false;
  ItemDropTextPrim prims[kItemDropTextPrims];
  ItemDropTextPrim prevPrims[kItemDropTextPrims];

  bool Capture(f64 x, f64 y, f64 z, f64 w, f64 h, u32 textVa, u32 color,
               u32 mode) {
    const u64 now = TickCount();
    if (tick != now) {
      prevValid = now == tick + 1 && count == kItemDropTextPrims;
      if (prevValid)
        std::copy(prims, prims + kItemDropTextPrims, prevPrims);
      tick = now;
      count = 0;
      time = FrameTime();
    }
    if (count >= kItemDropTextPrims)
      return false;
    if (!text.Reserve(kItemDropTextChars * sizeof(be_u16)))
      return false;
    if (count == 0 && !CopyWideString(textVa, text.Address())) {
      tick = ~0ull;
      return false;
    }
    auto &prim = prims[count++];
    prim.x = x;
    prim.y = y;
    prim.z = z;
    prim.w = w;
    prim.h = h;
    prim.color = color;
    prim.mode = mode;
    return true;
  }

  void Replay() const {
    if (tick != TickCount() || !text.Address() || count == 0)
      return;
    const f64 a = prevValid ? EntityAlpha(time) : 1.0;
    for (u32 i = 0; i < count; ++i) {
      const auto &curr = prims[i];
      const auto &prev = prevValid ? prevPrims[i] : curr;
      const f64 currA = curr.color >> kAlphaShift;
      const f64 prevA = prevValid ? f64(prev.color >> kAlphaShift) : currA;
      const u32 alpha =
          static_cast<u32>(std::clamp(prevA + (currA - prevA) * a, 0.0, 255.0));
      const u32 blended = (alpha << kAlphaShift) | (curr.color & kColorRGBMask);
      PrimSelectTexture(0, 0);
      ItemDropPushText(prev.x + (curr.x - prev.x) * a,
                       prev.y + (curr.y - prev.y) * a, curr.z, curr.w, curr.h,
                       text.Address(), blended, curr.mode, 0);
    }
  }
};

} // namespace

struct ItemDrop::HostState {
  ItemDropTextCapture text;
};

namespace {

std::optional<ItemDrop::HostState> g_host;

} // namespace

void ItemDrop::AttachTitle() { g_host.emplace(); }

void ItemDrop::DetachTitle() { g_host.reset(); }

} // namespace bd::engine

REX_MIDASM_BRANCH(bdItemDropTextCaptureHook,
                  (f64 x, f64 y, f64 z, f64 w, f64 h, u32 text, u32 color,
                   u32 mode)) {
  if (!bd::engine::InterpolationActive())
    return false;
  return bd::engine::g_host->text.Capture(x, y, z, w, h, text, color, mode);
}
REX_MIDASM_AT(bdItemDropTextCaptureHook, kbdItemDropTextCaptureHook_1, before,
              kbdItemDropTextCaptureHook_1_Target, f1, f2, f3, f4, f5, r8, r9,
              r10);
REX_MIDASM_AT(bdItemDropTextCaptureHook, kbdItemDropTextCaptureHook_2, before,
              kbdItemDropTextCaptureHook_2_Target, f1, f2, f3, f4, f5, r8, r9,
              r10);

REX_MIDASM_HOOK(bdItemDropTextReplayHook, ()) {
  if (!bd::engine::InterpolationActive())
    return;
  bd::engine::g_host->text.Replay();
}
REX_MIDASM_AT(bdItemDropTextReplayHook, kbdItemDropTextReplayHook, before);
