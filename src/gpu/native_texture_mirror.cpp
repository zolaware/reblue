/**
 * @file    gpu/native_texture_mirror.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "gpu/native_texture_mirror.h"
#include "gpu/native_texture.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include <rex/math.h>
#include <rex/memory/endian.h>
#include <rex/xenos/texture.h>
#include <rex/logging/log_category.h>
#include <rex/ppc/context.h>
#include <rex/xenos/fetch.h>
#include <rex/xenos/format.h>
#include <rex/string/text.h>
#include <rex/ppc/midasm.h>

#include "core/logging.h"
#include "core/mem.h"
#include "gpu/d3d.h"
#include "gpu/device.h"
#include "gpu/host_resource_heap.h"
#include "gpu/lookup_cache.h"
#include "gpu/texture_upload.h"

namespace bd::gpu {

namespace {

namespace xe = rex::xenos;

std::mutex g_mirror_mutex;
std::unordered_map<u32, std::unique_ptr<GuestTexture>> g_native_mirrors;
std::atomic<u32> g_mirror_generation{1};
thread_local LookupCache<GuestTexture> t_mirror_cache;

// Asset name per live mirror, normalized to a lowercased basename, so the
// engine can find the loaded instance of a texture it serves and rewrite it.
// The sequence number distinguishes allocations that reuse a VA.
struct NamedNativeTexture {
  std::string name;
  u64 seq = 0;
};
std::unordered_map<u32, NamedNativeTexture> g_native_names;
u64 g_native_name_seq = 0;

std::string NormalizeTextureName(std::string_view raw) {
  const size_t slash = raw.find_last_of("\\/");
  if (slash != std::string_view::npos)
    raw.remove_prefix(slash + 1);
  const size_t dot = raw.rfind('.');
  if (dot != std::string_view::npos)
    raw = raw.substr(0, dot);
  return rex::string::utf8_lower_ascii(raw);
}

// Evicted (guest thread) but not yet freed. Held per slot until the post-fence
// drain so freeing the texture + rewriting its descriptor can't race an
// in-flight command list.
std::vector<std::unique_ptr<GuestTexture>> g_pending_native_destroy[kNumFrames];

// The name is diagnostic only and BD passes 0 for unnamed allocations, so an
// absent or unmapped name still logs something the line can be read by.
std::string TextureName(u32 name_va) {
  std::string name = bd::mem::cstr(name_va);
  return name.empty() ? "?" : name;
}

// Derived once from the fetch constant and the format's block geometry.
struct MirrorLayout {
  xe::TextureFormat format = xe::TextureFormat::k_8_8_8_8;
  xe::Endian endian = xe::Endian::kNone;
  u32 width = 0;
  u32 height = 0;
  u32 depth = 1;
  u32 texels_per_edge = 1;
  u32 bytes_per_block = 1;
  u32 bpb_log2 = 0;
  u32 block_w = 0;
  u32 block_h = 0;
  // Tiled mip-0 footprint in blocks, padded to the 32-block macro tile.
  u32 aligned_w = 0;
  u32 aligned_h = 0;
  u32 staging_row_bytes = 0;
  // A dimension <= 16 sits offset inside the level-0 tile, not at its origin.
  int pack_off_x = 0;
  int pack_off_y = 0;
};

u32 FetchWidth(const xe::TextureFetch &f) {
  return (f.dimension == xe::DataDimension::k3D ? f.size_3d.width
                                                : f.size_2d.width) +
         1u;
}

u32 FetchHeight(const xe::TextureFetch &f) {
  return (f.dimension == xe::DataDimension::k3D ? f.size_3d.height
                                                : f.size_2d.height) +
         1u;
}

u32 FetchDepth(const xe::TextureFetch &f) {
  return f.dimension == xe::DataDimension::k3D ? f.size_3d.depth + 1u : 1u;
}

bool ReadFetch(u32 guest_va, xe::TextureFetch &fetch) {
  const auto *d3dtex = bd::mem::try_at<const D3DTexture>(guest_va);
  if (!d3dtex)
    return false;
  fetch = d3dtex->Format.Decode();
  return true;
}

MirrorLayout MakeLayout(const xe::TextureFetch &fetch) {
  MirrorLayout L;
  L.format = fetch.format;
  L.endian = fetch.endianness;
  L.width = FetchWidth(fetch);
  L.height = FetchHeight(fetch);
  L.depth = FetchDepth(fetch);

  const xe::FormatInfo *info = xe::FormatInfo::Get(L.format);
  L.texels_per_edge = info->block_width;
  L.bytes_per_block = info->GetBytesPerBlock();
  L.bpb_log2 = rex::log2_floor(L.bytes_per_block);
  L.block_w = rex::RoundUp(L.width, L.texels_per_edge) / L.texels_per_edge;
  L.block_h = rex::RoundUp(L.height, L.texels_per_edge) / L.texels_per_edge;
  L.aligned_w = rex::RoundUp(L.block_w, xe::kTextureTileWidthHeight);
  L.aligned_h = rex::RoundUp(L.block_h, xe::kTextureTileWidthHeight);
  L.staging_row_bytes =
      rex::RoundUp(L.block_w * L.bytes_per_block, kUploadRowAlignment);

  if (fetch.packed_mips) {
    u32 px = 0, py = 0, pz = 0;
    xe::GetPackedMipOffset(L.width, L.height, 1u, L.format, 0u, px, py, pz);
    L.pack_off_x = static_cast<int>(px);
    L.pack_off_y = static_cast<int>(py);
  }
  return L;
}

size_t FaceStagingSize(const MirrorLayout &L) {
  return size_t(L.staging_row_bytes) * size_t(L.block_h);
}

struct UntileRegion {
  const u8 *src = nullptr;
  size_t src_size = 0;
  u32 pitch_blocks = 0;
  i32 x = 0;
  i32 y = 0;
  u32 block_w = 0;
  u32 block_h = 0;
  u8 *dst = nullptr;
  u32 dst_row_bytes = 0;
};

void UntileBlocks(const MirrorLayout &L, const UntileRegion &r) {
  for (u32 by = 0; by < r.block_h; ++by) {
    for (u32 bx = 0; bx < r.block_w; ++bx) {
      const i32 so = xe::GetTiledOffset2D(r.x + i32(bx), r.y + i32(by),
                                          r.pitch_blocks, L.bpb_log2);
      if (so < 0 || size_t(so) + L.bytes_per_block > r.src_size)
        continue;
      u8 *db = r.dst + size_t(by) * r.dst_row_bytes +
               size_t(bx) * L.bytes_per_block;
      xe::CopySwapBlock(L.endian, db, r.src + so, L.bytes_per_block);
    }
  }
}

size_t FaceTiledSize(const MirrorLayout &L) {
  return size_t(L.aligned_w) * size_t(L.aligned_h) * size_t(L.bytes_per_block);
}

std::vector<u8> UntileFace(const MirrorLayout &L, const u8 *src) {
  std::vector<u8> staging(FaceStagingSize(L), 0u);
  UntileBlocks(L, {.src = src,
                   .src_size = FaceTiledSize(L),
                   .pitch_blocks = L.aligned_w,
                   .x = L.pack_off_x,
                   .y = L.pack_off_y,
                   .block_w = L.block_w,
                   .block_h = L.block_h,
                   .dst = staging.data(),
                   .dst_row_bytes = L.staging_row_bytes});
  return staging;
}

std::unique_ptr<GuestTexture>
BuildVolumeMirror(const MirrorLayout &L, const u8 *src, u32 guest_va) {
  const size_t slice_size = FaceStagingSize(L);
  const size_t src_size = size_t(L.aligned_w) * size_t(L.aligned_h) *
                          size_t(rex::RoundUp(L.depth, xe::kTextureTileDepth)) *
                          size_t(L.bytes_per_block);

  std::vector<u8> staging(slice_size * L.depth, 0u);
  for (int z = 0; z < static_cast<int>(L.depth); ++z) {
    for (int by = 0; by < static_cast<int>(L.block_h); ++by) {
      for (int bx = 0; bx < static_cast<int>(L.block_w); ++bx) {
        const i32 so = xe::GetTiledOffset3D(bx, by, z, L.aligned_w, L.aligned_h,
                                            L.bpb_log2);
        if (so < 0 || size_t(so) + L.bytes_per_block > src_size)
          continue;
        u8 *db = staging.data() + size_t(z) * slice_size +
                 size_t(by) * L.staging_row_bytes +
                 size_t(bx) * L.bytes_per_block;
        xe::CopySwapBlock(L.endian, db, src + size_t(so), L.bytes_per_block);
      }
    }
  }

  const TextureLevel volume{.data = staging.data(),
                            .size = staging.size(),
                            .row_pitch = L.staging_row_bytes};
  auto tex = CreateMirrorTexture({.dimension = TextureDimension::k3D,
                                  .format = u32(L.format),
                                  .width = L.width,
                                  .height = L.height,
                                  .depth = L.depth},
                                 {&volume, 1});
  if (!tex) {
    REXBD_WARN("native texture va=0x{:08X}: volume mirror build failed "
            "({}x{}x{} fmt=0x{:X})",
            guest_va, L.width, L.height, L.depth, u32(L.format));
    return nullptr;
  }

  // A tfetch2D shader on a 3D resource samples slice 0, and SetTexture routes
  // the volume into both index tables.
  const TextureLevel slice{.data = staging.data(),
                           .size = slice_size,
                           .row_pitch = L.staging_row_bytes};
  auto slice0 = CreateMirrorTexture(
      {.format = u32(L.format), .width = L.width, .height = L.height},
      {&slice, 1});
  if (slice0) {
    tex->SetCompanion2D(std::move(slice0));
  } else {
    REXBD_WARN("native texture va=0x{:08X}: slice-0 2D companion build failed "
            "({}x{} fmt=0x{:X}), 3D-as-2D fetch will read null",
            guest_va, L.width, L.height, u32(L.format));
  }
  return tex;
}

// 6 faces packed consecutively from the base address, per-face stride being
// the exact tiled mip-0 footprint with no mip tail or padding between faces.
std::unique_ptr<GuestTexture>
BuildCubeMirror(const MirrorLayout &L, const u8 *src, u32 guest_va) {
  std::vector<u8> faces[6];
  TextureLevel levels[6];
  for (u32 face = 0; face < 6; ++face) {
    faces[face] = UntileFace(L, src + size_t(face) * FaceTiledSize(L));
    levels[face] = {.data = faces[face].data(),
                    .size = faces[face].size(),
                    .row_pitch = L.staging_row_bytes,
                    .layer = face};
  }

  auto tex = CreateMirrorTexture({.dimension = TextureDimension::kCube,
                                  .format = u32(L.format),
                                  .width = L.width,
                                  .height = L.height},
                                 levels);
  if (!tex) {
    REXBD_WARN("native texture va=0x{:08X}: cube mirror build failed "
            "({}x{} fmt=0x{:X})",
            guest_va, L.width, L.height, u32(L.format));
  }
  return tex;
}

// Levels 1..mip_max live at mip_address, with a packed tail for the <=16-texel
// levels. nullptr leaves the caller on the single-level path.
std::unique_ptr<GuestTexture>
BuildMippedMirror(const MirrorLayout &L, const xe::TextureFetch &fetch,
                  const std::vector<u8> &base_staging) {
  const auto *mip_src = bd::mem::at<const u8>(fetch.mip_address << 12);
  const u32 mip_max_level = std::min<u32>(
      fetch.mip_max_level, rex::log2_floor(std::max(L.width, L.height)));
  if (mip_max_level < 1u || !mip_src)
    return nullptr;

  const xe::GuestTextureLayout layout = xe::GetGuestTextureLayout(
      xe::DataDimension::k2DOrStacked, fetch.pitch, L.width, L.height, 1u,
      /*is_tiled=*/true, L.format,
      /*has_packed_levels=*/fetch.packed_mips != 0u, /*has_base=*/true,
      mip_max_level);

  // packed_level 0 means the base is in the tail too, so there is no chain.
  if (layout.packed_level == 0u)
    return nullptr;

  std::vector<std::vector<u8>> level_bufs(mip_max_level);
  std::vector<TextureLevel> levels;
  levels.reserve(mip_max_level + 1u);
  levels.push_back({.data = base_staging.data(),
                    .size = base_staging.size(),
                    .row_pitch = L.staging_row_bytes});

  for (u32 lvl = 1u; lvl <= mip_max_level; ++lvl) {
    const u32 lw = std::max(L.width >> lvl, 1u);
    const u32 lh = std::max(L.height >> lvl, 1u);
    const u32 block_w = rex::RoundUp(lw, L.texels_per_edge) / L.texels_per_edge;
    const u32 block_h = rex::RoundUp(lh, L.texels_per_edge) / L.texels_per_edge;
    const u32 dst_row =
        rex::RoundUp(block_w * L.bytes_per_block, kUploadRowAlignment);

    const bool packed =
        layout.packed_level != UINT32_MAX && lvl >= layout.packed_level;
    const u32 storage_level = packed ? layout.packed_level : lvl;
    const xe::GuestTextureLayout::Level &sl = layout.mips[storage_level];

    u32 px = 0, py = 0, pz = 0;
    if (packed) {
      xe::GetPackedMipOffset(L.width, L.height, 1u, L.format, lvl, px, py, pz);
    }

    std::vector<u8> &dst = level_bufs[lvl - 1u];
    dst.assign(size_t(dst_row) * block_h, 0u);
    UntileBlocks(L, {.src = mip_src + layout.mip_offsets_bytes[storage_level],
                     .src_size = sl.level_data_extent_bytes,
                     .pitch_blocks = sl.row_pitch_bytes / L.bytes_per_block,
                     .x = i32(px),
                     .y = i32(py),
                     .block_w = block_w,
                     .block_h = block_h,
                     .dst = dst.data(),
                     .dst_row_bytes = dst_row});
    levels.push_back({.data = dst.data(),
                      .size = dst.size(),
                      .row_pitch = dst_row,
                      .mip = lvl});
  }

  return CreateMirrorTexture({.format = u32(L.format),
                              .width = L.width,
                              .height = L.height,
                              .mip_levels = u32(levels.size())},
                             levels);
}

