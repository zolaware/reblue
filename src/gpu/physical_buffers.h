/**
 * @file    gpu/physical_buffers.h
 * @brief   Host buffers for the vertex and index buffers the engine loads with
 *          a model, which bypass CreateVertexBuffer and CreateIndexBuffer.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <unordered_map>

#include <rex/types.h>
#include <rex/utility.h>

#include "gpu/d3d.h"
#include "gpu/nri_interface.h"
#include "gpu/resources.h"

namespace bd::gpu {

class PhysicalBuffers : public rex::NonCopyable {
public:
  static PhysicalBuffers &Get();

  void AddBlock(u32 base, u32 size);
  void RemoveBlock(u32 base, u32 size);

  void Register(u32 struct_va, const D3DVertexBuffer &header,
                ResourceType type, u32 base);
  GuestBuffer *Resolve(u32 va, ResourceType type);

  // Frees every physical buffer and block. Only while the GPU is idle.
  void Reset();

  static bool UploadSwapped(nri::Buffer &buffer, u64 offset, u32 guest_va,
                            u32 size, u32 element_size);

private:
  struct Geometry {
    u32 base;
    u32 size;
    ResourceType type;
    nri::IndexType indexType;

    u32 ElementSize() const;
  };

  // One entry per live XPhysical geometry block, living exactly as long as the
  // model. Each owns one host buffer plus the per-mesh views into it, keyed
  // by byte offset from the block base.
  struct Block {
    u32 base = 0;
    u32 size = 0;
    NRIPtr<nri::Buffer> buffer; // lazy, vertex and index usage
    std::unordered_map<u32, std::unique_ptr<GuestBuffer>> meshes;
  };

  PhysicalBuffers() = default;

  GuestBuffer *RegisterLocked(u32 struct_va, const D3DVertexBuffer &header,
                              ResourceType type, u32 base,
                              NRIPtr<nri::Buffer> &retired);
  Block *FindBlockLocked(u32 va);
  GuestBuffer *GetOrCreateMeshLocked(Block &block, const Geometry &geometry);
  GuestBuffer *GetOrCreateBufferLocked(const Geometry &geometry,
                                       NRIPtr<nri::Buffer> &retired);
  void AddBytesLocked(u64 bytes);

  static constexpr u64 kWatermarkStep = 128ull << 20;

  std::mutex mutex_;
  std::unordered_map<u32, std::unique_ptr<GuestBuffer>> buffers_;
  // SetIndices and SetStreamSource get the struct VA, never a
  // HostResourceHeap::Alloc'd one, so FromGuest misses. Struct address reuse
  // for a different base is unhandled.
  std::unordered_map<u32, GuestBuffer *> structs_;
  // Ordered so a draw-time base resolves by interval lookup.
  std::map<u32, Block> blocks_;
  std::atomic<u32> generation_{1};
  u64 uploadBytes_ = 0;
  // Never decreases, so steady-state churn stays quiet.
  u64 watermark_ = kWatermarkStep;
};

} // namespace bd::gpu
