/**
 * @file    gpu/physical_buffers.h
 * @brief   Registry bridging engine-owned D3DVertexBuffer/D3DIndexBuffer struct
 *          VAs (asset-loaded geometry that bypasses CreateVertex/IndexBuffer)
 * to host GuestBuffers. Owns its own mutex, separate from VideoState.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <rex/types.h>

#include "gpu/nri_interface.h"

namespace bd::gpu {

struct GuestBuffer;
enum class ResourceType : u32;

class PhysicalBuffers {
public:
  static void AddBlock(u32 base, u32 size);
  static void RemoveBlock(u32 base, u32 size);
};

GuestBuffer *ResolveGuestBuffer(u32 va, ResourceType type);

bool UploadSwapped(nri::Buffer &buffer, u64 offset, u32 guest_va, u32 size,
                   u32 element_size);

// Frees every physical buffer and block. Only while the GPU is idle.
void ResetPhysicalBuffers();

} // namespace bd::gpu
