/**
 * @file    gpu/host_heap.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "gpu/host_heap.h"

#include <atomic>
#include <memory>
#include <mutex>

#include <rex/platform/perf.h>
#include <rex/memory.h>
#include <rex/kernel/guest_allocator.h>
#include <rex/kernel/guest_memory.h>
#include <rex/kernel/heap.h>
#include <rex/kernel/title_runtime.h>

#include "core/logging.h"
#include "core/memory_helpers.h"

namespace bd::gpu {

namespace {

// 64 MiB in the 512 MiB vA0000000 window. Host shadow structs are small, so
// this is generous. The "HostHeap Peak Bytes" plot says when to raise it.
constexpr u32 kHeapSize = 64u * 1024u * 1024u;
constexpr u32 kPageSize64K = 64u * 1024u;

struct HeapState {
  std::mutex mutex;
  std::unique_ptr<rex::kernel::GuestAllocator> allocator;
  u64 live_count = 0;
  bool oom_logged = false;
};

HeapState &state() {
  static HeapState s;
  return s;
}

// Shutdown leaves these set. A VA registered before Shutdown tests as inside.
std::atomic<u32> g_block_base{0};
std::atomic<u32> g_block_size{0};

#if defined(REXGLUE_ENABLE_PROFILING)
// Caller holds state().mutex.
void EmitPlotsLocked(const HeapState &s) {
  const auto d = s.allocator->GetStats();
  REX_PROFILE_PLOT("HostHeap Live Bytes", d.allocated);
  REX_PROFILE_PLOT("HostHeap Peak Bytes", d.peak_allocated);
  REX_PROFILE_PLOT("HostHeap Live Allocs", s.live_count);
  REX_PROFILE_PLOT("HostHeap OOM Count", d.oom_count);
}
#else
void EmitPlotsLocked(const HeapState &) {}
#endif

} // namespace

HostHeap &HostHeap::Get() {
  static HostHeap instance;
  return instance;
}

bool HostHeap::Init() {
  HeapState &s = state();
  std::lock_guard<std::mutex> lock(s.mutex);
  if (s.allocator)
    return true;

  rex::kernel::GuestMemory *memory = REX_GUEST_MEMORY();
  if (!memory) {
    REXBD_ERROR("HostHeap::Init: no title memory");
    return false;
  }

  // The physical 64K heap is vA0000000 with host_address_offset 0.
  auto allocator = rex::kernel::GuestAllocator::Create(
      *memory, kHeapSize, kPageSize64K, /*physical=*/true, kPageSize64K, 0,
      rex::kernel::GuestPool::kTitle);
  if (!allocator) {
    REXBD_ERROR("HostHeap::Init: failed to reserve {} bytes in vA0000000: {}",
                 kHeapSize, allocator.error().GetDescription());
    return false;
  }
  s.allocator = std::move(*allocator);
  g_block_base.store(s.allocator->GetBase(), std::memory_order_relaxed);
  g_block_size.store(s.allocator->GetSize(), std::memory_order_relaxed);

  REX_PROFILE_PLOT_CONFIG("HostHeap Live Bytes", kMemory);
  REX_PROFILE_PLOT_CONFIG("HostHeap Peak Bytes", kMemory);
  REX_PROFILE_PLOT_CONFIG("HostHeap Live Allocs", kNumber);
  REX_PROFILE_PLOT_CONFIG("HostHeap OOM Count", kNumber);
  return true;
}

void HostHeap::Shutdown() {
  HeapState &s = state();
  std::lock_guard<std::mutex> lock(s.mutex);
  if (!s.allocator)
    return;
  if (s.live_count)
    REXBD_DEBUG("HostHeap::Shutdown: dropping {} live blocks", s.live_count);
  // The title memory, this block included, is gone by the time this runs.
  // The allocator object is leaked rather than destroyed.
  (void)s.allocator.release();
  s.live_count = 0;
  s.oom_logged = false;
}

void *HostHeap::Alloc(std::size_t size, std::size_t alignment) {
  REX_PROFILE_SCOPE("HostHeap::Alloc");
  HeapState &s = state();
  std::lock_guard<std::mutex> lock(s.mutex);
  if (!s.allocator) {
    REXBD_ERROR("HostHeap::Alloc before Init or after Shutdown");
    return nullptr;
  }
  if (size == 0)
    size = 1;
  if (size > kHeapSize) {
    REXBD_ERROR("HostHeap::Alloc size {} exceeds the heap", size);
    return nullptr;
  }
  // The allocator only guarantees kBlockAlignment (16), so reject larger to
  // avoid silent under-alignment.
  constexpr std::size_t kMaxAlignment =
      rex::kernel::GuestAllocator::kBlockAlignment;
  if (alignment > kMaxAlignment) {
    REXBD_ERROR("HostHeap::Alloc alignment {} > {} unsupported", alignment,
             kMaxAlignment);
    return nullptr;
  }

  void *p = s.allocator->Allocate(static_cast<u32>(size));
  if (!p) {
    if (!s.oom_logged) {
      const auto d = s.allocator->GetStats();
      REXBD_ERROR("HostHeap OOM: req {} allocated {}/{} peak {} (raise "
               "kHeapSize)",
               size, d.allocated, d.capacity, d.peak_allocated);
      s.oom_logged = true;
    }
    EmitPlotsLocked(s);
    return nullptr;
  }

  ++s.live_count;
  REX_PROFILE_ALLOC_NAMED(p, size, "HostResourceHeap");
  EmitPlotsLocked(s);
  return p;
}

void HostHeap::Free(void *host_ptr) {
  if (!host_ptr)
    return;
  REX_PROFILE_SCOPE("HostHeap::Free");
  HeapState &s = state();
  std::lock_guard<std::mutex> lock(s.mutex);
  if (!s.allocator)
    return;
  REX_PROFILE_FREE_NAMED(host_ptr, "HostResourceHeap");
  s.allocator->Free(host_ptr);
  if (s.live_count)
    --s.live_count;
  EmitPlotsLocked(s);
}

u32 HostHeap::AllocGuest(std::size_t size, std::size_t alignment) {
  void *host = Alloc(size, alignment);
  if (!host)
    return 0;
  const u32 guest_va = bd::mem::va_of(host);
  if (!guest_va)
    Free(host);
  return guest_va;
}

bool HostHeap::Contains(u32 guest_va) const {
  const u32 base = g_block_base.load(std::memory_order_relaxed);
  return guest_va - base < g_block_size.load(std::memory_order_relaxed);
}

void HostHeap::FreeGuest(u32 guest_va) {
  if (!guest_va)
    return;
  void *host = bd::mem::at<void>(guest_va);
  if (!host)
    return;
  Free(host);
}

} // namespace bd::gpu
