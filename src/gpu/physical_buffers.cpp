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

#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <utility>
#include <vector>

#include <rex/memory/endian.h>
#include <rex/ppc/hook.h>
#include <rex/ppc/midasm.h>
#include <rex/types.h>

#include "core/logging.h"
#include "core/mem.h"
#include "gpu/d3d.h"
#include "gpu/device.h"
#include "gpu/lookup_cache.h"
#include "gpu/nri_interface.h"

REX_IMPORT(__imp__XGOffsetResourceAddress, OriginalXGOffsetResourceAddress,
           void(u32, u32));

// Block mirroring: one host buffer per model load (XPhysical) block with
// each mesh bound as an offset view, collapsing a model's thousands of tiny
// VB/IB allocations into one buffer. Physical buffers outside any block
// (UI/effects) keep the per-buffer path.

namespace bd::gpu {

namespace {

struct PhysicalBufferRecord {
  std::unique_ptr<bd::gpu::GuestBuffer> buffer;
};

std::mutex g_physicalBuffersMutex;
std::unordered_map<u32, PhysicalBufferRecord> g_physicalBuffers;
// Bridges struct VA -> GuestBuffer owned by g_physicalBuffers. SetIndices and
// SetStreamSource get the struct VA, never a HostResourceHeap::Alloc'd one, so
// FromGuest misses. Struct address reuse for a different base_va is unhandled.
std::unordered_map<u32, bd::gpu::GuestBuffer *> g_physicalBufferStructs;
std::atomic<u32> g_bufferStructGeneration{1};
thread_local LookupCache<bd::gpu::GuestBuffer> t_bufferStructCache;

// Caller holds g_physicalBuffersMutex.
void SetBufferStructLocked(u32 struct_va, bd::gpu::GuestBuffer *buf) {
  auto [it, added] = g_physicalBufferStructs.try_emplace(struct_va, buf);
  if (added || it->second == buf)
    return;
  it->second = buf;
  g_bufferStructGeneration.fetch_add(1, std::memory_order_release);
}

// Parked rather than freed inline: a prior frame's command list may still
// reference them. DrainBufferGraveyard frees them post-fence.
std::vector<bd::gpu::NRIPtr<nri::Buffer>>
    g_physicalBufferGraveyard[bd::gpu::kNumFrames];

// One entry per live XPhysical geometry block, living exactly as long as the
// model. Each owns one host buffer plus the per-mesh views into it, keyed
// by byte offset from the block base. Ordered so a draw-time base_va resolves
// by interval lookup. Guarded by g_physicalBuffersMutex.
struct PhysicalBlock {
  u32 base = 0;
  u32 size = 0;
  bd::gpu::NRIPtr<nri::Buffer> buffer; // lazy, vertex and index usage
  std::unordered_map<u32, std::unique_ptr<bd::gpu::GuestBuffer>> meshes;
};
std::map<u32 /*block base*/, PhysicalBlock> g_physicalBlocks;

// Live host geometry buffers owned by g_physicalBuffers, both guarded by
// g_physicalBuffersMutex. Tracked so UPLOAD heap growth is visible.
u32 g_physLiveCount = 0;
u64 g_physUploadBytes = 0;
// A runaway must show in the log as a rising plateau, not just as a later
// out-of-memory crash. Never decreases, so steady-state churn stays quiet.
constexpr u64 kPhysUploadWatermarkStep = 128ull << 20;
u64 g_physUploadWatermark = kPhysUploadWatermarkStep;

// Caller holds g_physicalBuffersMutex. Logs once per 128 MiB past the peak.
void NotePhysicalGrowth() {
  if (g_physUploadBytes <= g_physUploadWatermark)
    return;
  g_physUploadWatermark = ((g_physUploadBytes / kPhysUploadWatermarkStep) + 1) *
                          kPhysUploadWatermarkStep;
  REXBD_WARN("Physical geometry footprint high-water: {} MiB across {} buffers",
          g_physUploadBytes >> 20, g_physLiveCount);
}

nri::IndexType DecodeIndexType(u32 common) {
  return (common & 0x80000000u) != 0 ? nri::IndexType::UINT32
                                     : nri::IndexType::UINT16;
}

// INDEX16 swaps per index, everything else per dword. See SwapCopy.
u32 ElementSize(bd::gpu::ResourceType rtype, nri::IndexType index_type) {
  return rtype == bd::gpu::ResourceType::IndexBuffer &&
                 index_type == nri::IndexType::UINT16
             ? 2u
             : 4u;
}

// nullptr on failure. Callers serve the stale buffer on a refresh and skip a
// first create.
bd::gpu::NRIPtr<nri::Buffer> CreatePhysicalHostBuffer(u32 base_va, u32 size,
                                                      bool is_index,
                                                      u32 element_size) {
  auto buffer = bd::gpu::CreateHostBuffer(
      {.size = size,
       .usage = is_index ? nri::BufferUsageBits::INDEX
                         : nri::BufferUsageBits::VERTEX},
      bd::gpu::GeometryMemory(bd::gpu::GeometryClass::Static),
      is_index ? "physical-ib" : "physical-vb");
  if (!buffer) {
    REXBD_ERROR(
        "CreatePhysicalHostBuffer: failed (size={}, {}), live={} uploadMiB={}",
        size, is_index ? "index" : "vertex", g_physLiveCount,
        g_physUploadBytes >> 20);
    return nullptr;
  }
  const auto *src8 = bd::mem::at<const u8>(base_va);
  if (!src8) {
    REXBD_WARN("CreatePhysicalHostBuffer: base_va 0x{:08X} did not translate",
            base_va);
    return nullptr;
  }
  const auto &nri = bd::gpu::NRIInterface::Get();
  void *mapped = nri.MapBuffer(*buffer, 0, nri::WHOLE_SIZE);
  if (!mapped) {
    REXBD_ERROR("CreatePhysicalHostBuffer: map failed (size={})", size);
    return nullptr;
  }
  bd::gpu::SwapCopy(mapped, src8, size, element_size);
  nri.UnmapBuffer(*buffer);
  return buffer;
}

bd::gpu::GuestBuffer *RegisterPhysicalBufferOnce(u32 base_va, u32 size,
                                                 bd::gpu::ResourceType rtype,
                                                 nri::IndexType index_type) {
  if (!base_va || !size)
    return nullptr;
  std::lock_guard lock(g_physicalBuffersMutex);
  if (!bd::gpu::Video::HostDevice()) {
    REXBD_ERROR_FIRST(8, "RegisterPhysicalBufferOnce: HostDevice null (base_va {:#010x})",
                      base_va);
    return nullptr;
  }
  const bool is_index = (rtype == bd::gpu::ResourceType::IndexBuffer);
  const u32 element_size = ElementSize(rtype, index_type);

  auto it = g_physicalBuffers.find(base_va);
  if (it != g_physicalBuffers.end()) {
    auto *cached = it->second.buffer.get();
    if (cached->dataSize == size && cached->type == rtype) {
      cached->indexType = index_type;
      return cached; // the same mesh is still at this address
    }

    auto fresh = CreatePhysicalHostBuffer(base_va, size, is_index, element_size);
    if (!fresh) {
      REXBD_WARN("RegisterPhysicalBufferOnce: refresh failed for base_va {:#010x} "
              "(size {}), serving stale buffer",
              base_va, size);
      cached->indexType = index_type;
      return cached; // keep stale rather than crash
    }
    g_physicalBufferGraveyard[bd::gpu::Video::RetireSlot("physical buffer")]
        .push_back(std::move(cached->buffer));
    g_physUploadBytes += size;
    g_physUploadBytes -= cached->dataSize;
    cached->buffer = std::move(fresh);
    cached->dataSize = size;
    cached->type = rtype;
    cached->guestMirrorVa = base_va;
    cached->indexType = index_type;
    return cached;
  }

  auto host_buffer =
      CreatePhysicalHostBuffer(base_va, size, is_index, element_size);
  if (!host_buffer)
    return nullptr;

  auto guest_buffer = std::make_unique<bd::gpu::GuestBuffer>(rtype);
  guest_buffer->buffer = std::move(host_buffer);
  guest_buffer->guestMirrorVa = base_va;
  guest_buffer->dataSize = size;
  guest_buffer->indexType = index_type;

  bd::gpu::GuestBuffer *raw = guest_buffer.get();
  g_physicalBuffers[base_va] = PhysicalBufferRecord{std::move(guest_buffer)};
  ++g_physLiveCount;
  g_physUploadBytes += size;
  NotePhysicalGrowth();
  return raw;
}

// Overwriting a prior entry is intended: the engine reuses a struct slot when
// meshes are reloaded.
void RememberBufferStruct(u32 struct_va, bd::gpu::GuestBuffer *buf) {
  if (!struct_va || !buf)
    return;
  std::lock_guard lock(g_physicalBuffersMutex);
  SetBufferStructLocked(struct_va, buf);
}

// --- Block helpers. All require the caller to hold g_physicalBuffersMutex. ---

// The block whose [base, base+size) contains base_va, or null.
PhysicalBlock *FindBlockForBaseLocked(u32 base_va) {
  if (g_physicalBlocks.empty())
    return nullptr;
  // First block with base > base_va.
  auto it = g_physicalBlocks.upper_bound(base_va);
  if (it == g_physicalBlocks.begin())
    return nullptr;
  --it; // greatest base <= base_va
  PhysicalBlock &a = it->second;
  if (base_va < a.base || base_va >= a.base + a.size)
    return nullptr;
  return &a;
}

// bswap16 per index for INDEX16, else bswap32 per dword. The source is the
// pristine guest big-endian block, so re-running rewrites the same bytes
// rather than swapping in place. The block buffer must already exist.
void SwapBlockRegionLocked(PhysicalBlock &a, u32 offset, u32 size,
                           u32 element_size) {
  const auto *src8 = bd::mem::at<const u8>(a.base + offset);
  if (!src8) {
    REXBD_WARN("Block swap: base {:#010x}+{:#x} did not translate", a.base,
            offset);
    return;
  }
  const auto &nri = bd::gpu::NRIInterface::Get();
  void *mapped = nri.MapBuffer(*a.buffer, offset, size);
  if (!mapped) {
    REXBD_ERROR("Block swap: map failed (block {:#010x})", a.base);
    return;
  }
  bd::gpu::SwapCopy(mapped, src8, size, element_size);
  nri.UnmapBuffer(*a.buffer);
}

// Creates the block host buffer on first use, VERTEX|INDEX so one resource
// serves both binds. Null on any failure, so the caller falls back to the
// per-buffer path. A cached mesh is already byte-swapped.
bd::gpu::GuestBuffer *GetOrCreateBlockMeshLocked(PhysicalBlock &a, u32 base_va,
                                                 u32 size,
                                                 bd::gpu::ResourceType rtype,
                                                 nri::IndexType index_type) {
  if (base_va < a.base)
    return nullptr;
  const u32 offset = base_va - a.base;
  if (offset > a.size || size > a.size - offset) {
    REXBD_WARN("Block mesh [{:#010x}+{:#x}] outside block [{:#010x}+{:#x}]",
            base_va, size, a.base, a.size);
    return nullptr;
  }
  if (auto it = a.meshes.find(offset); it != a.meshes.end()) {
    bd::gpu::GuestBuffer *gb = it->second.get();
    gb->indexType = index_type;
    return gb;
  }
  if (!bd::gpu::Video::HostDevice())
    return nullptr;
  if (!a.buffer) {
    a.buffer = bd::gpu::CreateHostBuffer(
        {.size = a.size,
         .usage = nri::BufferUsageBits::VERTEX | nri::BufferUsageBits::INDEX},
        bd::gpu::GeometryMemory(bd::gpu::GeometryClass::Static),
        "physical-block");
    if (!a.buffer) {
      REXBD_ERROR("Block buffer create failed (block {:#010x}, {} KiB)", a.base,
               a.size >> 10);
      return nullptr;
    }
    g_physUploadBytes += a.size;
    ++g_physLiveCount;
    NotePhysicalGrowth();
  }
  SwapBlockRegionLocked(a, offset, size, ElementSize(rtype, index_type));

  auto gb = std::make_unique<bd::gpu::GuestBuffer>(rtype);
  gb->blockBuffer = a.buffer.get();
  gb->blockOffset = offset;
  // base_va so a read-only Lock returns base_va+off and reads the pristine
  // guest bytes. A mirror lock wants guest data, not the swapped host copy.
  gb->guestMirrorVa = base_va;
  gb->ownsMirror = false;
  gb->dataSize = size;
  gb->indexType = index_type;
  bd::gpu::GuestBuffer *raw = gb.get();
  a.meshes[offset] = std::move(gb);
  return raw;
}

// Also registers the view in the struct VA index, so draw and lock resolution
// are unchanged. Null when base_va is in no known block.
bd::gpu::GuestBuffer *TryRegisterBlockMesh(u32 struct_va, u32 base_va, u32 size,
                                           bd::gpu::ResourceType rtype,
                                           nri::IndexType index_type) {
  if (!base_va || !size)
    return nullptr;
  std::lock_guard lock(g_physicalBuffersMutex);
  PhysicalBlock *a = FindBlockForBaseLocked(base_va);
  if (!a)
    return nullptr;
  bd::gpu::GuestBuffer *view =
      GetOrCreateBlockMeshLocked(*a, base_va, size, rtype, index_type);
  if (!view)
    return nullptr;
  if (struct_va)
    SetBufferStructLocked(struct_va, view);
  return view;
}

// Every physical VB/IB creation site takes this route: block fast path first,
// then the per-buffer registry plus the struct VA bridge.
bd::gpu::GuestBuffer *RegisterPhysicalGeometry(u32 struct_va, u32 base_va,
                                               u32 size,
                                               bd::gpu::ResourceType rtype,
                                               nri::IndexType index_type) {
  if (auto *view =
          TryRegisterBlockMesh(struct_va, base_va, size, rtype, index_type)) {
    return view;
  }
  auto *buf = RegisterPhysicalBufferOnce(base_va, size, rtype, index_type);
  RememberBufferStruct(struct_va, buf);
  return buf;
}

// The engine frees a model's whole VB/IB block at once, so the host mirrors
// must go with it or the UPLOAD heap grows without bound. Serialized against
// the render thread's draw-time lookups by the BD DrawStart/DrawEnd handshake.
// The guest block memory is the engine's, freed by the following
// XPhysicalFree.
void EvictPhysicalBlock(u32 block_base, u32 block_size) {
  if (!block_base || !block_size)
    return;
  const u32 block_end = block_base + block_size;
  // Scrubbed after the registry lock drops, since ScrubBufferBindings takes
  // s.mutex.
  std::vector<nri::Buffer *> scrub;
  {
    std::lock_guard lock(g_physicalBuffersMutex);
    const u32 slot = bd::gpu::Video::RetireSlot("geometry block");
    u32 evicted = 0;
    u64 freed_bytes = 0;
    for (auto it = g_physicalBuffers.begin(); it != g_physicalBuffers.end();) {
      if (it->first < block_base || it->first >= block_end) {
        ++it;
        continue;
      }
      bd::gpu::GuestBuffer *gb = it->second.buffer.get();
      // Struct VA bridges are keyed by a malloc'd VA outside the block, so
      // match by value not range. Drop them before the owning record dies.
      for (auto sit = g_physicalBufferStructs.begin();
           sit != g_physicalBufferStructs.end();) {
        if (sit->second == gb)
          sit = g_physicalBufferStructs.erase(sit);
        else
          ++sit;
      }
      freed_bytes += gb->dataSize;
      if (gb->buffer) {
        scrub.push_back(gb->buffer.get());
        g_physicalBufferGraveyard[slot].push_back(std::move(gb->buffer));
      }
      it = g_physicalBuffers.erase(it);
      ++evicted;
    }
    // Exact base: the destroy hook passes the same obj+0x18 the build hook
    // registered.
    u32 block_buffers = 0;
    if (auto ait = g_physicalBlocks.find(block_base);
        ait != g_physicalBlocks.end()) {
      PhysicalBlock &block = ait->second;
      if (block.buffer) {
        nri::Buffer *block_buf = block.buffer.get();
        for (auto sit = g_physicalBufferStructs.begin();
             sit != g_physicalBufferStructs.end();) {
          if (sit->second && sit->second->blockBuffer == block_buf)
            sit = g_physicalBufferStructs.erase(sit);
          else
            ++sit;
        }
        freed_bytes += block.size;
        block_buffers = 1;
        scrub.push_back(block_buf);
        g_physicalBufferGraveyard[slot].push_back(std::move(block.buffer));
      }
      g_physicalBlocks.erase(ait);
    }

    g_bufferStructGeneration.fetch_add(1, std::memory_order_release);

    const u32 freed_buffers = evicted + block_buffers;
    if (freed_buffers) {
      g_physLiveCount = g_physLiveCount >= freed_buffers
                            ? g_physLiveCount - freed_buffers
                            : 0;
      g_physUploadBytes = g_physUploadBytes >= freed_bytes
                              ? g_physUploadBytes - freed_bytes
                              : 0;
    }
  } // release g_physicalBuffersMutex before taking s.mutex in the scrub
  for (auto *b : scrub)
    bd::gpu::Video::ScrubBufferBindings(b);
}

} // namespace

// SetIndices / SetStreamSource pass the struct VA, never a HostResourceHeap-
// allocated one, so FromGuest misses.
bd::gpu::GuestBuffer *FindPhysicalBufferByStruct(u32 struct_va) {
  if (!struct_va)
    return nullptr;
  if (auto *cached = t_bufferStructCache.Find(
          struct_va, g_bufferStructGeneration.load(std::memory_order_acquire)))
    return cached;
  std::lock_guard lock(g_physicalBuffersMutex);
  auto it = g_physicalBufferStructs.find(struct_va);
  if (it == g_physicalBufferStructs.end())
    return nullptr;
  t_bufferStructCache.Set(
      struct_va, g_bufferStructGeneration.load(std::memory_order_relaxed),
      it->second);
  return it->second;
}

// Rebuild a GuestBuffer from a fully initialized X360 D3DIndexBuffer /
// D3DVertexBuffer struct: asset-loaded meshes patched by an unhooked loader,
// which is most of the scene geometry. The header after XGOffsetResourceAddress:
//   struct[+0x18] = base_va, with | 3 in a vertex buffer
//   struct[+0x1C] = size, with | 0x10000002 in a vertex buffer
//   struct[+0x00] bit 31 = index format flag (1 = INDEX32, 0 = INDEX16)
bd::gpu::GuestBuffer *
AdoptPhysicalBuffer(u32 struct_va, bd::gpu::ResourceType rtype) {
  if (!struct_va)
    return nullptr;
  if (auto *existing = FindPhysicalBufferByStruct(struct_va))
    return existing;
  // Both structs share this layout, and only Common/FetchLo/FetchHi are read.
  const auto *raw = bd::mem::at<const D3DVertexBuffer>(struct_va);
  if (!raw)
    return nullptr;
  const u32 fetch_lo = raw->FetchLo;
  const u32 fetch_hi = raw->FetchHi;
  const u32 base_va = fetch_lo & 0xFFFFFFFCu;
  const u32 size_bytes = fetch_hi & 0x03FFFFFCu;
  if (!base_va || !size_bytes)
    return nullptr;
  const nri::IndexType index_type =
      rtype == bd::gpu::ResourceType::IndexBuffer
          ? DecodeIndexType(u32(raw->resource.Common))
          : nri::IndexType::UINT16;
  return RegisterPhysicalGeometry(struct_va, base_va, size_bytes, rtype,
                                  index_type);
}

// INDEX16 must swap per index: a bswap32 over INDEX16 swaps adjacent index
// pairs at every 4-byte boundary, giving out-of-range indices. VBs bswap32 and
// undo the 16-bit pair reorder shader-side (decodeVertexInput).
void SwapCopy(void *dst, const void *src, u32 size, u32 element_size) {
  if (element_size == 2) {
    rex::memory::copy_and_swap<u16>(static_cast<u16 *>(dst),
                                    static_cast<const u16 *>(src), size / 2);
  } else {
    rex::memory::copy_and_swap<u32>(static_cast<u32 *>(dst),
                                    static_cast<const u32 *>(src), size / 4);
  }
}

GuestBuffer *ResolveGuestBufferVa(u32 va, ResourceType rtype) {
  if (!va)
    return nullptr;
  if (auto *buf = FindPhysicalBufferByStruct(va))
    return buf;
  return AdoptPhysicalBuffer(va, rtype);
}

void DrainBufferGraveyard(u32 slot) {
  std::vector<NRIPtr<nri::Buffer>> dead;
  {
    std::lock_guard lock(g_physicalBuffersMutex);
    dead.swap(g_physicalBufferGraveyard[slot]);
  }
  // Outside the registry lock. The refresh path replaces the host buffer
  // without touching the draw state views, and BeginCommandList force-dirties
  // every stream, so the next flush would re-bind through the freed object.
  for (auto &b : dead)
    bd::gpu::Video::ScrubBufferBindings(b.get());
  dead.clear();
}

void ResetPhysicalBuffers() {
  std::lock_guard lock(g_physicalBuffersMutex);
  g_physicalBufferStructs.clear();
  g_physicalBuffers.clear();
  g_physicalBlocks.clear();
  g_bufferStructGeneration.fetch_add(1, std::memory_order_release);
  for (auto &graveyard : g_physicalBufferGraveyard)
    graveyard.clear();
  g_physLiveCount = 0;
  g_physUploadBytes = 0;
}

namespace {

// The engine hands every physical vertex and index buffer here once its data
// sits in the geometry block. The base is patched the way the original does, by
// the Common type bits and not through D3DResource_GetType, which the host
// answers with 0 for these structs. Nothing else calls this function.
void XGOffsetResourceAddress_hook(u32 resource, u32 base) {
  auto *header = bd::mem::at<bd::gpu::D3DVertexBuffer>(resource);
  if (!header) {
    OriginalXGOffsetResourceAddress(resource, base);
    return;
  }
  const u32 type = u32(header->resource.Common) & 0xFu;
  const u32 fetch_lo = header->FetchLo;
  const u32 fetch_hi = header->FetchHi;
  if (type == u32(bd::gpu::D3DResourceType::kVertexBuffer)) {
    header->FetchLo = (((fetch_lo & ~3u) + base) & ~3u) | (fetch_lo & 3u);
    RegisterPhysicalGeometry(resource, base, fetch_hi & 0x03FFFFFCu,
                             bd::gpu::ResourceType::VertexBuffer,
                             nri::IndexType::UINT16);
  } else if (type == u32(bd::gpu::D3DResourceType::kIndexBuffer)) {
    header->FetchLo = fetch_lo + base;
    RegisterPhysicalGeometry(resource, base, fetch_hi,
                             bd::gpu::ResourceType::IndexBuffer,
                             DecodeIndexType(u32(header->resource.Common)));
  } else {
    OriginalXGOffsetResourceAddress(resource, base);
  }
}

// Only the two fields read here are named.
struct BDSceneGraphObject_t {
  u8 _pad00[0x04];
  be_u32 hdbHeader1;
  u8 _pad08[0x18 - 0x08];
  // XPhysicalAllocEx geometry block base, 0 = model has no geometry block.
  be_u32 physicalBlockBase;

