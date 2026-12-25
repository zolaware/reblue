/**
 * @file    gpu/backend.h
 * @brief   The constants that differ between the D3D12 and Vulkan backends.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 *
 * Kept out of gpu/gpu.h: including this is what makes a TU backend-specific.
 */
#pragma once

#if defined(REBLUE_SHARED_TU)
#error "backend-conditional: move this TU to reblue_backend_only in src/CMakeLists.txt"
#endif

#include <rex/types.h>

namespace bd::gpu {

#if defined(REBLUE_D3D12)
inline constexpr bool g_vulkan = false;
#define REBLUE_BLOB_SYMBOL(name) g_##name##_dxil
#else
inline constexpr bool g_vulkan = true;
#define REBLUE_BLOB_SYMBOL(name) g_##name##_spirv
#endif

#if defined(REBLUE_MVK)
inline constexpr bool g_mvk = true;
static_assert(g_vulkan);
#else
inline constexpr bool g_mvk = false;
#endif

#define REBLUE_SHADER_BLOB(name)                                               \
  REBLUE_BLOB_SYMBOL(name), sizeof(REBLUE_BLOB_SYMBOL(name))

// Sets 0 to 2 are the same bindless texture set, seen as Texture2D, Texture3D
// and TextureCube.
inline constexpr u32 kTextureSetCount = 3;
inline constexpr u32 kSamplerSetIndex = 3;
inline constexpr u32 kDescriptorSetCount = 4;
inline constexpr u32 kRootSpace = 4;

// Vulkan has one push constant range, with the three guest constant buffer
// addresses at [0,24) and the host block at [24,88). D3D12 has the host block
// alone in b3.
inline constexpr u32 kRootConstantsIndex = 0;
inline constexpr u32 kHostConstantsOffset = g_vulkan ? 24 : 0;

// D3D12 binds these as root descriptors b0 to b2, Vulkan pushes their
// addresses.
enum : u32 {
  kVertexConstantsRoot = 0,
  kPixelConstantsRoot = 1,
  kSharedConstantsRoot = 2,
};
inline constexpr u32 kOcclusionCounterRoot = g_vulkan ? 0 : 3;

} // namespace bd::gpu