// BD ships static reflection cubes (cube_*) as a 2D DXT atlas of six square
// faces left to right, but the water/glass fetch is a hardware cube (RefEnv,
// fetch slot 5), which would otherwise read the null placeholder. Slice the
// untiled mip-0 atlas into the TextureCube companion that slot publishes.
void SliceCubeAtlas(const MirrorLayout &L, GuestTexture &tex,
                    const std::vector<u8> &staging, u32 guest_va) {
  const u32 face_blocks_w =
      rex::RoundUp(L.height, L.texels_per_edge) / L.texels_per_edge;
  const u32 face_visible_row = face_blocks_w * L.bytes_per_block;
  const u32 face_row_bytes =
      rex::RoundUp(face_visible_row, kUploadRowAlignment);
  const size_t face_size = size_t(face_row_bytes) * L.block_h;

  std::vector<u8> faces[6];
  TextureLevel levels[6];
  for (u32 f = 0; f < 6u; ++f) {
    faces[f].assign(face_size, 0u);
    for (u32 by = 0; by < L.block_h; ++by) {
      const u8 *sb = staging.data() + size_t(by) * L.staging_row_bytes +
                     size_t(f) * face_visible_row;
      std::memcpy(faces[f].data() + size_t(by) * face_row_bytes, sb,
                  face_visible_row);
    }
    levels[f] = {.data = faces[f].data(),
                 .size = face_size,
                 .row_pitch = face_row_bytes,
                 .layer = f};
  }

  auto cube = CreateMirrorTexture({.dimension = TextureDimension::kCube,
                                   .format = u32(L.format),
                                   .width = L.height,
                                   .height = L.height},
                                  levels);
  if (cube) {
    tex.SetCompanionCube(std::move(cube));
  } else {
    REXBD_WARN("native texture va=0x{:08X}: cube_* atlas companion build failed "
            "({}x{} fmt=0x{:X}), water/glass cube fetch reads null",
            guest_va, L.height, L.height, u32(L.format));
  }
}

