/**
 * @file    gpu/shaders/guest_shaders.cpp
 * @brief   Turning a guest shader into a host one: cache lookup, DXIL/SPIR-V
 *          decompression, and the shader descriptions pipelines are built from.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "gpu/device.h"

#include <algorithm>
#include <memory>
#include <mutex>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

#include <rex/hash.h>
#include <zstd.h>

#include "core/logging.h"
#include "gpu/backend.h"
#include "gpu/host_resource_heap.h"
#include "gpu/pipeline/pso_recorder.h"
#include "gpu/shaders/shader_cache.h"

#if defined(REBLUE_D3D12)
#include "src/gpu/shaders/hlsl/bd_pe_ps_brightpass_clamp.hlsl.dxil.h"
#include "src/gpu/shaders/hlsl/bd_pe_ps_ms_bright_clamp.hlsl.dxil.h"
#else
#include "src/gpu/shaders/hlsl/bd_pe_ps_brightpass_clamp.hlsl.spirv.h"
#include "src/gpu/shaders/hlsl/bd_pe_ps_ms_bright_clamp.hlsl.spirv.h"
#include <smolv.h>
#endif

namespace bd::gpu {

namespace {
ShaderCacheEntry *FindShaderCacheEntry(u64 hash) {
  auto *end = g_shaderCacheEntries + g_shaderCacheEntryCount;
  auto *result = std::lower_bound(
      g_shaderCacheEntries, end, hash,
      [](const ShaderCacheEntry &lhs, u64 rhs) { return lhs.hash < rhs; });
  return (result != end && result->hash == hash) ? result : nullptr;
}

// Guards GuestShader::shaders and bytecode lookups+inserts, and
// ShaderCacheEntry::guestShader. Decoding runs unlocked so precache workers
// build in parallel.
std::mutex g_shader_mutex;

const u8 *DecompressCache(std::once_flag &once, std::unique_ptr<u8[]> &out,
                          const void *src, size_t src_size, size_t size,
                          const char *label) {
  std::call_once(once, [&] {
    out = std::make_unique<u8[]>(size);
    const size_t n = ZSTD_decompress(out.get(), size, src, src_size);
    if (ZSTD_isError(n) || n != size) {
      REXBD_ERROR("{} shader cache decompression failed ({} of {} bytes)",
                  label, n, size);
      out.reset();
    }
  });
  return out.get();
}

#if defined(REBLUE_D3D12)
// The linked-in DXIL shader cache ships ZSTD-compressed. Decompress it once on
// first shader resolve.
std::once_flag g_dxil_cache_once;
std::unique_ptr<u8[]> g_dxil_cache;

const u8 *DxilCache() {
  return DecompressCache(g_dxil_cache_once, g_dxil_cache, g_compressedDxilCache,
                         g_dxilCacheCompressedSize,
                         g_dxilCacheDecompressedSize, "DXIL");
}
#else
// The SPIR-V half of the same generated cache: ZSTD-compressed, per-entry
// modules smol-v encoded. Decompressed once on first shader resolve.
std::once_flag g_spirv_cache_once;
std::unique_ptr<u8[]> g_spirv_cache;

const u8 *SpirvCache() {
  return DecompressCache(g_spirv_cache_once, g_spirv_cache,
                         g_compressedSpirvCache, g_spirvCacheCompressedSize,
                         g_spirvCacheDecompressedSize, "SPIR-V");
}
#endif

// X360 exports BD's bloom bright mask into an LDR EDRAM tile, saturating it at
// 1.0 before the gaussian blur, but reblue's FP16 posteff chain keeps the raw
// mask (wc01 authors BLOOM BriMulti=50 -> exports ~59) and the blur spreads it
// into giant white blobs. These two masks are substituted by copies whose
// export is clamped to [0,1].
bool BloomMaskClampBlob(u64 hash, const void *&blob, size_t &size) {
  switch (hash) {
  case 0xFFDBD782126EB6E8ull: // bd_pe_ps_brightpass
    blob = REBLUE_BLOB_SYMBOL(bd_pe_ps_brightpass_clamp);
    size = sizeof(REBLUE_BLOB_SYMBOL(bd_pe_ps_brightpass_clamp));
    return true;
  case 0xD386EA2FABF16CE9ull: // bd_pe_ps_ms_bright
    blob = REBLUE_BLOB_SYMBOL(bd_pe_ps_ms_bright_clamp);
    size = sizeof(REBLUE_BLOB_SYMBOL(bd_pe_ps_ms_bright_clamp));
    return true;
  default:
    return false;
  }
}

// Publishes the first bytecode built for gs, a concurrent builder's copy is
// dropped before any caller can observe it. 'owned' backs 'blob' unless the
// blob lives for the whole process.
const nri::ShaderDesc *PublishShader(GuestShader *gs, u32 variant,
                                     const void *blob, size_t size,
                                     std::vector<u8> owned = {}) {
  std::lock_guard lock(g_shader_mutex);
  auto &shader = gs->shaders[variant];
  if (!shader.bytecode) {
    // Moving a vector keeps its storage, so 'blob' stays valid.
    gs->bytecode[variant] = std::move(owned);
    shader = {.stage = gs->type == ResourceType::PixelShader
                           ? nri::StageBits::FRAGMENT_SHADER
                           : nri::StageBits::VERTEX_SHADER,
              .bytecode = blob,
              .size = size,
              .entryPointName = "main"};
  }
  return &shader;
}

// Matched by name, since the ScreenTexture array of bd_pe_ps_ms_tex covers the
// register of ReflectTexture too.
bool DeclaresReflectTexture(const ShaderContainer &container) {
  const u32 offset = container.constantTableOffset;
  if (!offset)
    return false;
  const auto *table = reinterpret_cast<const ShaderConstantTable *>(
      reinterpret_cast<const u8 *>(&container) + offset);
  const auto *base = reinterpret_cast<const char *>(&table->headerSize);
  const auto *constants = reinterpret_cast<const ShaderConstantInfo *>(
      base + u32(table->constantInfo));
  return std::any_of(constants, constants + u32(table->constants),
                     [base](const ShaderConstantInfo &constant) {
                       return std::string_view(base + u32(constant.name)) ==
                              "ReflectTexture";
                     });
}

} // namespace

GuestShader *CreateShader(const be_u32 *function, ResourceType type) {
  // The cache key hashes the whole container, matching how XenosRecomp keyed
  // the entries it generated.
  const auto *container = reinterpret_cast<const ShaderContainer *>(function);
  const u32 hash_len = container->virtualSize + container->physicalSize;
  const u64 hash = rex::HashXXH3(
      std::span<const u8>(reinterpret_cast<const u8 *>(function), hash_len));
  auto *shader = HostResourceHeap::Alloc<GuestShader>(type);
  if (!shader) {
    REXBD_ERROR("CreateShader: allocation failed (hash=0x{:016X} type={})",
                hash, static_cast<u32>(type));
    return nullptr;
  }
  shader->samplesReflection = DeclaresReflectTexture(*container);
  if (ShaderCacheEntry *entry = FindShaderCacheEntry(hash)) {
    shader->shaderCacheEntry = entry;
    std::lock_guard lock(g_shader_mutex);
    if (!entry->guestShader)
      entry->guestShader = shader;
  } else {
    REXBD_WARN("Shader cache miss: hash=0x{:016X} len={} type={}", hash, hash_len,
            static_cast<u32>(type));
  }
  // Let boot cache replay enqueue any pending PSO that was waiting on this
  // shader's microcode hash now that its host object exists.
  DrainReplayPending();
  return shader;
}

const nri::ShaderDesc *GetOrCreateShader(GuestShader *gs, bool alphaTest) {
  if (!gs)
    return nullptr;
  // hcg*ShaderCreateByHlsl path: shader populated directly, no cache entry.
  const ShaderCacheEntry *entry = gs->shaderCacheEntry;
  if (!entry)
    return gs->shaders[0].bytecode ? &gs->shaders[0] : nullptr;

  const void *blob = nullptr;
  size_t size = 0;
  // The clamp shaders write an alpha of 1, so they have no alpha test version.
  const bool clamp = BloomMaskClampBlob(entry->hash, blob, size);
  const u32 variant =
      alphaTest && !clamp && gs->type == ResourceType::PixelShader ? 1 : 0;
  {
    std::lock_guard lock(g_shader_mutex);
    if (gs->shaders[variant].bytecode)
      return &gs->shaders[variant];
  }

#if defined(REBLUE_D3D12)
  if (!clamp) {
    const u8 *cache = DxilCache();
    if (!cache)
      return nullptr;
    blob = cache + entry->dxil[variant].offset;
    size = entry->dxil[variant].size;
  }
  return PublishShader(gs, variant, blob, size);
#else
  std::vector<u8> spirv;
  if (!clamp) {
    const u8 *cache = SpirvCache();
    if (!cache)
      return nullptr;
    const u8 *smol = cache + entry->spirv[variant].offset;
    const u32 smolSize = entry->spirv[variant].size;
    spirv.resize(smolv::GetDecodedBufferSize(smol, smolSize));
    if (spirv.empty() ||
        !smolv::Decode(smol, smolSize, spirv.data(), spirv.size())) {
      REXBD_ERROR("GetOrCreateShader: SPIR-V decode failed (hash=0x{:016X})",
                  entry->hash);
      return nullptr;
    }
    blob = spirv.data();
    size = spirv.size();
  }
  return PublishShader(gs, variant, blob, size, std::move(spirv));
#endif
}

GuestShader *FindGuestShaderByHash(u64 hash) {
  const ShaderCacheEntry *entry = FindShaderCacheEntry(hash);
  if (!entry)
    return nullptr;
  std::lock_guard lock(g_shader_mutex);
  return entry->guestShader;
}

void ResetShaderCacheEntries() {
  std::lock_guard lock(g_shader_mutex);
  for (size_t i = 0; i < g_shaderCacheEntryCount; ++i)
    g_shaderCacheEntries[i].guestShader = nullptr;
}

} // namespace bd::gpu
