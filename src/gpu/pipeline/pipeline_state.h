/**
 * @file    gpu/pipeline/pipeline_state.h
 * @brief   Hashable draw pipeline state + per-draw dirty flags (the host
 *          renderer's mirror of the guest device's draw intent).
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <type_traits>

#include <rex/platform.h>
#include <rex/types.h>

#include "gpu/nri_interface.h"

namespace bd::gpu {

struct GuestShader;
struct GuestVertexDeclaration;

// pack(1): PipelineState is hashed by raw bytes (XXH3_64bits over sizeof),
// so padding would leak undefined bytes into the hash.
REX_PACKED_STRUCT(PipelineState, {
  GuestShader *vertexShader = nullptr;
  GuestShader *pixelShader = nullptr;
  GuestVertexDeclaration *vertexDeclaration = nullptr;
  bool instancing = false;
  bool zEnable = true;
  bool zWriteEnable = true;
  bool stencilEnable = false;
  bool stencilTwoSided = false;
  nri::BlendFactor srcBlend = nri::BlendFactor::ONE;
  nri::BlendFactor destBlend = nri::BlendFactor::ZERO;
  nri::CullMode cullMode = nri::CullMode::NONE;
  nri::FillMode fillMode = nri::FillMode::SOLID;
  bool frontCounterClockwise = false;
  nri::CompareOp zFunc = nri::CompareOp::LESS;
  nri::CompareOp stencilFunc = nri::CompareOp::ALWAYS;
  nri::StencilOp stencilFail = nri::StencilOp::KEEP;
  nri::StencilOp stencilZFail = nri::StencilOp::KEEP;
  nri::StencilOp stencilPass = nri::StencilOp::KEEP;
  nri::CompareOp stencilFuncCCW = nri::CompareOp::ALWAYS;
  nri::StencilOp stencilFailCCW = nri::StencilOp::KEEP;
  nri::StencilOp stencilZFailCCW = nri::StencilOp::KEEP;
  nri::StencilOp stencilPassCCW = nri::StencilOp::KEEP;
  u8 stencilMask = 0xFFu;
  u8 stencilWriteMask = 0xFFu;
  u8 stencilRef = 0;
  bool alphaBlendEnable = false;
  nri::BlendOp blendOp = nri::BlendOp::ADD;
  float slopeScaledDepthBias = 0.0f;
  i32 depthBias = 0;
  nri::BlendFactor srcBlendAlpha = nri::BlendFactor::ONE;
  nri::BlendFactor destBlendAlpha = nri::BlendFactor::ZERO;
  nri::BlendOp blendOpAlpha = nri::BlendOp::ADD;
  u32 colorWriteEnable = static_cast<u32>(nri::ColorWriteBits::RGBA);
  nri::Topology primitiveTopology = nri::Topology::TRIANGLE_LIST;
  u8 vertexStrides[16]{};
  nri::Format renderTargetFormat{};
  nri::Format depthStencilFormat{};
  nri::Sample_t sampleCount = 1;
  // Selects the pixel shader that discards on the alpha test.
  bool alphaTest = false;
  // When set, the pipeline cache swaps the guest PS for occlusion_count_ps.
  // Hashed so the counting variant is its own PSO. Off for normal draws.
  bool occlusionCounting = false;

  // Zero dead fields so functionally identical pipelines hash identically. A
  // miss only inflates the cache, never breaks correctness.
  void Sanitize();

  // Caller must Sanitize first.
  u64 Hash() const;
})

// PipelineState is hashed by raw bytes (XXH3 over sizeof) and embedded by value
// into the PSO cache, so it must stay a trivially copyable POD. A sizeof
// change tripwire lives next to the hash in the pipeline cache. sizeof/padding
// drift is itself safe (the on-disk capture is a field-named CSV plus a
// designated-initializer header, not a byte image), but any field
// add/remove/reorder must be matched in MissCapture::Visit and in the cache
// and template generators, then the generated caches regenerated.
static_assert(std::is_trivially_copyable_v<PipelineState>,
              "PipelineState must stay trivially copyable (raw-byte hashed).");

struct DirtyStates {
  bool viewport;
  bool pipelineState;
  bool scissorRect;
  bool vertexShaderConstants;
  u8 vertexStreamFirst;
  u8 vertexStreamLast;
  bool indices;
  bool pixelShaderConstants;

  explicit DirtyStates(bool value)
      : viewport(value), pipelineState(value), scissorRect(value),
        vertexShaderConstants(value), vertexStreamFirst(value ? 0 : 255),
        vertexStreamLast(value ? 15 : 0), indices(value),
        pixelShaderConstants(value) {}

  void MarkVertexStream(u32 slot) {
    const u8 i = static_cast<u8>(slot);
    if (i < vertexStreamFirst)
      vertexStreamFirst = i;
    if (i > vertexStreamLast)
      vertexStreamLast = i;
  }
};

} // namespace bd::gpu