std::unique_ptr<GuestTexture>
Build2DMirror(const MirrorLayout &L, const u8 *src,
              const xe::TextureFetch &fetch, u32 guest_va, u32 name_va,
              bool dxt) {
  const std::vector<u8> staging = UntileFace(L, src);

  auto tex = BuildMippedMirror(L, fetch, staging);
  if (!tex) {
    const TextureLevel base{.data = staging.data(),
                            .size = staging.size(),
                            .row_pitch = L.staging_row_bytes};
    tex = CreateMirrorTexture(
        {.format = u32(L.format), .width = L.width, .height = L.height},
        {&base, 1});
  }
  if (!tex) {
    REXBD_WARN("native texture va=0x{:08X}: 2D mirror build failed "
            "({}x{} fmt=0x{:X})",
            guest_va, L.width, L.height, u32(L.format));
    return nullptr;
  }

  const bool is_cube_atlas =
      bd::mem::cstr(name_va, 5) == "cube_" && dxt &&
      L.height > 0u && L.width == L.height * 6u;
  if (is_cube_atlas) {
    SliceCubeAtlas(L, *tex, staging, guest_va);
  }
  return tex;
}

void RetireMirrorLocked(u32 guest_va) {
  auto it = g_native_mirrors.find(guest_va);
  if (it == g_native_mirrors.end())
    return;
  g_pending_native_destroy[Video::RetireSlot()].push_back(
      std::move(it->second));
  g_native_mirrors.erase(it);
  g_mirror_generation.fetch_add(1, std::memory_order_release);
}

