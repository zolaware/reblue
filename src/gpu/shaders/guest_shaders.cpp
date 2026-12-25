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
#include "gpu/host_heap.h"
#include "gpu/pipeline/pipeline_precache.h"
#include "gpu/shaders/shader_cache.h"

#if !defined(REBLUE_D3D12)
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

std::once_flag g_shader_code_once;
std::unique_ptr<u8[]> g_shader_code;

std::span<const u8> ShaderCode(const ShaderCacheEntry &entry, u32 variant) {
#if defined(REBLUE_D3D12)
  const u8 *const compressed = g_compressedDxilCache;
  const size_t compressedSize = g_dxilCacheCompressedSize;
  const size_t size = g_dxilCacheDecompressedSize;
  const ShaderBlob &range = entry.dxil[variant];
#else
  const u8 *const compressed = g_compressedSpirvCache;
  const size_t compressedSize = g_spirvCacheCompressedSize;
  const size_t size = g_spirvCacheDecompressedSize;
  const ShaderBlob &range = entry.spirv[variant];
#endif
  std::call_once(g_shader_code_once, [&] {
    auto code = std::make_unique<u8[]>(size);
    const size_t n =
        ZSTD_decompress(code.get(), size, compressed, compressedSize);
    if (ZSTD_isError(n) || n != size) {
      REXBD_ERROR("shader cache decompression failed ({} of {} bytes)", n,
                  size);
      return;
    }
    g_shader_code = std::move(code);
  });
  if (!g_shader_code)
    return {};
  return {g_shader_code.get() + range.offset, range.size};
}

struct ReplacedShader {
  u64 hash;
  std::span<const u8> code;
};
std::vector<ReplacedShader> g_replacedShaders;

const ReplacedShader *FindReplacedShader(u64 hash) {
  const auto it =
      std::ranges::find(g_replacedShaders, hash, &ReplacedShader::hash);
  return it != g_replacedShaders.end() ? &*it : nullptr;
}

// Publishes the first bytecode built for gs, a concurrent builder's copy is
// dropped before any caller can observe it. 'owned' backs 'blob' unless the
// blob lives for the whole process.
const nri::ShaderDesc *PublishShader(GuestShader *gs, u32 variant,
                                     const void *blob, size_t size,
                                     std::vector<u8> owned) {
  std::lock_guard lock(g_shader_mutex);
  auto &shader = gs->shaders[variant];
  if (!shader.bytecode) {
    // Moving a vector keeps its storage, so 'blob' stays valid.
    gs->bytecode[variant] = std::move(owned);
    shader = ShaderStage(gs->type == ResourceType::PixelShader
                             ? nri::StageBits::FRAGMENT_SHADER
                             : nri::StageBits::VERTEX_SHADER,
                         blob, size);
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

u64 ShaderHash(const GuestShader *s) {
  if (!s || !s->shaderCacheEntry)
    return 0;
  return s->shaderCacheEntry->hash;
}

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
  PipelinePrecache::Get().DrainPending();
  return shader;
}

const nri::ShaderDesc *GetOrCreateShader(GuestShader *gs, bool alphaTest) {
  if (!gs)
    return nullptr;
  // hcg*ShaderCreateByHlsl path: shader populated directly, no cache entry.
  const ShaderCacheEntry *entry = gs->shaderCacheEntry;
  if (!entry)
    return gs->shaders[0].bytecode ? &gs->shaders[0] : nullptr;

  const ReplacedShader *replaced = FindReplacedShader(entry->hash);
  const u32 variant =
      alphaTest && !replaced && gs->type == ResourceType::PixelShader ? 1 : 0;
  {
    std::lock_guard lock(g_shader_mutex);
    if (gs->shaders[variant].bytecode)
      return &gs->shaders[variant];
  }

  const std::span<const u8> code =
      replaced ? replaced->code : ShaderCode(*entry, variant);
  if (!code.data())
    return nullptr;
  const void *blob = code.data();
  size_t size = code.size();
  std::vector<u8> decoded;
#if !defined(REBLUE_D3D12)
  if (!replaced) {
    decoded.resize(smolv::GetDecodedBufferSize(blob, size));
    if (decoded.empty() ||
        !smolv::Decode(blob, size, decoded.data(), decoded.size())) {
      REXBD_ERROR("GetOrCreateShader: SPIR-V decode failed (hash=0x{:016X})",
                  entry->hash);
      return nullptr;
    }
    blob = decoded.data();
    size = decoded.size();
  }
#endif
  return PublishShader(gs, variant, blob, size, std::move(decoded));
}

GuestShader *FindGuestShaderByHash(u64 hash) {
  const ShaderCacheEntry *entry = FindShaderCacheEntry(hash);
  if (!entry)
    return nullptr;
  std::lock_guard lock(g_shader_mutex);
  return entry->guestShader;
}

void Video::ReplacePixelShader(u64 hash, std::span<const u8> code) {
  g_replacedShaders.push_back({hash, code});
}

void ResetShaderCacheEntries() {
  std::lock_guard lock(g_shader_mutex);
  for (size_t i = 0; i < g_shaderCacheEntryCount; ++i)
    g_shaderCacheEntries[i].guestShader = nullptr;
}

} // namespace bd::gpu