  // HDB header[1] copy taken at build. The exact size passed to
  // XPhysicalAllocEx.
  u32 BlockSize() const { return (u32(hdbHeader1) >> 1) & 0x0FFF0000u; }
};
static_assert(offsetof(BDSceneGraphObject_t, hdbHeader1) == 0x04);
static_assert(offsetof(BDSceneGraphObject_t, physicalBlockBase) == 0x18);

} // namespace

} // namespace bd::gpu

REX_HOOK(XGOffsetResourceAddress, bd::gpu::XGOffsetResourceAddress_hook);

// Evicting at bdSceneGraphDestroy's XPhysicalFree ties host UPLOAD buffer
// lifetime to the guest geometry it mirrors, so a reused block cannot serve
// stale geometry.
REX_MIDASM_HOOK(bdSceneGraphDestroyHook,
                (u32 block_base, const bd::gpu::BDSceneGraphObject_t *obj)) {
  if (!block_base)
    return;
  if (!obj)
    return;
  bd::gpu::EvictPhysicalBlock(block_base, obj->BlockSize());
}
REX_MIDASM_AT(bdSceneGraphDestroyHook, kbdSceneGraphDestroyHook, before, r3,
              r31);

// After obj+0x18 receives the block base and before the meshes are
// bump-allocated into it, so the per-mesh feeders resolve base_va to this
// block. Registers [base, size) only, the host buffer waits for the first mesh.
// Reads the same two obj fields the destroy hook frees by, so the two agree.
REX_MIDASM_HOOK(bdSceneGraphBuildHook,
                (const bd::gpu::BDSceneGraphObject_t *obj)) {
  if (!obj)
    return;
  const u32 block_base = obj->physicalBlockBase;
  if (!block_base)
    return;
  const u32 block_size = obj->BlockSize();
  if (!block_size)
    return;
  std::lock_guard lock(bd::gpu::g_physicalBuffersMutex);
  bd::gpu::PhysicalBlock &a = bd::gpu::g_physicalBlocks[block_base];
  a.base = block_base;
  a.size = block_size;
}
REX_MIDASM_AT(bdSceneGraphBuildHook, kbdSceneGraphBuildHook, before, r31);