void EvictMirrorLocked(u32 guest_va) {
  RetireMirrorLocked(guest_va);
  g_native_names.erase(guest_va);
}

GuestTexture *BuildMirrorLocked(u32 guest_va, u32 name_va) {
  xe::TextureFetch fetch;
  if (!ReadFetch(guest_va, fetch)) {
    REXBD_WARN("native texture: guest VA 0x{:08X} does not translate", guest_va);
    return nullptr;
  }

  const bool dxt = (fetch.format == xe::TextureFormat::k_DXT1 ||
                    fetch.format == xe::TextureFormat::k_DXT2_3 ||
                    fetch.format == xe::TextureFormat::k_DXT4_5);
  // Uncompressed k_8_8_8_8 (color ramps / UI atlases BD stores raw, e.g. the
  // cloud sky LUT dg03_cbr01). 2D only: cube/volume assume DXT blocks.
  const bool rgba8 = fetch.format == xe::TextureFormat::k_8_8_8_8 &&
                     fetch.dimension <= xe::DataDimension::k2DOrStacked;
  const bool supported_dim = fetch.dimension != xe::DataDimension::k1D;
  // DXT ships endian kNone/k8in16, and k_8_8_8_8 ships k8in32 (full word swap).
  const bool endian_ok =
      fetch.endianness <= (dxt ? xe::Endian::k8in16 : xe::Endian::k8in32);

  // Non-tiled is rejected: the deswizzlers only handle tiled data.
  if (fetch.type != xe::FetchConstantType::kTexture || !supported_dim ||
      !(dxt || rgba8) || !endian_ok || !fetch.tiled) {
    REXBD_WARN("native texture rejected name='{}' va=0x{:08X} type={} dim={} "
            "fmt=0x{:X} endian={} tiled={} {}x{}x{}",
            TextureName(name_va), guest_va, u32(fetch.type),
            u32(fetch.dimension), u32(fetch.format), u32(fetch.endianness),
            u32(fetch.tiled), FetchWidth(fetch), FetchHeight(fetch),
            FetchDepth(fetch));
    return nullptr;
  }

  // The XPhysicalAllocEx VA the engine wrote through, so the heap-aware
  // accessor matches how the data was written.
  const auto *src = bd::mem::at<const u8>(fetch.base_address << 12);
  if (!src) {
    REXBD_WARN("native texture va=0x{:08X}: base address 0x{:08X} does not "
            "translate",
            guest_va, fetch.base_address << 12);
    return nullptr;
  }

  const MirrorLayout layout = MakeLayout(fetch);
  std::unique_ptr<GuestTexture> tex;
  switch (fetch.dimension) {
  case xe::DataDimension::k3D:
    tex = BuildVolumeMirror(layout, src, guest_va);
    break;
  case xe::DataDimension::kCube:
    tex = BuildCubeMirror(layout, src, guest_va);
    break;
  default:
    tex = Build2DMirror(layout, src, fetch, guest_va, name_va, dxt);
    break;
  }
  if (!tex)
    return nullptr;

  GuestTexture *raw = tex.get();
  g_native_mirrors.emplace(guest_va, std::move(tex));
  if (name_va) {
    const std::string name = bd::mem::cstr(name_va);
    if (!name.empty())
      g_native_names[guest_va] = {NormalizeTextureName(name),
                                  ++g_native_name_seq};
  }
  return raw;
}

} // namespace

