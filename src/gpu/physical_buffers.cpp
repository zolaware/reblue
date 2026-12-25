/**
 * @file    gpu/physical_buffers.cpp
 * @brief   Real geometry bypasses D3DDevice_CreateVertexBuffer. The
 *          XGOffsetResourceAddress hook registers the engine's physical vertex
 *          and index buffers, so the registry keys host GuestBuffers by struct
 *          VA for SetStreamSource and SetIndices to resolve.
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "gpu/physical_buffers.h"

#include <algorithm>
#include <iterator>
#include <utility>
#include <vector>

#include <rex/memory/endian.h>
#include <rex/ppc/hook.h>

#include "core/logging.h"
#include "core/mem.h"
#include "gpu/device.h"
#include "gpu/host_heap.h"
#include "gpu/lookup_cache.h"

REX_IMPORT(__imp__XGOffsetResourceAddress, OriginalXGOffsetResourceAddress,
           void(u32, u32));

// Block mirroring: one host buffer per model load (XPhysical) block with
// each mesh bound as an offset view, collapsing a model's thousands of tiny
// VB/IB allocations into one buffer. Physical buffers outside any block
// (UI/effects) keep the per-buffer path.

namespace bd::gpu {

namespace {

thread_local LookupCache<GuestBuffer> t_structCache;

// Takes s.mutex, so the caller must not hold the registry mutex.
void RetireBuffer(NRIPtr<nri::Buffer> buffer) {
  Video::ScrubBufferBindings(buffer.get());
  Video::ParkBufferUntilFence(std::move(buffer));
}

} // namespace

PhysicalBuffers &PhysicalBuffers::Get() {
  static PhysicalBuffers &buffers = *new PhysicalBuffers();
  return buffers;
}

u32 PhysicalBuffers::Geometry::ElementSize() const {
  return type == ResourceType::IndexBuffer &&
                 indexType == nri::IndexType::UINT16
             ? 2u
             : 4u;
}

void PhysicalBuffers::AddBytesLocked(u64 bytes) {
  uploadBytes_ += bytes;
  if (uploadBytes_ <= watermark_)
    return;
  watermark_ = (uploadBytes_ / kWatermarkStep + 1) * kWatermarkStep;
  REXBD_WARN("Physical geometry uses {} MiB", uploadBytes_ >> 20);
}

void PhysicalBuffers::AddBlock(u32 base, u32 size) {
  std::lock_guard lock(mutex_);
  Block &block = blocks_[base];
  block.base = base;
  block.size = size;
}

// The engine frees a model's whole VB/IB block at once, so the host mirrors
// must go with it or the UPLOAD heap grows without bound. Serialized against
// the render thread's draw-time lookups by the BD DrawStart/DrawEnd handshake.
// The guest block memory is the engine's, freed by the following
// XPhysicalFree.
void PhysicalBuffers::RemoveBlock(u32 base, u32 size) {
  if (!base || !size)
    return;
  const auto inBlock = [&](u32 va) { return va >= base && va < base + size; };
  std::vector<NRIPtr<nri::Buffer>> retired;
  {
    std::lock_guard lock(mutex_);
    // Exact base: the destroy hook passes the same obj+0x18 the build hook
    // registered.
    const auto block = blocks_.find(base);
    const nri::Buffer *block_buffer =
        block != blocks_.end() ? block->second.buffer.get() : nullptr;
    std::erase_if(structs_, [&](const auto &entry) {
      const GuestBuffer &buffer = *entry.second;
      return buffer.blockBuffer ? buffer.blockBuffer == block_buffer
                                : inBlock(buffer.guestMirrorVa);
    });

    u64 freed_bytes = 0;
    std::erase_if(buffers_, [&](auto &entry) {
      if (!inBlock(entry.first))
        return false;
      freed_bytes += entry.second->dataSize;
      retired.push_back(std::move(entry.second->buffer));
      return true;
    });
    if (block != blocks_.end()) {
      if (block_buffer) {
        freed_bytes += block->second.size;
        retired.push_back(std::move(block->second.buffer));
      }
      blocks_.erase(block);
    }

    generation_.fetch_add(1, std::memory_order_release);
    uploadBytes_ -= std::min(uploadBytes_, freed_bytes);
  }
  for (NRIPtr<nri::Buffer> &buffer : retired)
    RetireBuffer(std::move(buffer));
}

PhysicalBuffers::Block *PhysicalBuffers::FindBlockLocked(u32 va) {
  auto it = blocks_.upper_bound(va);
  if (it == blocks_.begin())
    return nullptr;
  Block &block = std::prev(it)->second;
  return va - block.base < block.size ? &block : nullptr;
}

// Null on any failure, so the caller falls back to the per-buffer path. A
// cached mesh is already byte-swapped.
GuestBuffer *PhysicalBuffers::GetOrCreateMeshLocked(Block &block,
                                                    const Geometry &geometry) {
  const u32 offset = geometry.base - block.base;
  if (geometry.size > block.size - offset) {
    REXBD_WARN("Block mesh [{:#010x}+{:#x}] outside block [{:#010x}+{:#x}]",
               geometry.base, geometry.size, block.base, block.size);
    return nullptr;
  }
  if (auto it = block.meshes.find(offset); it != block.meshes.end()) {
    it->second->indexType = geometry.indexType;
    return it->second.get();
  }
  if (!Video::HostDevice())
    return nullptr;
  if (!block.buffer) {
    block.buffer = CreateHostBuffer(
        {.size = block.size,
         .usage = nri::BufferUsageBits::VERTEX | nri::BufferUsageBits::INDEX},
        GeometryMemory(GeometryClass::Static), "physical-block");
    if (!block.buffer)
      return nullptr;
    AddBytesLocked(block.size);
  }
  UploadSwapped(*block.buffer, offset, geometry.base, geometry.size,
                geometry.ElementSize());

  auto mesh = std::make_unique<GuestBuffer>(geometry.type);
  mesh->blockBuffer = block.buffer.get();
  mesh->blockOffset = offset;
  // The base so a read-only Lock returns base+off and reads the pristine
  // guest bytes. A mirror lock wants guest data, not the swapped host copy.
  mesh->guestMirrorVa = geometry.base;
  mesh->dataSize = geometry.size;
  mesh->indexType = geometry.indexType;
  return (block.meshes[offset] = std::move(mesh)).get();
}

GuestBuffer *
PhysicalBuffers::GetOrCreateBufferLocked(const Geometry &geometry,
                                         NRIPtr<nri::Buffer> &retired) {
  auto it = buffers_.find(geometry.base);
  if (it != buffers_.end() && it->second->dataSize == geometry.size &&
      it->second->type == geometry.type) {
    it->second->indexType = geometry.indexType;
    return it->second.get();
  }

  const bool is_index = geometry.type == ResourceType::IndexBuffer;
  auto fresh = CreateHostBuffer(
      {.size = geometry.size,
       .usage = is_index ? nri::BufferUsageBits::INDEX
                         : nri::BufferUsageBits::VERTEX},
      GeometryMemory(GeometryClass::Static),
      is_index ? "physical-ib" : "physical-vb");
  if (fresh && !UploadSwapped(*fresh, 0, geometry.base, geometry.size,
                              geometry.ElementSize()))
    fresh.reset();

  if (it == buffers_.end()) {
    if (!fresh)
      return nullptr;
    it = buffers_
             .emplace(geometry.base,
                      std::make_unique<GuestBuffer>(geometry.type))
             .first;
  }
  GuestBuffer &buffer = *it->second;
  buffer.indexType = geometry.indexType;
  if (!fresh) {
    REXBD_WARN("Serving the stale physical buffer at {:#010x}", geometry.base);
    return &buffer;
  }
  uploadBytes_ -= std::min<u64>(uploadBytes_, buffer.dataSize);
  AddBytesLocked(geometry.size);
  retired = std::move(buffer.buffer);
  buffer.buffer = std::move(fresh);
  buffer.type = geometry.type;
  buffer.guestMirrorVa = geometry.base;
  buffer.dataSize = geometry.size;
  return &buffer;
}

GuestBuffer *PhysicalBuffers::RegisterLocked(u32 struct_va,
                                             const D3DVertexBuffer &header,
                                             ResourceType type, u32 base,
                                             NRIPtr<nri::Buffer> &retired) {
  const bool is_index = type == ResourceType::IndexBuffer;
  const bool wide =
      is_index && (u32(header.resource.Common) & 0x80000000u) != 0;
  const Geometry geometry{
      .base = base,
      .size = header.ByteSize(is_index ? D3DResourceType::kIndexBuffer
                                       : D3DResourceType::kVertexBuffer),
      .type = type,
      .indexType = wide ? nri::IndexType::UINT32 : nri::IndexType::UINT16};
  if (!geometry.base || !geometry.size)
    return nullptr;

  GuestBuffer *buffer = nullptr;
  if (Block *block = FindBlockLocked(base))
    buffer = GetOrCreateMeshLocked(*block, geometry);
  if (!buffer)
    buffer = GetOrCreateBufferLocked(geometry, retired);
  if (!buffer)
    return nullptr;

  auto [it, added] = structs_.try_emplace(struct_va, buffer);
  if (!added && it->second != buffer) {
    it->second = buffer;
    generation_.fetch_add(1, std::memory_order_release);
  }
  return buffer;
}

void PhysicalBuffers::Register(u32 struct_va, const D3DVertexBuffer &header,
                               ResourceType type, u32 base) {
  NRIPtr<nri::Buffer> retired;
  {
    std::lock_guard lock(mutex_);
    RegisterLocked(struct_va, header, type, base, retired);
  }
  RetireBuffer(std::move(retired));
}

GuestBuffer *PhysicalBuffers::Resolve(u32 va, ResourceType type) {
  if (!va)
    return nullptr;
  if (auto *buffer = HostResourceHeap::FromGuest<GuestBuffer>(va))
    return buffer;
  if (auto *cached =
          t_structCache.Find(va, generation_.load(std::memory_order_acquire)))
    return cached;
  NRIPtr<nri::Buffer> retired;
  GuestBuffer *buffer = nullptr;
  {
    std::lock_guard lock(mutex_);
    if (auto it = structs_.find(va); it != structs_.end()) {
      buffer = it->second;
    } else if (const auto *header = bd::mem::at<const D3DVertexBuffer>(va)) {
      const D3DResourceType d3d_type = type == ResourceType::IndexBuffer
                                           ? D3DResourceType::kIndexBuffer
                                           : D3DResourceType::kVertexBuffer;
      buffer = RegisterLocked(va, *header, type, header->BaseAddress(d3d_type),
                              retired);
    }
    if (buffer)
      t_structCache.Set(va, generation_.load(std::memory_order_relaxed),
                        buffer);
  }
  RetireBuffer(std::move(retired));
  return buffer;
}

// 16-bit indices swap per index. Vertex data swaps per dword and the shader
// undoes the pair order (decodeVertexInput).
bool PhysicalBuffers::UploadSwapped(nri::Buffer &buffer, u64 offset,
                                    u32 guest_va, u32 size, u32 element_size) {
  const auto *src = bd::mem::at<const u8>(guest_va);
  if (!src) {
    REXBD_WARN("UploadSwapped: {:#010x} did not translate", guest_va);
    return false;
  }
  const auto &nri = NRIInterface::Get();
  void *mapped = nri.MapBuffer(buffer, offset, size);
  if (!mapped) {
    REXBD_ERROR("UploadSwapped: map failed ({:#010x}, size={})", guest_va,
                size);
    return false;
  }
  if (element_size == 2) {
    rex::memory::copy_and_swap<u16>(static_cast<u16 *>(mapped),
                                    reinterpret_cast<const u16 *>(src),
                                    size / 2);
  } else {
    rex::memory::copy_and_swap<u32>(static_cast<u32 *>(mapped),
                                    reinterpret_cast<const u32 *>(src),
                                    size / 4);
  }
  nri.UnmapBuffer(buffer);
  return true;
}

void PhysicalBuffers::Reset() {
  std::lock_guard lock(mutex_);
  structs_.clear();
  buffers_.clear();
  blocks_.clear();
  generation_.fetch_add(1, std::memory_order_release);
  uploadBytes_ = 0;
}

namespace {

// The engine hands every physical vertex and index buffer here once its data
// sits in the geometry block. The base is patched the way the original does, by
// the Common type bits and not through D3DResource_GetType, which the host
// answers with 0 for these structs. Nothing else calls this function.
void XGOffsetResourceAddress_hook(u32 resource, u32 base) {
  auto *header = bd::mem::at<D3DVertexBuffer>(resource);
  if (!header) {
    OriginalXGOffsetResourceAddress(resource, base);
    return;
  }
  const auto type =
      static_cast<D3DResourceType>(u32(header->resource.Common) & 0xFu);
  const u32 fetch_lo = header->FetchLo;
  if (type == D3DResourceType::kVertexBuffer) {
    header->FetchLo = (((fetch_lo & ~3u) + base) & ~3u) | (fetch_lo & 3u);
    PhysicalBuffers::Get().Register(resource, *header,
                                    ResourceType::VertexBuffer, base);
  } else if (type == D3DResourceType::kIndexBuffer) {
    header->FetchLo = fetch_lo + base;
    PhysicalBuffers::Get().Register(resource, *header,
                                    ResourceType::IndexBuffer, base);
  } else {
    OriginalXGOffsetResourceAddress(resource, base);
  }
}

} // namespace

} // namespace bd::gpu

REX_HOOK(XGOffsetResourceAddress, bd::gpu::XGOffsetResourceAddress_hook);
