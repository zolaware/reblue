/**
 * @file    gpu/format.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "gpu/format.h"

#include "core/logging.h"

namespace bd::gpu {
namespace {
namespace xe = rex::xenos;

void WarnUnmapped(const char *what, u32 value) {
  REXBD_WARN_FIRST(8, "{}: no host mapping for value {}, using the neutral default",
                   what, value);
}

} // namespace

nri::BlendFactor ConvertBlendMode(u32 value) {
  using B = nri::BlendFactor;
  switch (static_cast<xe::BlendFactor>(value)) {
  case xe::BlendFactor::kZero:
    return B::ZERO;
  case xe::BlendFactor::kOne:
    return B::ONE;
  case xe::BlendFactor::kSrcColor:
    return B::SRC_COLOR;
  case xe::BlendFactor::kOneMinusSrcColor:
    return B::ONE_MINUS_SRC_COLOR;
  case xe::BlendFactor::kSrcAlpha:
    return B::SRC_ALPHA;
  case xe::BlendFactor::kOneMinusSrcAlpha:
    return B::ONE_MINUS_SRC_ALPHA;
  case xe::BlendFactor::kDstColor:
    return B::DST_COLOR;
  case xe::BlendFactor::kOneMinusDstColor:
    return B::ONE_MINUS_DST_COLOR;
  case xe::BlendFactor::kDstAlpha:
    return B::DST_ALPHA;
  case xe::BlendFactor::kOneMinusDstAlpha:
    return B::ONE_MINUS_DST_ALPHA;
  case xe::BlendFactor::kSrcAlphaSaturate:
    return B::SRC_ALPHA_SATURATE;
  // The constant-color/alpha factors need a blend constant nothing feeds.
  default:
    WarnUnmapped("ConvertBlendMode", value);
    return B::ZERO;
  }
}

nri::BlendOp ConvertBlendOp(u32 value) {
  using O = nri::BlendOp;
  switch (static_cast<xe::BlendOp>(value)) {
  case xe::BlendOp::kAdd:
    return O::ADD;
  case xe::BlendOp::kSubtract:
    return O::SUBTRACT;
  case xe::BlendOp::kMin:
    return O::MIN;
  case xe::BlendOp::kMax:
    return O::MAX;
  case xe::BlendOp::kRevSubtract:
    return O::REVERSE_SUBTRACT;
  default:
    WarnUnmapped("ConvertBlendOp", value);
    return O::ADD;
  }
}

nri::CompareOp ConvertCompareFunc(u32 value) {
  using F = nri::CompareOp;
  switch (static_cast<xe::CompareFunction>(value)) {
  case xe::CompareFunction::kNever:
    return F::NEVER;
  case xe::CompareFunction::kLess:
    return F::LESS;
  case xe::CompareFunction::kEqual:
    return F::EQUAL;
  case xe::CompareFunction::kLessEqual:
    return F::LESS_EQUAL;
  case xe::CompareFunction::kGreater:
    return F::GREATER;
  case xe::CompareFunction::kNotEqual:
    return F::NOT_EQUAL;
  case xe::CompareFunction::kGreaterEqual:
    return F::GREATER_EQUAL;
  case xe::CompareFunction::kAlways:
    return F::ALWAYS;
  default:
    return F::LESS_EQUAL; // the D3D9 default
  }
}

nri::StencilOp ConvertStencilOp(u32 value) {
  using S = nri::StencilOp;
  switch (static_cast<xe::StencilOp>(value)) {
  case xe::StencilOp::kKeep:
    return S::KEEP;
  case xe::StencilOp::kZero:
    return S::ZERO;
  case xe::StencilOp::kReplace:
    return S::REPLACE;
  case xe::StencilOp::kIncrementClamp:
    return S::INCREMENT_AND_CLAMP;
  case xe::StencilOp::kDecrementClamp:
    return S::DECREMENT_AND_CLAMP;
  case xe::StencilOp::kInvert:
    return S::INVERT;
  case xe::StencilOp::kIncrementWrap:
    return S::INCREMENT_AND_WRAP;
  case xe::StencilOp::kDecrementWrap:
    return S::DECREMENT_AND_WRAP;
  default:
    return S::KEEP;
  }
}

// reblue keeps the D3D9 default front winding (frontFace=CLOCKWISE), so CW
// culls front and CCW culls back.
nri::CullMode ConvertCullMode(u32 value) {
  switch (static_cast<D3DCull>(value)) {
  case D3DCull::kCW:
    return nri::CullMode::FRONT;
  case D3DCull::kCCW:
    return nri::CullMode::BACK;
  case D3DCull::kNone:
  default:
    return nri::CullMode::NONE;
  }
}

nri::FillMode ConvertFillMode(u32 value) {
  switch (static_cast<D3DFillMode>(value)) {
  case D3DFillMode::kWireframe:
    return nri::FillMode::WIREFRAME;
  case D3DFillMode::kSolid:
  default:
    return nri::FillMode::SOLID;
  }
}

bool BCFormatFromGuestByte(u32 guest_format, nri::Format &out) {
  switch (static_cast<xe::TextureFormat>(guest_format)) {
  case xe::TextureFormat::k_DXT1:
    out = nri::Format::BC1_RGBA_UNORM;
    return true;
  case xe::TextureFormat::k_DXT2_3:
    out = nri::Format::BC2_RGBA_UNORM;
    return true;
  case xe::TextureFormat::k_DXT4_5:
    out = nri::Format::BC3_RGBA_UNORM;
    return true;
  case xe::TextureFormat::k_8_8_8_8:
    out = nri::Format::RGBA8_UNORM;
    return true;
  default:
    return false;
  }
}

nri::Format ConvertGuestFormat(u32 guest_format) {
  switch (static_cast<D3DFormat>(guest_format)) {
  case D3DFormat::kA16B16G16R16F:
    return nri::Format::RGBA16_SFLOAT;
  case D3DFormat::kA2B10G10R10FEDRAM:
    // 7e3 float EDRAM data needs a float target.
    return nri::Format::RGBA16_SFLOAT;
  case D3DFormat::kA8B8G8R8:
  case D3DFormat::kA8R8G8B8:
  case D3DFormat::kX8R8G8B8:
  case D3DFormat::kBD8888:
  case D3DFormat::kBD8888Alt:
    return nri::Format::RGBA8_UNORM;
  case D3DFormat::kBD2101010As16161616:
  case D3DFormat::kBare2101010As16161616:
    // X360 7e3 HDR EDRAM format. It must stay float: UNORM would clamp the
    // HDR scene the posteff chain relies on.
    return kSceneColorFormat;
  case D3DFormat::kD24FS8:
  case D3DFormat::kD24S8:
    return kDepthStencilFormat;
  case D3DFormat::kR32F:
    return nri::Format::R32_SFLOAT;
  case D3DFormat::kG16R16F:
  case D3DFormat::kG16R16FAlt:
    return nri::Format::RG16_SFLOAT;
  case D3DFormat::kIndex16:
    return nri::Format::R16_UINT;
  case D3DFormat::kIndex32:
    return nri::Format::R32_UINT;
  case D3DFormat::kL8:
  case D3DFormat::kL8Alt:
  case D3DFormat::kA8:
    // A8 stores as single-channel R8_UNORM, and the shader swizzles at sample
    // time.
    return nri::Format::R8_UNORM;
  default:
    // Never invent a format: callers make RT capability decisions off the
    // result. UNKNOWN forces a clean failure at the actual problem site.
    REXBD_ERROR(
        "ConvertGuestFormat: unknown guest format 0x{:08X}, returning UNKNOWN",
        guest_format);
    return nri::Format::UNKNOWN;
  }
}

bool IsRenderTargetCapable(nri::Format format) {
  // BCn is not RT-capable (D3D12 rejects RENDER_TARGET on it).
  switch (format) {
  case nri::Format::R8_UNORM:
  case nri::Format::RGBA8_UNORM:
  case nri::Format::BGRA8_UNORM:
  case nri::Format::RG16_SFLOAT:
  case nri::Format::RGBA16_SFLOAT:
  case nri::Format::RGBA16_UNORM:
  case nri::Format::RGBA32_SFLOAT:
    return true;
  default:
    return false;
  }
}

u32 FormatStride(nri::Format format) {
  // NRI reports a stride of 1 for UNKNOWN.
  return format == nri::Format::UNKNOWN
             ? 0u
             : nri::nriGetFormatProps(format)->stride;
}

nri::TextureDesc HostTextureDesc(nri::Format format, u32 width, u32 height) {
  nri::TextureDesc desc{};
  desc.type = nri::TextureType::TEXTURE_2D;
  desc.usage = nri::TextureUsageBits::SHADER_RESOURCE;
  desc.format = format;
  desc.width = static_cast<nri::Dim_t>(width);
  desc.height = static_cast<nri::Dim_t>(height);
  desc.mipNum = 1;
  desc.layerNum = 1;
  desc.sampleNum = 1;
  if (IsDepthFormat(format)) {
    desc.usage |= nri::TextureUsageBits::DEPTH_STENCIL_ATTACHMENT;
    desc.optimizedClearValue.depthStencil = {1.0f, 0};
  } else if (IsRenderTargetCapable(format)) {
    desc.usage |= nri::TextureUsageBits::COLOR_ATTACHMENT;
  }
  return desc;
}

const char *ConvertDeclUsage(D3DDeclUsage usage) {
  switch (usage) {
  case D3DDeclUsage::kPosition:
    return "POSITION";
  case D3DDeclUsage::kBlendWeight:
    return "BLENDWEIGHT";
  case D3DDeclUsage::kBlendIndices:
    return "BLENDINDICES";
  case D3DDeclUsage::kNormal:
    return "NORMAL";
  case D3DDeclUsage::kPSize:
    return "PSIZE";
  case D3DDeclUsage::kTexCoord:
    return "TEXCOORD";
  case D3DDeclUsage::kTangent:
    return "TANGENT";
  case D3DDeclUsage::kBinormal:
    return "BINORMAL";
  case D3DDeclUsage::kTessFactor:
    return "TESSFACTOR";
  case D3DDeclUsage::kPositionT:
    return "POSITIONT";
  case D3DDeclUsage::kColor:
    return "COLOR";
  case D3DDeclUsage::kFog:
    return "FOG";
  case D3DDeclUsage::kDepth:
    return "DEPTH";
  case D3DDeclUsage::kSample:
    return "SAMPLE";
  default:
    return "UNKNOWN";
  }
}

nri::Format ConvertDeclType(D3DDeclType type) {
  switch (type) {
  case D3DDeclType::kFloat1:
  case D3DDeclType::kD3DColor:
  case D3DDeclType::kUByte4N:
  case D3DDeclType::kShort2:
  case D3DDeclType::kShort2N:
    return nri::Format::R32_UINT;
  case D3DDeclType::kFloat2:
  case D3DDeclType::kShort4:
  case D3DDeclType::kShort4N:
    return nri::Format::RG32_UINT;
  case D3DDeclType::kFloat3:
    return nri::Format::RGB32_UINT;
  case D3DDeclType::kFloat4:
    return nri::Format::RGBA32_UINT;
  default:
    return nri::Format::UNKNOWN;
  }
}

} // namespace bd::gpu