GuestTexture *GetOrCreateNativeMirror(u32 guest_va, u32 name_va) {
  if (!guest_va)
    return nullptr;
  std::lock_guard<std::mutex> lock(g_mirror_mutex);
  EvictMirrorLocked(guest_va);
  return BuildMirrorLocked(guest_va, name_va);
}

TextureContent TextureContent::Scan(u32 guest_va) {
  const TextureContent whole;
  xe::TextureFetch fetch;
  if (!ReadFetch(guest_va, fetch) ||
      fetch.type != xe::FetchConstantType::kTexture ||
      fetch.dimension != xe::DataDimension::k2DOrStacked ||
      !xe::FormatInfo::Get(fetch.format))
    return whole;

  const MirrorLayout L = MakeLayout(fetch);
  if (!L.width || !L.height || !L.bytes_per_block || !L.texels_per_edge)
    return whole;

  const u32 base = fetch.base_address << 12;
  const u32 blocks =
      fetch.tiled ? L.aligned_w * L.aligned_h : L.block_w * L.block_h;
  const auto *src = bd::mem::try_at<const u8>(base);
  // Both ends, since try_at validates an address and not a range.
  if (!src || !bd::mem::try_at<const u8>(base + blocks * L.bytes_per_block - 1))
    return whole;

  const auto block_at = [&](u32 bx, u32 by) -> const u8 * {
    if (!fetch.tiled)
      return src + (size_t(by) * L.block_w + bx) * L.bytes_per_block;
    const i32 offset =
        xe::GetTiledOffset2D(i32(bx), i32(by), L.aligned_w, L.bpb_log2);
    return offset < 0 ? nullptr : src + size_t(offset);
  };

  const u8 *field = block_at(0, 0);
  if (!field)
    return whole;

  u32 min_x = L.block_w;
  u32 min_y = L.block_h;
  u32 max_x = 0;
  u32 max_y = 0;
  for (u32 by = 0; by < L.block_h; ++by) {
    for (u32 bx = 0; bx < L.block_w; ++bx) {
      const u8 *block = block_at(bx, by);
      if (!block || std::memcmp(block, field, L.bytes_per_block) == 0)
        continue;
      min_x = std::min(min_x, bx);
      max_x = std::max(max_x, bx);
      min_y = std::min(min_y, by);
      max_y = std::max(max_y, by);
    }
  }
  if (min_x > max_x || min_y > max_y)
    return whole;

  TextureContent out;
  out.u0 = float(min_x * L.texels_per_edge) / float(L.width);
  out.v0 = float(min_y * L.texels_per_edge) / float(L.height);
  out.u1 =
      std::min(1.0f, float((max_x + 1) * L.texels_per_edge) / float(L.width));
  out.v1 =
      std::min(1.0f, float((max_y + 1) * L.texels_per_edge) / float(L.height));
  return out;
}

