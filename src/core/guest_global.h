/**
 * @file    core/guest_global.h
 * @brief   Reads and writes of scalar guest globals and reads of guest vector
 *          elements, for any thread.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <cstddef>
#include <optional>

#include <rex/kernel/types/memory.h>
#include <rex/kernel/memory_view.h>
#include <rex/types.h>

#include "core/memory_helpers.h"

namespace bd::mem {

// The checked forms validate the page, so they suit any thread and any pointer
// that may be stale. The fast forms skip validation, for a global the guest
// thread already reads unchecked. All of them give the fallback or false when
// the guest address space is not up.

template <typename T, u32 Address>
inline T global_load(rex::kernel::GuestGlobal<rex::BE<T>, Address> global,
                     T fallback = T{}) {
  const auto v = view();
  const rex::BE<T> *value = v ? global.TryGetHost(*v) : nullptr;
  return value ? static_cast<T>(*value) : fallback;
}

// A struct or array global, or null when its page is unreadable.
template <typename T, u32 Address>
inline T *try_global(rex::kernel::GuestGlobal<T, Address> global) {
  const auto v = view();
  return v ? global.TryGetHost(*v) : nullptr;
}

template <typename T, u32 Address>
inline bool global_store(rex::kernel::GuestGlobal<rex::BE<T>, Address> global,
                         T value) {
  const auto v = view();
  rex::BE<T> *slot = v ? global.TryGetHost(*v) : nullptr;
  if (!slot)
    return false;
  *slot = value;
  return true;
}

template <typename T, u32 Address>
inline T global_load_fast(rex::kernel::GuestGlobal<rex::BE<T>, Address> global,
                          T fallback = T{}) {
  const auto v = view();
  return v ? static_cast<T>(*global.GetHost(*v)) : fallback;
}

template <typename T, u32 Address>
inline bool global_store_fast(rex::kernel::GuestGlobal<rex::BE<T>, Address> global,
                              T value) {
  const auto v = view();
  if (!v)
    return false;
  *global.GetHost(*v) = value;
  return true;
}

// Element index of a guest vector of scalars in host order. The fallback comes
// back past the end, for a null vector, and when the element is unreadable.
template <typename T, rex::kernel::GuestStdVectorLayout L>
inline T vec_at(const rex::kernel::GuestStdVector<T, L> &vec, size_t index,
                T fallback = T{}) {
  const std::optional<rex::kernel::MemoryView> v = view();
  return v ? vec.TryGet(index, *v).value_or(fallback) : fallback;
}

} // namespace bd::mem
