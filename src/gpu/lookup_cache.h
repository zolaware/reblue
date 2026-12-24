/**
 * @file    gpu/lookup_cache.h
 * @brief   A per-thread cache of the last results of a registry lookup.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <array>

#include <rex/types.h>

namespace bd::gpu {

// Declared thread_local beside a registry that a mutex guards. The registry
// holds an atomic generation, starts it at 1 and increments it under the mutex
// each time a key loses or changes its value. A result from another generation
// is a miss.
template <typename T> class LookupCache {
public:
  // va is never 0. Null on a miss.
  T *Find(u32 va, u32 generation) const {
    const Slot &slot = slots_[Index(va)];
    return slot.va == va && slot.generation == generation ? slot.value
                                                          : nullptr;
  }

  // generation is the one the mutex guarded while value was looked up.
  void Set(u32 va, u32 generation, T *value) {
    slots_[Index(va)] = {va, generation, value};
  }

private:
  static constexpr u32 kIndexBits = 10;
  static constexpr u32 kHashMultiplier = 0x9E3779B1u;

  struct Slot {
    u32 va = 0;
    u32 generation = 0;
    T *value = nullptr;
  };

  static constexpr u32 Index(u32 va) {
    return (va * kHashMultiplier) >> (32 - kIndexBits);
  }

  std::array<Slot, 1u << kIndexBits> slots_{};
};

} // namespace bd::gpu