GuestTexture *ResolveGuestTexture(u32 guest_va) {
  if (!guest_va)
    return nullptr;

  if (auto *host = HostResourceHeap::FromGuest<GuestTexture>(guest_va)) {
    return host;
  }

  // Pure lookup, since mirrors are built eagerly at alloc time. Building on
  // demand would mis-decode arbitrary bytes as a fetch constant and overread
  // small allocations.
  if (auto *cached = t_mirror_cache.Find(
          guest_va, g_mirror_generation.load(std::memory_order_acquire)))
    return cached;
  std::lock_guard<std::mutex> lock(g_mirror_mutex);
  auto it = g_native_mirrors.find(guest_va);
  if (it == g_native_mirrors.end())
    return nullptr;
  GuestTexture *mirror = it->second.get();
  t_mirror_cache.Set(guest_va,
                     g_mirror_generation.load(std::memory_order_relaxed),
                     mirror);
  return mirror;
}

void EvictNativeTexture(u32 guest_va) {
  if (!guest_va)
    return;
  std::lock_guard<std::mutex> lock(g_mirror_mutex);
  EvictMirrorLocked(guest_va);
}

void EvictAllNativeTextures() {
  std::lock_guard<std::mutex> lock(g_mirror_mutex);
  auto &pending = g_pending_native_destroy[Video::RetireSlot()];
  for (auto &[va, tex] : g_native_mirrors) {
    tex->pendingDestroy = true;
    pending.push_back(std::move(tex));
  }
  g_native_mirrors.clear();
  g_native_names.clear();
  g_mirror_generation.fetch_add(1, std::memory_order_release);
}

