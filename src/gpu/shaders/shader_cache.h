/**
 * @file    gpu/shaders/shader_cache.h
 * @brief   Compiled shader cache symbols emitted by XenosRecomp into
 *          generated/shader_cache.cpp. Referenced by unqualified name from
 *          the generated cpp, so this must stay in the global namespace with
 *          the emitter's exact field order and types.
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <cstddef>

#include <rex/types.h>

namespace bd::gpu {
struct GuestShader;
}

struct ShaderBlob {
  const u32 offset;
  const u32 size;
};

struct ShaderCacheEntry {
  const u64 hash;
  // Index 1 is a pixel shader that discards on the alpha test, empty for a
  // vertex shader.
  const ShaderBlob dxil[2];
  const ShaderBlob spirv[2];
  bd::gpu::GuestShader *guestShader;
};

extern ShaderCacheEntry g_shaderCacheEntries[];
extern const size_t g_shaderCacheEntryCount;

extern const u8 g_compressedDxilCache[];
extern const size_t g_dxilCacheCompressedSize;
extern const size_t g_dxilCacheDecompressedSize;

extern const u8 g_compressedSpirvCache[];
extern const size_t g_spirvCacheCompressedSize;
extern const size_t g_spirvCacheDecompressedSize;
