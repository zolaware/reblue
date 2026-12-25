/**
 * @file    gpu/shaders/guest_shaders.cpp
 * @brief   Turning a game shader into a host one: cache lookup and the shader
 *          descriptions pipelines are built from.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "gpu/device.h"

#include <algorithm>
#include <mutex>
#include <span>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include <rex/hash.h>
#include <rex/xenos/shader_cache.h>

#include "core/logging.h"
#include "gpu/backend.h"
#include "gpu/host_heap.h"
#include "gpu/pipeline/pipeline_precache.h"

namespace bd::gpu {

namespace {
// Guards GuestShader::shaders and g_shaderByHash.
std::mutex g_shaderMutex;
std::unordered_map<u64, GuestShader *> g_shaderByHash;

const rex::xenos::ShaderObjects &Objects() {
  static const rex::xenos::ShaderObjects objects = [] {
#if defined(REBLUE_D3D12)
    auto loaded = REX_SHADER_CACHE().LoadDXIL();
#else
    auto loaded = REX_SHADER_CACHE().LoadSPIRV();
#endif
    if (!loaded) {
      REXBD_ERROR("shader cache not decoded: {}",
                  loaded.error().GetDescription());
      return rex::xenos::ShaderObjects{};
    }
    return std::move(*loaded);
  }();
  return objects;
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
  shader->shaderCacheEntry = REX_SHADER_CACHE().FindEntry(hash);
  if (shader->shaderCacheEntry) {
    std::lock_guard lock(g_shaderMutex);
    g_shaderByHash.try_emplace(hash, shader);
  } else {
    REXBD_WARN("Shader cache miss: hash=0x{:016X} len={} type={}", hash, hash_len,
            static_cast<u32>(type));
  }
  PipelinePrecache::Get().DrainPending();
  return shader;
}

const nri::ShaderDesc *GetOrCreateShader(GuestShader *gs, bool alphaTest) {
  if (!gs)
    return nullptr;
  // A shader compiled from HLSL has no cache entry.
  const rex::xenos::ShaderCacheEntry *entry = gs->shaderCacheEntry;
  if (!entry)
    return gs->shaders[0].bytecode ? &gs->shaders[0] : nullptr;

  const ReplacedShader *replaced = FindReplacedShader(entry->hash);
  auto &shader = gs->shaders[alphaTest && !replaced ? 1 : 0];
  {
    std::lock_guard lock(g_shaderMutex);
    if (shader.bytecode)
      return &shader;
  }
  const std::span<const u8> code =
      replaced ? replaced->code : Objects().Get(*entry, alphaTest);
  if (code.empty())
    return nullptr;

  std::lock_guard lock(g_shaderMutex);
  if (!shader.bytecode)
    shader = ShaderStage(gs->type == ResourceType::PixelShader
                             ? nri::StageBits::FRAGMENT_SHADER
                             : nri::StageBits::VERTEX_SHADER,
                         code.data(), code.size());
  return &shader;
}

GuestShader *FindGuestShaderByHash(u64 hash) {
  std::lock_guard lock(g_shaderMutex);
  const auto it = g_shaderByHash.find(hash);
  return it != g_shaderByHash.end() ? it->second : nullptr;
}

void Video::ReplacePixelShader(u64 hash, std::span<const u8> code) {
  g_replacedShaders.push_back({hash, code});
}

void ResetShaders() {
  std::lock_guard lock(g_shaderMutex);
  g_shaderByHash.clear();
}

} // namespace bd::gpu
