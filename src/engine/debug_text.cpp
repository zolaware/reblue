/**
 * @file    engine/debug_text.cpp
 * @brief   Capture and replay of the debug text a logic tick appends.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "engine/debug_text.h"

#include <cstddef>
#include <cstring>

#include <rex/kernel/memory_view.h>
#include <rex/types.h>

#include "core/memory_helpers.h"

namespace bd::engine {

namespace addr {
REX_GUEST_GLOBAL(be_u32, kDebugTextCtx, 0x82DC99C0);
} // namespace addr

namespace {

constexpr u32 kDebugTextCap = 0x3FFC;

struct DebugTextCtx_t {
  /* 0x00 */ u8 unk_0x00;
  /* 0x01 */ u8 writeIndex;
  /* 0x02 */ u8 unk_0x02[0x14 - 0x02];
  /* 0x14 */ be_u32 buffers[2];
  /* 0x1C */ be_u32 writeOffset;

  u32 WriteBuffer() const { return buffers[writeIndex & 1]; }
};
static_assert(offsetof(DebugTextCtx_t, writeIndex) == 0x01);
static_assert(offsetof(DebugTextCtx_t, buffers) == 0x14);
static_assert(offsetof(DebugTextCtx_t, writeOffset) == 0x1C);
REX_STATIC_ASSERT_SIZE(DebugTextCtx_t, 0x20);

// Each entry starts with the buffer offset where it ends.
struct DebugTextEntry_t {
  be_u32 end;
};

DebugTextCtx_t *Ctx() {
  return mem::try_at<DebugTextCtx_t>(
      mem::try_load<u32>(addr::kDebugTextCtx.GetAddress()));
}

u8 *Bytes(u32 va, u32 length) {
  u8 *first = mem::try_at<u8>(va);
  const u8 *last = mem::try_at<const u8>(va + length - 1);
  return first && last && last - first == std::ptrdiff_t(length - 1) ? first
                                                                    : nullptr;
}

} // namespace

void DebugText::BeginTick() {
  bytes_.clear();
  const DebugTextCtx_t *ctx = Ctx();
  open_ = ctx != nullptr;
  if (ctx)
    start_ = ctx->writeOffset;
}

void DebugText::EndTick() {
  if (!open_)
    return;
  open_ = false;
  const DebugTextCtx_t *ctx = Ctx();
  if (!ctx)
    return;
  const u32 start = start_;
  const u32 end = ctx->writeOffset;
  if (end <= start || end > kDebugTextCap)
    return;
  const u8 *src = Bytes(ctx->WriteBuffer() + start, end - start);
  if (src)
    bytes_.assign(src, src + (end - start));
}

void DebugText::ReplayTick() {
  DebugTextCtx_t *ctx = bytes_.empty() ? nullptr : Ctx();
  if (!ctx)
    return;
  const u32 size = u32(bytes_.size());
  const u32 at = ctx->writeOffset;
  if (at > kDebugTextCap || size > kDebugTextCap - at)
    return;
  u8 *dst = Bytes(ctx->WriteBuffer() + at, size + sizeof(be_u32));
  if (!dst)
    return;

  std::memcpy(dst, bytes_.data(), size);
  u32 entry = 0;
  while (entry < size) {
    auto *header = reinterpret_cast<DebugTextEntry_t *>(dst + entry);
    const u32 next = u32(header->end) - start_;
    if (next <= entry || next > size)
      return;
    header->end = at + next;
    entry = next;
  }
  *reinterpret_cast<be_u32 *>(dst + size) = 0;
  ctx->writeOffset = at + size;
}

void DebugText::Reset() {
  open_ = false;
  start_ = 0;
  bytes_.clear();
}

} // namespace bd::engine
