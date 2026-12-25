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

  // Reserve the physical block. Call once while the renderer starts, before
  // the first HostResourceHeap::Alloc. False on failure (fatal).
  bool Init();

  // Stops allocating from the block. Call once the title has unloaded and the
  // renderer is drained, before the next launch or at app shutdown. Later
  // Free and FreeGuest calls are ignored until the next Init.
  void Shutdown();

  // Constant time alloc returning a 16-byte-aligned host pointer, or nullptr on
  // exhaustion (logged once). alignment must be <= GuestAllocator::kBlockAlignment (16).
  void *Alloc(std::size_t size, std::size_t alignment);
  void Free(void *host_ptr);

  // For call sites that hand the VA to the engine. Returns a vA0000000 VA, or 0
  // on OOM.
  u32 AllocGuest(std::size_t size, std::size_t alignment);
  void FreeGuest(u32 guest_va);

  // Whether a VA lies in the block the last Init reserved. Every VA Alloc
  // returns does.
  bool Contains(u32 guest_va) const;
};

// Allocates a guest block of sizeof(T), placement-news the host object, and
// records the guest VA. The first bytes of each host struct mirror the X360 SDK
// struct so the engine reads valid Common/ReferenceCount/fetch constant bytes
// off offset 0, host fields live past the X360 prefix. FromGuest checks the
// registry to reject engine-supplied sentinel pointers (init writes a
// non-resource default into all 16 RT slots).
class HostResourceHeap {
public:
  template <typename T, typename... Args> static T *Alloc(Args &&...args) {
    static_assert(std::is_destructible_v<T>);
    constexpr u32 kAlignment = 16;
    void *host = HostHeap::Get().Alloc(sizeof(T), kAlignment);
    if (!host)
      return nullptr; // HostHeap logs OOM once
    const u32 guest = bd::mem::va_of(host);
    if (!guest) {
      HostHeap::Get().Free(host);
      return nullptr;
    }
    // Zero so the X360 header bytes the engine reads are defined before the
    // create path sets the real type bits.
    std::memset(host, 0, sizeof(T));
    auto *obj = new (host) T(std::forward<Args>(args)...);
    Register(guest, obj->type);
    return obj;
  }

  // Returns the ResourceType the VA was registered with. False on miss.
  static bool GetType(u32 guest_va, ResourceType *out_type);

  // A copy of every live object's VA and type.
  static std::vector<ResourceEntry> Entries();

  // Empties the registry without touching the objects, for after the heap
  // they lived in is gone.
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

  // Resolve a guest VA to its host struct, or nullptr if no T was Alloc'd here.
  // The range test skips the registry lock for a VA outside the block.
  // Engine-owned structs never lie in it.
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
