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

// REBLUE_D3D12 builds are D3D12 only, every other build Vulkan only. g_vulkan
// is constexpr so the other backend's code folds away entirely. The build emits
// only the active backend's host-shader blobs (see cmake/shaders.cmake).
#if defined(REBLUE_D3D12)
inline constexpr bool g_vulkan = false;
#define REBLUE_BLOB_SYMBOL(name) g_##name##_dxil
#else
inline constexpr bool g_vulkan = true;
#define REBLUE_BLOB_SYMBOL(name) g_##name##_spirv
#endif

// MoltenVK-specific renderer behavior must not leak into native Vulkan builds.
// CMake defines REBLUE_MVK only for the Apple Vulkan target.
#if defined(REBLUE_MVK)
inline constexpr bool g_mvk = true;
static_assert(g_vulkan);
#else
inline constexpr bool g_mvk = false;
#endif

#define REBLUE_SHADER_BLOB(name)                                               \
  REBLUE_BLOB_SYMBOL(name), sizeof(REBLUE_BLOB_SYMBOL(name))

// Descriptor sets of the one pipeline layout, all bound for the whole list.
// Sets 0 to 2 are the same bindless texture set, seen as Texture2D, Texture3D
// and TextureCube.
inline constexpr u32 kTextureSetCount = 3;
inline constexpr u32 kSamplerSetIndex = 3;
inline constexpr u32 kDescriptorSetCount = 4;
inline constexpr u32 kRootSpace = 4;

// Root constant block of the host passes, 64 bytes, pixel and vertex. D3D12
// has it alone in b3. Vulkan has one push constant range with the three guest
// constant buffer addresses at [0,24) and this block at [24,88). The copy
// passes write its first 12 bytes, the ambient occlusion passes all of it.
inline constexpr u32 kRootConstantsIndex = 0;
inline constexpr u32 kHostConstantsOffset = g_vulkan ? 24 : 0;

// Guest constant blocks: vertex, pixel, shared. D3D12 binds them as root
// descriptors b0 to b2, Vulkan pushes their addresses.
enum : u32 {
  kVertexConstantsRoot = 0,
  kPixelConstantsRoot = 1,
  kSharedConstantsRoot = 2,
};
// The occlusion counter follows the constant buffers on D3D12 and stands alone
// on Vulkan.
inline constexpr u32 kOcclusionCounterRoot = g_vulkan ? 0 : 3;

} // namespace bd::gpu