std::vector<NativeTexture> NativeTexture::Named(std::string_view name) {
  const std::string wanted = NormalizeTextureName(name);
  std::vector<NativeTexture> out;
  std::lock_guard<std::mutex> lock(g_mirror_mutex);
  for (const auto &[va, entry] : g_native_names) {
    if (entry.name == wanted)
      out.push_back(NativeTexture(va, entry.seq));
  }
  return out;
}

NativeTexture::operator bool() const {
  std::lock_guard<std::mutex> lock(g_mirror_mutex);
  const auto it = g_native_names.find(address_);
  return it != g_native_names.end() && it->second.seq == sequence_;
}

bool NativeTexture::Replace(std::span<const u8> blob) const {
  if (blob.size() < 2048u || !*this)
    return false;
  const u32 guest_va = address_;
  xe::TextureFetch fetch;
  if (!ReadFetch(guest_va, fetch))
    return false;
  TextureFetchConstant blobConstant;
  std::memcpy(&blobConstant,
              blob.data() + sizeof(u32) + offsetof(D3DTexture, Format),
              sizeof(blobConstant));
  const xe::TextureFetch blobFetch = blobConstant.Decode();

  // Same geometry or nothing: the physical allocation was sized for the live
  // texture, and the mirror build below trusts the live fetch constant.
  if (blobFetch.format != fetch.format ||
      blobFetch.size_2d.width != fetch.size_2d.width ||
      blobFetch.size_2d.height != fetch.size_2d.height ||
      blobFetch.size_2d.stack_depth != fetch.size_2d.stack_depth ||
      blobFetch.pitch != fetch.pitch || !fetch.tiled ||
      fetch.dimension != xe::DataDimension::k2DOrStacked || fetch.mip_address) {
    REXBD_WARN("native texture replace refused va=0x{:08X}: geometry mismatch",
            guest_va);
    return false;
  }

  const MirrorLayout L = MakeLayout(fetch);
  const size_t payload =
      size_t(L.aligned_w) * size_t(L.aligned_h) * size_t(L.bytes_per_block);
  const u32 blobPayload = rex::memory::load_and_swap<u32>(blob.data());
  if (blobPayload != payload || blob.size() < 2048u + payload) {
    REXBD_WARN("native texture replace refused va=0x{:08X}: payload {} vs {}",
            guest_va, blobPayload, payload);
    return false;
  }

  auto *dst = bd::mem::at<u8>(fetch.base_address << 12);
  if (!dst)
    return false;
  std::memcpy(dst, blob.data() + 2048, payload);
  std::lock_guard<std::mutex> lock(g_mirror_mutex);
  RetireMirrorLocked(guest_va);
  return BuildMirrorLocked(guest_va, 0) != nullptr;
}

void DrainEvictedMirrors(u32 slot) {
  std::vector<std::unique_ptr<GuestTexture>> dead;
  {
    std::lock_guard<std::mutex> lock(g_mirror_mutex);
    dead.swap(g_pending_native_destroy[slot]);
  }
  // Lock released before NotifyTextureDestroyed, which takes Video's mutex.
  for (auto &tex : dead) {
    Video::NotifyTextureDestroyed(tex.get());
    // Only fence(slot) was awaited, and the other in-flight slot may still
    // reference the image/view, so park them instead of freeing here.
    ParkTextureGPUObjects(tex.get());
  }
}

} // namespace bd::gpu

// Midasm hook at global scope, externed by the generated recompiler dispatch,
// so name and signature must match the hook config. Fires in
// hcgTextureListRelease's refcount-zero block when the preload table releases
// a native texture's last reference. hcgTextureCacheAdd registered
// flt_82DBB148[k] with bdAllocRenderBuffer's return (the g_native_mirrors key)
// and unk_82DBB170[k] with the XPhysical allocation. That free path calls
// XPhysicalFree and bypasses LoadTexture__Release, so the host mirror is
// evicted here. r25 = flt_82DBB148[k] (mirror key), r26 = unk_82DBB170[k].
REX_MIDASM_HOOK(bdPreloadTableFreeTextureHook, (u32 guestVA, u32 physical)) {
  if (physical)
    bd::gpu::EvictNativeTexture(guestVA);
}
REX_MIDASM_AT(bdPreloadTableFreeTextureHook, kbdPreloadTableFreeTextureHook,
              before, r25, r26);
