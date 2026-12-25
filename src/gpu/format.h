/**
 * @file    gpu/format.h
 * @brief   Guest D3D/Xenos format and enum -> host mapping.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <rex/xenos/format.h>
#include <rex/xenos/state.h>
#include <rex/types.h>

#include "gpu/nri_interface.h"

namespace bd::gpu {

enum class D3DIndexFormat : u32 {
  kIndex16 = 1,
  kIndex32 = 6,
};

enum class D3DCull : u32 {
  kNone = 0,
  kCW = 2,
  kCCW = 6,
};

enum class D3DFillMode : u32 {
  kSolid = 0,
  kWireframe = 0x25,
};

enum class D3DDeclUsage : u8 {
  kPosition = 0,
  kBlendWeight = 1,
  kBlendIndices = 2,
  kNormal = 3,
  kPSize = 4,
  kTexCoord = 5,
  kTangent = 6,
  kBinormal = 7,
  kTessFactor = 8,
  kPositionT = 9,
  kColor = 10,
  kFog = 11,
  kDepth = 12,
  kSample = 13,
};

// X360 D3DDECLTYPE values, not the desktop D3D9 enum.
enum class D3DDeclType : u32 {
  kFloat1 = 0x2C83A4,
  kFloat2 = 0x2C23A5,
  kFloat3 = 0x2A23B9,
  kFloat4 = 0x1A23A6,
  kD3DColor = 0x182886,
  kShort2 = 0x2C2359,
  kShort4 = 0x1A235A,
  kUByte4N = 0x1A2086,
  kShort2N = 0x2C2159,
  kShort4N = 0x1A215A,
  kUnused = 0xFFFFFFFF,
};

nri::Format ConvertTextureFormat(rex::xenos::TextureFormat format);

// UNKNOWN for the BCn formats, whose blocks the lock pitch and the mapped
// upload do not handle.
nri::Format ConvertGuestFormat(u32 guest_format);

bool IsRenderTargetCapable(nri::Format format);

inline constexpr nri::Format kSceneColorFormat = nri::Format::RGBA16_SFLOAT;

inline constexpr nri::Format kDepthStencilFormat =
    nri::Format::D32_SFLOAT_S8_UINT;

inline bool HasStencil(nri::Format format) {
  return format == nri::Format::D32_SFLOAT_S8_UINT ||
         format == nri::Format::D24_UNORM_S8_UINT;
}

inline bool IsDepthFormat(nri::Format format) {
  return format == nri::Format::D16_UNORM ||
         format == nri::Format::D32_SFLOAT || HasStencil(format);
}

// Bytes per texel, or per 4x4 block for the BCn formats.
u32 FormatStride(nri::Format format);

nri::TextureDesc HostTextureDesc(nri::Format format, u32 width, u32 height);

nri::BlendFactor ConvertBlendMode(rex::xenos::BlendFactor value);
nri::BlendOp ConvertBlendOp(rex::xenos::BlendOp value);

// BD's depth and stencil words hold xenos::CompareFunction and StencilOp
// values.
nri::CompareOp ConvertCompareFunc(u32 value);
nri::StencilOp ConvertStencilOp(u32 value);

nri::CullMode ConvertCullMode(u32 value);

nri::FillMode ConvertFillMode(u32 value);

// The integer format that fetches the raw words, which decodeVertexInput
// decodes.
nri::Format ConvertDeclType(D3DDeclType type);

const char *ConvertDeclUsage(D3DDeclUsage usage);

} // namespace bd::gpu
