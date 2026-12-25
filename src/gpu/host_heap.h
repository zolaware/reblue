/**
 * @file    gpu/host_heap.h
 * @brief   O(1) coalescing heap for the guest VA shadow structs, and the
 *          registry of the host objects in it.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 *
 * Reserves one block in the guest physical window (vA0000000, offset 0) through
 * rex::kernel::GuestAllocator, which runs a single TLSF allocator over it. Many
 * small host shadow structs fragmented the non-coalescing system heap
 * ("BaseHeap::Alloc failed to find contiguous range"), TLSF coalesces on free. Offset-0 pointers round-trip to valid
 * guest VAs and stay FromGuest-resolvable.
 */
#pragma once

#include <cstddef>
#include <cstring>
#include <new>
#include <rex/memory.h>
#include <rex/types.h>
#include <type_traits>
#include <utility>
#include <vector>

#include "core/mem.h"
#include "gpu/resources.h"

namespace bd::gpu {

class HostHeap {
public:
  static HostHeap &Get();

  // Call once while the renderer starts, before the first
  // HostResourceHeap::Alloc.
  bool Init();

  // Call once the title has unloaded and the renderer is drained. Later Free
  // and FreeGuest calls are ignored until the next Init.
  void Shutdown();

  void *Alloc(std::size_t size, std::size_t alignment);
  void Free(void *host_ptr);

  u32 AllocGuest(std::size_t size, std::size_t alignment);
  void FreeGuest(u32 guest_va);

  bool Contains(u32 guest_va) const;
};

// Each host struct starts with its X360 struct, which the engine reads.
// FromGuest tests the registry because the engine passes sentinel pointers.
class HostResourceHeap {
public:
  template <typename T, typename... Args> static T *Alloc(Args &&...args) {
    static_assert(std::is_destructible_v<T>);
    constexpr u32 kAlignment = 16;
    void *host = HostHeap::Get().Alloc(sizeof(T), kAlignment);
    if (!host)
      return nullptr;
    const u32 guest = bd::mem::va_of(host);
    if (!guest) {
      HostHeap::Get().Free(host);
      return nullptr;
    }
    // Defines the X360 header bytes the engine reads.
    std::memset(host, 0, sizeof(T));
    auto *obj = new (host) T(std::forward<Args>(args)...);
    Register(guest, obj->type);
    return obj;
  }

  static bool GetType(u32 guest_va, ResourceType *out_type);

  static std::vector<ResourceEntry> Entries();

  // For after the heap the objects lived in is gone.
  static void Reset();

  template <typename T> static void Free(T *host_ptr) {
    if (!host_ptr)
      return;
    const u32 guest = bd::mem::va_of(host_ptr);
    if (!guest)
      return;
    Unregister(guest);
    host_ptr->~T();
    HostHeap::Get().Free(host_ptr);
  }

  // The range test skips the registry lock for engine structs, which never lie
  // in the block.
  template <typename T> static T *FromGuest(u32 guest_va) {
    ResourceType type;
    if (!guest_va || !HostHeap::Get().Contains(guest_va) ||
        !GetType(guest_va, &type) || !Holds<T>(type))
      return nullptr;
    return bd::mem::at<T>(guest_va);
  }

  template <typename T> static u32 ToGuest(T *host_ptr) {
    if (!host_ptr)
      return 0;
    return bd::mem::va_of(host_ptr);
  }

private:
  template <typename T> static constexpr bool Holds(ResourceType type) {
    if constexpr (std::is_same_v<T, GuestTexture>) {
      return IsTexture(type);
    } else if constexpr (std::is_same_v<T, GuestBuffer>) {
      return type == ResourceType::VertexBuffer ||
             type == ResourceType::IndexBuffer;
    } else if constexpr (std::is_same_v<T, GuestShader>) {
      return type == ResourceType::VertexShader ||
             type == ResourceType::PixelShader;
    } else {
      static_assert(std::is_same_v<T, GuestVertexDeclaration>);
      return type == ResourceType::VertexDeclaration;
    }
  }

  static void Register(u32 guest_va, ResourceType type);
  static void Unregister(u32 guest_va);
};

} // namespace bd::gpu
