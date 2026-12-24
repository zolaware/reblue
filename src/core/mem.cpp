/**
 * @file    core/mem.cpp
 * @brief   The validating half of the Xbox 360 address space accessor.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause - see LICENSE
 */
#include "core/mem.h"

#include <optional>

#include <cstring>

#include <rex/kernel/title_runtime.h>
#include <rex/ppc/hook.h>

namespace bd::mem {

namespace {

constexpr u32 kCRTHeap = 0;
constexpr u32 kNoZeroFill = 0;

REX_IMPORT(__imp__hcHeapAlloc, TitleHeapAlloc, u32(u32, u32, u32));
REX_IMPORT(__imp__hcHeapFree, TitleHeapFree, u32(u32, u32));

} // namespace

std::optional<rex::kernel::MemoryView> view() {
  rex::kernel::GuestMemory *mem = REX_GUEST_MEMORY();
  if (!mem)
    return std::nullopt;
  return mem->GetView();
}

void AttachTitle(rex::kernel::TitleRuntime &title) {
  g_membase.store(title.GetMembase().GetBase(), std::memory_order_release);
}

void DetachTitle() { g_membase.store(nullptr, std::memory_order_release); }

u32 SystemAlloc(u32 size, u32 alignment) {
  rex::kernel::GuestMemory *mem = REX_GUEST_MEMORY();
  if (!mem)
    return 0;
  auto block =
      mem->Allocate(size, alignment, rex::kernel::GuestProtect::kReadWrite,
                    rex::kernel::GuestHeap::kSystem);
  return block ? *block : 0;
}

void SystemFree(u32 address) {
  if (rex::kernel::GuestMemory *mem = REX_GUEST_MEMORY(); mem && address)
    (void)mem->Free(address);
}

u32 TitleAlloc(u32 bytes) {
  return TitleHeapAlloc(kCRTHeap, bytes, kNoZeroFill);
}

void TitleFree(u32 address) {
  if (address)
    TitleHeapFree(kCRTHeap, address);
}

void Zero(u32 address, u32 length) {
  if (auto *p = at<u8>(address))
    std::memset(p, 0, length);
}

} // namespace bd::mem
