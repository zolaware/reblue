/**
 * @file    gpu/constant_buffers.h
 * @brief   Shader constant upload path.
 *
 *   VS f4 constants at device+0x700, PS f4 at device+0x1700, SharedConstants
 *   bound through the main pipeline layout's three root descriptors
 *   (b0/b1/b2, space4).
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <array>
#include <cstddef>
#include <rex/types.h>

#include "gpu/command_list.h"

namespace bd::gpu {

// Mirror of the SharedConstants cbuffer (b2, space4). Layout matches the
// packoffset(c<N>) emit in the recompiled shader prelude, so reordering or
// resizing means regenerating every shader in the DXIL cache.
struct SharedConstants {
  u32 texture2DIndices[16]{};   // c0..c3,  bytes 0..63
  u32 texture3DIndices[16]{};   // c4..c7,  bytes 64..127
  u32 textureCubeIndices[16]{}; // c8..c11, bytes 128..191
  u32 samplerIndices[16]{};     // c12..c15, bytes 192..255
  u32 booleansArr[8]{};         // c16, c17 (g_BooleansArr[2]) bytes 256..287
  // The D3DDECLTYPE of each vertex shader input, by location, read by
  // decodeVertexInput. 0 where the declaration omits the input.
  std::array<u32, 12> vertexInputTypes{}; // c18..c20, bytes 288..335
  // Half-pixel NDC nudge read only by the substituted 2D blit VS
  float blitHalfPixelOffsetX{}; // c21.x, byte 336
  float blitHalfPixelOffsetY{}; // c21.y, byte 340
  // 1 / (kx, ky) of the bound target, dividing the pixel position back to
  // logical pixels (g_PixelScaleInv).
  float pixelScaleInvX{1.0f}; // c21.z, byte 344
  float pixelScaleInvY{1.0f}; // c21.w, byte 348
  // Bit N set when the texture in fetch slot N is host-scaled, so its fetch
  // offsets are multiplied by (fetchScaleX, fetchScaleY).
  u32 scaledFetchSlots{};  // c22.x, byte 352
  float fetchScaleX{1.0f}; // c22.y, byte 356
  float fetchScaleY{1.0f}; // c22.z, byte 360
  float alphaThreshold{};  // c22.w, byte 364
  u32 shadowComparisonSlots{}; // c23.x, byte 368
  // The near sun map, read by makeShadowFilterState. Band 0 leaves it off.
  u32 shadowNearIndex{};  // c23.y, byte 372
  float shadowNearBand{}; // c23.z, byte 376
  // Sun shadow PCF tap scale (g_ShadowPcfScale). The kernel's tap offsets are
  // shader literals in 1/1024-of-the-map UV units, so their world footprint
  // grows with the bd_shadow_distance coverage box, so the recompiler
  // multiplies each by this to hold the penumbra constant in world space.
  // max(1/distance, 1024/dimension) never scales a tap below one map texel.
  float shadowPcfScale{1.0f};                    // c23.w, byte 380
  float shadowNearUV[4]{1.0f, 1.0f, 0.0f, 0.0f}; // c24, byte 384
  float shadowNearDepth[2]{1.0f, 0.0f};          // c25.xy, byte 400
  float halfPixelOffsetX{};                      // c25.z, byte 408
  float halfPixelOffsetY{};                      // c25.w, byte 412
};
REX_STATIC_ASSERT_SIZE(SharedConstants, 0x1A0);
static_assert(offsetof(SharedConstants, vertexInputTypes) == 288);
static_assert(offsetof(SharedConstants, alphaThreshold) == 364);
static_assert(offsetof(SharedConstants, shadowPcfScale) == 380);
static_assert(offsetof(SharedConstants, halfPixelOffsetX) == 408);
static_assert(offsetof(SharedConstants, shadowComparisonSlots) == 368);
static_assert(offsetof(SharedConstants, shadowNearIndex) == 372);
static_assert(offsetof(SharedConstants, shadowNearUV) == 384);
static_assert(offsetof(SharedConstants, shadowNearDepth) == 400);
static_assert(offsetof(SharedConstants, pixelScaleInvX) == 0x158);
static_assert(offsetof(SharedConstants, scaledFetchSlots) == 0x160);
static_assert(offsetof(SharedConstants, fetchScaleX) == 0x164);

// memory stays valid until ResetFrame().
struct ConstantAllocation {
  u8 *memory = nullptr;
  BufferRef ref{};
  // D3D12: a constant buffer view of the chunk, bound with ref.offset.
  nri::Descriptor *view = nullptr;
  u64 gpuAddress = 0;
  u32 size = 0;
};

bool TryInit();

// Rewind a frame slot's upload chunks. Caller must have awaited that slot's
// GPU fence
// (DrainSlot), never while in flight.
void ResetFrame(u32 slot);

// Uploads VS/PS float constants from guest device+0x700 / device+0x1700. Only
// the 4-register groups set in 'groups' are swapped again from the guest, so
// every write the engine makes has to reach its pending mask. size == 0 means
// the block bound on this command list already holds these constants.
ConstantAllocation UploadVSConstants(u32 device_guest, u64 groups);
ConstantAllocation UploadPSConstants(u32 device_guest, u64 groups);

// Rebuilt every draw. A sampled slot's fetch constant is reread only when the
// engine flagged it in the device's pending mask, and the bool constants are
// read every draw. size == 0 means byte-identical to what is already bound on
// this command list and the caller can skip the upload + root rebind.
ConstantAllocation UploadSharedConstants(u32 device_guest);

// Root bindings do not survive begin(), so the next upload of each constant
// block binds again. Call on every command list reset.
void InvalidateConstantBindings();

// The next upload rereads each constant block in full.
void ResetConstantShadows();

// Into host memory, for data adjusted before it is uploaded. Adjusting the
// uploaded copy would read back WRITE_COMBINE memory, which is uncached.
void ByteSwap32ToHost(u8 *dst, u32 guest_va, u32 size);

// Verbatim, no swap, for texture pixel data.
ConstantAllocation UploadGuestBytes(u32 guest_va, u32 size, u32 alignment = 4);

// For pixel data already untiled to host staging.
ConstantAllocation UploadHostBytes(const void *host_data, u32 size,
                                   u32 alignment = 4);

} // namespace bd::gpu
