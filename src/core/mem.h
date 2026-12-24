/**
 * @file    core/mem.h
 * @brief   The Xbox 360 address space accessor.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause - see LICENSE
 *
 * A raw membase+va cast skips the 0xE0-heap 0x1000-byte compensation that
 * TranslateVirtual applies. bd::mem is the one spelling that always routes
 * through it.
 */
#pragma once

#include <atomic>
#include <cstddef>
#include <optional>
#include <string>
#include <type_traits>

#include <rex/kernel/guest_memory.h>
#include <rex/kernel/memory_view.h>
#include <rex/kernel/title_runtime.h>
#include <rex/kernel/types/memory.h>
#include <rex/memory/mapped_ptr.h>
#include <rex/types.h>

namespace rex::kernel {
class GuestMemory;
} // namespace rex::kernel

namespace bd {

// rex/types.h exports be_u32 etc globally but not the be<> template itself.
template <typename T> using be = rex::BE<T>;

namespace mem {

std::optional<rex::kernel::MemoryView> view();

// The host base of the title's memory, null while no title is attached. The
// unchecked accessors read it on every access, where view() costs an SDK call.
inline std::atomic<u8 *> g_membase{nullptr};

// From the title's launch to its unload, while its memory is mapped.
void AttachTitle(rex::kernel::TitleRuntime &title);
void DetachTitle();

// System heap blocks, which the title never allocates from. Zero on failure.
u32 SystemAlloc(u32 size, u32 alignment);
void SystemFree(u32 address);
void Zero(u32 address, u32 length);

// Engine thread. The title CRT heap, which the game's own free() returns to.
// TitleAlloc is zero when the heap gives no memory. TitleFree takes a block
// from TitleAlloc or from the game's malloc.
u32 TitleAlloc(u32 bytes);
void TitleFree(u32 address);

// T is the type as stored in memory, a be<> scalar for byte-swapped fields.
// at() swaps nothing itself. Null when no title is attached or va is 0.
template <typename T> inline T *at(u32 va) {
  u8 *base = g_membase.load(std::memory_order_relaxed);
  if (!base || !va)
    return nullptr;
  return rex::memory::GuestPtr<T *>(base, va);
}

// The address of a host pointer inside the address space. Zero when host is
// null or no title is attached.
inline u32 va_of(const void *host) {
  const u8 *base = g_membase.load(std::memory_order_relaxed);
  return base ? rex::memory::HostPtrToGuest(base, host) : 0;
}

// Scalar read through be<T>, so multi-byte types come back host-order.
template <typename T> inline T load(u32 va, T fallback = T{}) {
  auto *p = at<be<T>>(va);
  return p ? static_cast<T>(*p) : fallback;
}

template <typename T> inline bool store(u32 va, T value) {
  auto *p = at<be<T>>(va);
  if (!p)
    return false;
  *p = value;
  return true;
}

// Most bytes a guest C string read copies out, MAX_PATH.
inline constexpr size_t kMaxCStringBytes = 260;

// A guest C string copied out, empty when va is 0 or unreadable. The copy ends
// at max_length bytes, at the terminator, or where readable memory ends.
inline std::string cstr(u32 va, size_t max_length = kMaxCStringBytes) {
  const std::optional<rex::kernel::MemoryView> v = view();
  if (!v)
    return {};
  const auto text = v->TryGetCString(va, max_length);
  return text ? std::string(*text) : std::string();
}

// ---- checked accessors ----
//
// at() translates any address, since TranslateVirtual never fails, so a freed
// and reused pointer in a chain resolves to a host address and faults on read.
// The try_ forms return null or the fallback unless the address is non-null,
// aligned for T and inside a committed readable heap. Use them for pointer
// chains read off the guest thread.

template <typename T> inline T *try_at(u32 va) {
  const std::optional<rex::kernel::MemoryView> v = view();
  return v ? v->template TryTranslateVirtual<T *>(va) : nullptr;
}

// The SDK accepts any alignment, and a misaligned guest pointer is a stale one.
template <typename T> inline T try_load(u32 va, T fallback = T{}) {
  if (va % alignof(be<T>) != 0)
    return fallback;
  return REX_GUEST_LOAD(T, va, fallback);
}

template <typename T> inline bool try_store(u32 va, T value) {
  const std::optional<rex::kernel::MemoryView> v = view();
  return v && va % alignof(be<T>) == 0 && v->template TryStore<T>(va, value);
}

// True when the title could read every byte of the range. The check for a
// whole object, where try_at validates one address.
inline bool readable(u32 va, u32 bytes) {
  rex::kernel::GuestMemory *m = REX_GUEST_MEMORY();
  return m && m->GetReadOnlySpan(va, bytes).has_value();
}

// Separate from try_load(base + off) for the null base guard: a null base would
// otherwise read the offset as an address.
template <typename T> inline T try_field(u32 base, u32 off, T fallback = T{}) {
  return base ? try_load<T>(base + off, fallback) : fallback;
}

// ---- globals and vectors ----
//
// The checked forms validate the page, so they suit any thread and any pointer
// that may be stale. The fast forms skip validation, for a global the guest
// thread already reads unchecked. All of them give the fallback or false when
// the guest address space is not up.

template <typename T, u32 Address>
inline T global_load(rex::kernel::GuestGlobal<rex::BE<T>, Address> global,
                     T fallback = T{}) {
  const rex::BE<T> *value = global.TryGetHost();
  return value ? static_cast<T>(*value) : fallback;
}

template <typename T, u32 Address>
inline bool global_store(rex::kernel::GuestGlobal<rex::BE<T>, Address> global,
                         T value) {
  rex::BE<T> *slot = global.TryGetHost();
  if (!slot)
    return false;
  *slot = value;
  return true;
}

template <typename T, u32 Address>
inline T global_load_fast(rex::kernel::GuestGlobal<rex::BE<T>, Address>,
                          T fallback = T{}) {
  return load<T>(Address, fallback);
}

template <typename T, u32 Address>
inline bool
global_store_fast(rex::kernel::GuestGlobal<rex::BE<T>, Address>, T value) {
  return store<T>(Address, value);
}

// Element index of a guest vector of scalars in host order. The fallback comes
// back past the end, for a null vector, and when the element is unreadable.
template <typename T, rex::kernel::GuestStdVectorLayout L>
inline T vec_at(const rex::kernel::GuestStdVector<T, L> &vec, size_t index,
                T fallback = T{}) {
  const std::optional<rex::kernel::MemoryView> v = view();
  return v ? vec.TryGet(index, *v).value_or(fallback) : fallback;
}

} // namespace mem
} // namespace bd
