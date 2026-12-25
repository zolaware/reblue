/**
 * @file    gpu/constant_buffers.h
 * @brief   Shader constant upload path.
 *
 *   VS f4 constants at device+0x700, PS f4 at device+0x1700, and
 *   SharedConstants. D3D12 binds the three blocks as root descriptors
 *   (b0/b1/b2, space4), Vulkan pushes their addresses.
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
#include <rex/xenos/state.h>

#include "gpu/command_list.h"

namespace bd::gpu {

// Laid out by config/shader_layout.toml and the host shaders that read it.
struct SharedConstants {
  u32 texture2DIndices[16]{};
  u32 texture3DIndices[16]{};
  u32 textureCubeIndices[16]{};
  u32 samplerIndices[16]{};
  u32 booleansArr[8]{};
  std::array<u32, 12> vertexInputTypes{};
  float blitHalfPixelOffsetX{};
  float blitHalfPixelOffsetY{};
  float pixelScaleInvX{1.0f};
  float pixelScaleInvY{1.0f};
  u32 _pad160[4]{};
  u32 shadowComparisonSlots{};
  // A band of 0 turns the near sun map off.
  u32 shadowNearIndex{};
  float shadowNearBand{};
  // Scales the PCF tap offsets, which are shader literals in 1/1024 map units.
  // The [[literal_rule]] entries of the layout apply it.
  float shadowPcfScale{1.0f};
  float shadowNearUV[4]{1.0f, 1.0f, 0.0f, 0.0f};
  float shadowNearDepth[2]{1.0f, 0.0f};
  float halfPixelOffsetX{};
  float halfPixelOffsetY{};
  float alphaTestReference{};
  rex::xenos::CompareFunction alphaTestFunction =
      rex::xenos::CompareFunction::kAlways;
  i32 vertexIndexOffset{};
  u32 vertexIndexMin{};
  u32 vertexIndexMax{0xFFFFFF};
  // In eighths of a pixel.
  u32 pointSize{8};
  u32 pointSizeMin{8};
  u32 pointSizeMax{8};
};

// memory stays valid until ResetFrame.
struct ConstantAllocation {
  u8 *memory = nullptr;
  BufferRef ref{};
  // On D3D12 a constant buffer view of the chunk, bound with ref.offset.
  nri::Descriptor *view = nullptr;
  u64 gpuAddress = 0;
  u32 size = 0;
};

void InitConstantBuffers();

// Only after the slot's fence.
void ResetFrame(u32 slot);

// Only the 4-register groups set in 'groups' are read again, so every engine
// write has to reach its pending mask. A size of 0 means the block bound on
// this command list holds these constants.
ConstantAllocation UploadVSConstants(u32 device_guest, u64 groups);
ConstantAllocation UploadPSConstants(u32 device_guest, u64 groups);

// A size of 0 means the block bound on this command list is identical.
ConstantAllocation UploadSharedConstants(u32 device_guest);

// Root bindings do not survive a command list reset. Call on every one.
void InvalidateConstantBindings();

void ResetConstantShadows();

// For data adjusted before its upload. The uploaded copy is write combined, and
// reading it back is slow.
void ByteSwap32ToHost(u8 *dst, u32 guest_va, u32 size);

ConstantAllocation UploadGuestBytes(u32 guest_va, u32 size, u32 alignment = 4);

ConstantAllocation UploadHostBytes(const void *host_data, u32 size,
                                   u32 alignment = 4);

} // namespace bd::gpu
