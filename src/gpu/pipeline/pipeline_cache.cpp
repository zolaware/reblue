/**
 * @file    gpu/pipeline/pipeline_cache.cpp
 * @brief   Cache of pipelines keyed by HashPipelineState. Every PSO uses
 *          Video::MainPipelineLayout(), so one layout bind covers every draw
 *          plus the copy/resolve helpers.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "gpu/pipeline/pipeline_cache.h"

#include <array>
#include <format>
#include <mutex>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

#include <rex/hash.h>
#include <rex/path_settings.h>
#include <rex/platform/file.h>
#include <rex/platform/perf.h>

#include "core/logging.h"
#include "gpu/device.h"
#include "gpu/occlusion.h"
#include "gpu/shaders/shader_cache.h"

namespace bd::gpu {

namespace {
constexpr u64 kBDFurPSHash = 0xD94FD5175EEE4951ull;
constexpr u32 kMaxVertexSlots = 16;
// Holds the inputs a declaration omits, see CreateVertexDeclaration.
constexpr u32 kOmittedInputSlot = 15;

std::mutex g_mutex;
std::unordered_map<u64, NRIPtr<nri::Pipeline>> g_pipelines;
} // namespace

// Size tripwire next to the raw-byte hash: forces a deliberate review on any
// PipelineState field add/remove/reorder. Replace the literal if the struct
// legitimately changes (and update the CSV schema + regenerate the PSO cache).
static_assert(sizeof(PipelineState) == 0x55,
              "PipelineState size changed: update kCSVHeader/CsvRow + "
              "tools/shader_cache/pso_cache_to_header.py and regenerate "
              "cache/pipeline_state_cache.h.");

void SanitizePipelineState(PipelineState &state) {
  // No color render target -> the output merger color path is inactive, so
  // renderTargetCount is 0. A PSO that enables blend (or a color write mask)
  // against slot 0 while its RTV format is UNKNOWN is rejected by
  // CreateGraphicsPipelineState (mirrors the depth rule below). Depth-only
  // passes (shadow, z-prepass) reach here with the guest's blend register
  // shadow still set, so neutralize it and the depth-only PSO is valid.
  if (state.renderTargetFormat == nri::Format::UNKNOWN) {
    state.alphaBlendEnable = false;
    state.colorWriteEnable = 0;
  }

  if (!state.alphaBlendEnable) {
    state.srcBlend = nri::BlendFactor::ONE;
    state.destBlend = nri::BlendFactor::ZERO;
    state.blendOp = nri::BlendOp::ADD;
    state.srcBlendAlpha = nri::BlendFactor::ONE;
    state.destBlendAlpha = nri::BlendFactor::ZERO;
    state.blendOpAlpha = nri::BlendOp::ADD;
  } else {
    // X360 accepts *_COLOR factors in the alpha channel, but D3D12 rejects them
    // (#114, scalar alpha unit). .a of a *_COLOR factor is the same value,
    // so remapping to the alpha equivalent is identical.
    auto remap_alpha = [](nri::BlendFactor b) {
      switch (b) {
      case nri::BlendFactor::SRC_COLOR:
        return nri::BlendFactor::SRC_ALPHA;
      case nri::BlendFactor::ONE_MINUS_SRC_COLOR:
        return nri::BlendFactor::ONE_MINUS_SRC_ALPHA;
      case nri::BlendFactor::DST_COLOR:
        return nri::BlendFactor::DST_ALPHA;
      case nri::BlendFactor::ONE_MINUS_DST_COLOR:
        return nri::BlendFactor::ONE_MINUS_DST_ALPHA;
      default:
        return b;
      }
    };
    state.srcBlendAlpha = remap_alpha(state.srcBlendAlpha);
    state.destBlendAlpha = remap_alpha(state.destBlendAlpha);
  }

  // No depth stencil target -> depth unit cannot run, and leaving it enabled
  // trips #680. Disabling is correct: reads of an absent buffer are undefined.
  if (state.depthStencilFormat == nri::Format::UNKNOWN) {
    state.zEnable = false;
    state.stencilEnable = false;
  }

  if (!state.zEnable) {
    state.zWriteEnable = false;
    state.zFunc = nri::CompareOp::ALWAYS;
    state.depthBias = 0;
    state.slopeScaledDepthBias = 0.0f;
  }

  if (!state.stencilEnable) {
    state.stencilTwoSided = false;
    state.stencilFunc = nri::CompareOp::ALWAYS;
    state.stencilFail = nri::StencilOp::KEEP;
    state.stencilZFail = nri::StencilOp::KEEP;
    state.stencilPass = nri::StencilOp::KEEP;
    state.stencilFuncCCW = nri::CompareOp::ALWAYS;
    state.stencilFailCCW = nri::StencilOp::KEEP;
    state.stencilZFailCCW = nri::StencilOp::KEEP;
    state.stencilPassCCW = nri::StencilOp::KEEP;
    state.stencilMask = 0xFFu;
    state.stencilWriteMask = 0xFFu;
    state.stencilRef = 0;
  } else if (!state.stencilTwoSided) {
    // Two-sided off: back face fields are dead, so mirror front into back.
    state.stencilFuncCCW = state.stencilFunc;
    state.stencilFailCCW = state.stencilFail;
    state.stencilZFailCCW = state.stencilZFail;
    state.stencilPassCCW = state.stencilPass;
  }
}

u64 HashPipelineState(const PipelineState &state) {
  return rex::HashXXH3(
      std::span<const u8>(reinterpret_cast<const u8 *>(&state), sizeof(state)));
}

namespace {

NRIPtr<nri::Pipeline> Build(const PipelineState &state) {
  const auto *layout = Video::MainPipelineLayout();
  if (!layout)
    return nullptr;
  if (!state.vertexShader || !state.vertexDeclaration)
    return nullptr;

  std::array<nri::ShaderDesc, 2> shaders{};
  u32 shaderCount = 0;
  const auto *vs = GetOrCreateShader(state.vertexShader, false);
  if (!vs)
    return nullptr;
  shaders[shaderCount++] = *vs;
  // Sun occlusion count draw swaps the guest PS for the counter PS, whose
  // [earlydepthstencil] tallies depth-passing pixels into the root UAV.
  if (state.occlusionCounting) {
    shaders[shaderCount++] = Occlusion::CountPS();
  } else if (state.pixelShader) {
    const auto *ps = GetOrCreateShader(state.pixelShader, state.alphaTest);
    if (!ps)
      return nullptr;
    shaders[shaderCount++] = *ps;
  }

  // One stream per slot the declaration reads. The declaration stores the slot
  // in streamIndex, NRI expects an index into the stream array there.
  std::vector<nri::VertexAttributeDesc> attributes =
      state.vertexDeclaration->attributes;
  std::array<nri::VertexStreamDesc, kMaxVertexSlots> streams{};
  std::array<u8, kMaxVertexSlots> streamOfSlot{}; // 0 is unused, else index + 1
  u8 streamCount = 0;
  for (auto &attribute : attributes) {
    const u32 slot = attribute.streamIndex;
    if (slot >= kMaxVertexSlots) {
      REXBD_ERROR("pipeline cache: vertex declaration reads stream {}", slot);
      return nullptr;
    }
    if (!streamOfSlot[slot]) {
      const bool perInstance =
          state.instancing && slot != 0 && slot != kOmittedInputSlot;
      streams[streamCount] = {
          .bindingSlot = static_cast<u16>(slot),
          .stepRate = perInstance ? nri::VertexStreamStepRate::PER_INSTANCE
                                  : nri::VertexStreamStepRate::PER_VERTEX,
          .stride = state.vertexStrides[slot]};
      streamOfSlot[slot] = ++streamCount;
    }
    attribute.streamIndex = static_cast<u16>(streamOfSlot[slot] - 1);
  }
  const nri::VertexInputDesc vertexInput{
      .attributes = attributes.data(),
      .attributeNum = static_cast<u8>(attributes.size()),
      .streams = streams.data(),
      .streamNum = streamCount};

  const nri::MultisampleDesc multisample{.sampleMask = nri::ALL,
                                         .sampleNum = state.sampleCount};

  u32 writeMask = state.colorWriteEnable;
  if (ShaderHash(state.pixelShader) == kBDFurPSHash)
    writeMask &= ~static_cast<u32>(nri::ColorWriteBits::A);
  const nri::ColorAttachmentDesc color{
      .format = state.renderTargetFormat,
      .colorBlend = {state.srcBlend, state.destBlend, state.blendOp},
      .alphaBlend = {state.srcBlendAlpha, state.destBlendAlpha,
                     state.blendOpAlpha},
      .colorWriteMask = static_cast<nri::ColorWriteBits>(writeMask),
      .blendEnabled = state.alphaBlendEnable};

  nri::GraphicsPipelineDesc desc{};
  desc.pipelineLayout = layout;
  desc.vertexInput = &vertexInput;
  desc.multisample = &multisample;
  desc.shaders = shaders.data();
  desc.shaderNum = shaderCount;

  desc.inputAssembly.topology = state.primitiveTopology;
  if (state.primitiveTopology == nri::Topology::LINE_STRIP ||
      state.primitiveTopology == nri::Topology::TRIANGLE_STRIP)
    desc.inputAssembly.primitiveRestart = nri::PrimitiveRestart::INDICES_UINT16;

  desc.rasterization.depthBias = {
      .constant = static_cast<f32>(state.depthBias),
      .slope = state.slopeScaledDepthBias};
  desc.rasterization.fillMode = state.fillMode;
  desc.rasterization.cullMode = state.cullMode;
  desc.rasterization.frontCounterClockwise = state.frontCounterClockwise;

  auto &output = desc.outputMerger;
  if (state.renderTargetFormat != nri::Format::UNKNOWN) {
    output.colors = &color;
    output.colorNum = 1;
  }
  output.depthStencilFormat = state.depthStencilFormat;
  if (state.zEnable) {
    output.depth.compareOp = state.zFunc;
    output.depth.write = state.zWriteEnable;
  }
  if (state.stencilEnable) {
    output.stencil.front = {.compareOp = state.stencilFunc,
                            .failOp = state.stencilFail,
                            .passOp = state.stencilPass,
                            .depthFailOp = state.stencilZFail,
                            .writeMask = state.stencilWriteMask,
                            .compareMask = state.stencilMask};
    output.stencil.back = output.stencil.front;
    if (state.stencilTwoSided) {
      output.stencil.back.compareOp = state.stencilFuncCCW;
      output.stencil.back.failOp = state.stencilFailCCW;
      output.stencil.back.passOp = state.stencilPassCCW;
      output.stencil.back.depthFailOp = state.stencilZFailCCW;
    }
  }

  return CreateHostGraphicsPipeline(
      desc, std::format("pipeline {:016X} {:016X}",
                        ShaderHash(state.vertexShader),
                        ShaderHash(state.pixelShader)));
}

} // namespace

const nri::Pipeline *GetOrCreatePipeline(const PipelineState &state,
                                         bool *out_created) {
  REX_PROFILE_SCOPE("GetOrCreatePipeline");
  if (out_created)
    *out_created = false;
  const u64 key = HashPipelineState(state);
  {
    std::lock_guard lock(g_mutex);
    auto it = g_pipelines.find(key);
    if (it != g_pipelines.end())
      return it->second.get();
  }
  if (out_created)
    *out_created = true;
  auto p = Build(state);
  if (!p)
    return nullptr;
  std::lock_guard lock(g_mutex);
  // try_emplace handles a concurrent build of the same key (lock was dropped).
  auto [it, inserted] = g_pipelines.try_emplace(key, std::move(p));
  return it->second.get();
}

void ResetPipelineCache() {
  std::lock_guard lock(g_mutex);
  g_pipelines.clear();
}

std::filesystem::path CacheFilePath(std::string_view name) {
  std::filesystem::path root = REX_PATHS().cache_root.Get();
  if (root.empty())
    root = rex::platform::GetUserFolder();
  return root / name;
}

} // namespace bd::gpu
