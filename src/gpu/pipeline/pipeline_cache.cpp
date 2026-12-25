/**
 * @file    gpu/pipeline/pipeline_cache.cpp
 * @brief   Cache of pipelines keyed by PipelineState::Hash. Every PSO uses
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
#include <chrono>
#include <condition_variable>
#include <format>
#include <span>
#include <utility>

#include <rex/hash.h>
#include <rex/path_settings.h>
#include <rex/platform/file.h>
#include <rex/platform/perf.h>
#include <rex/platform/thread.h>
#include <rex/string/text.h>

#include "core/logging.h"
#include "gpu/device.h"
#include "gpu/occlusion.h"
#include "gpu/shaders/shader_cache.h"

namespace bd::gpu {

namespace {
constexpr u32 kMaxVertexSlots = 16;
// Holds the inputs a declaration omits, see CreateVertexDeclaration.
constexpr u32 kOmittedInputSlot = 15;

constexpr auto kSaveInterval = std::chrono::seconds(60);
constexpr std::string_view kVulkanCacheFile = "vulkan_pipeline_cache.bin";

// Null when the driver refuses the data. An empty blob makes an empty cache.
nri::PipelineCache *CreateVulkanCache(nri::Device &device,
                                      std::span<const u8> blob) {
  nri::PipelineCache *cache = nullptr;
  const nri::PipelineCacheDesc desc{
      .data = blob.empty() ? nullptr : blob.data(), .size = blob.size()};
  if (NRIInterface::Get().CreatePipelineCache(device, desc, cache) !=
      nri::Result::SUCCESS)
    return nullptr;
  return cache;
}

u64 CacheDataSize(nri::PipelineCache &cache) {
  u64 size = 0;
  if (NRIInterface::Get().GetPipelineCacheData(cache, nullptr, size) !=
      nri::Result::SUCCESS)
    return 0;
  return size;
}
} // namespace

// Size tripwire next to the raw-byte hash: forces a deliberate review on any
// PipelineState field add/remove/reorder. Replace the literal if the struct
// legitimately changes (and update the CSV schema + regenerate the PSO cache).
static_assert(sizeof(PipelineState) == 0x55,
              "PipelineState size changed: update MissCapture::Visit + "
              "tools/shader_cache/pso_cache_to_header.py and regenerate "
              "cache/pipeline_state_cache.h.");

void PipelineState::Sanitize() {
  // No color render target -> the output merger color path is inactive, so
  // renderTargetCount is 0. A PSO that enables blend (or a color write mask)
  // against slot 0 while its RTV format is UNKNOWN is rejected by
  // CreateGraphicsPipelineState (mirrors the depth rule below). Depth-only
  // passes (shadow, z-prepass) reach here with the guest's blend register
  // shadow still set, so neutralize it and the depth-only PSO is valid.
  if (renderTargetFormat == nri::Format::UNKNOWN) {
    alphaBlendEnable = false;
    colorWriteEnable = 0;
  }

  if (!alphaBlendEnable) {
    srcBlend = nri::BlendFactor::ONE;
    destBlend = nri::BlendFactor::ZERO;
    blendOp = nri::BlendOp::ADD;
    srcBlendAlpha = nri::BlendFactor::ONE;
    destBlendAlpha = nri::BlendFactor::ZERO;
    blendOpAlpha = nri::BlendOp::ADD;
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
    srcBlendAlpha = remap_alpha(srcBlendAlpha);
    destBlendAlpha = remap_alpha(destBlendAlpha);
  }

  // No depth stencil target -> depth unit cannot run, and leaving it enabled
  // trips #680. Disabling is correct: reads of an absent buffer are undefined.
  if (depthStencilFormat == nri::Format::UNKNOWN) {
    zEnable = false;
    stencilEnable = false;
  }

  if (!zEnable) {
    zWriteEnable = false;
    zFunc = nri::CompareOp::ALWAYS;
    depthBias = 0;
    slopeScaledDepthBias = 0.0f;
  }

  if (!stencilEnable) {
    stencilTwoSided = false;
    stencilFunc = nri::CompareOp::ALWAYS;
    stencilFail = nri::StencilOp::KEEP;
    stencilZFail = nri::StencilOp::KEEP;
    stencilPass = nri::StencilOp::KEEP;
    stencilFuncCCW = nri::CompareOp::ALWAYS;
    stencilFailCCW = nri::StencilOp::KEEP;
    stencilZFailCCW = nri::StencilOp::KEEP;
    stencilPassCCW = nri::StencilOp::KEEP;
    stencilMask = 0xFFu;
    stencilWriteMask = 0xFFu;
    stencilRef = 0;
  } else if (!stencilTwoSided) {
    // Two-sided off: back face fields are dead, so mirror front into back.
    stencilFuncCCW = stencilFunc;
    stencilFailCCW = stencilFail;
    stencilZFailCCW = stencilZFail;
    stencilPassCCW = stencilPass;
  }
}

u64 PipelineState::Hash() const {
  return rex::HashXXH3(
      std::span<const u8>(reinterpret_cast<const u8 *>(this), sizeof(*this)));
}

PipelineCache &PipelineCache::Get() {
  static PipelineCache &cache = *new PipelineCache();
  return cache;
}

NRIPtr<nri::Pipeline> PipelineCache::Build(const PipelineState &state) {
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

const nri::Pipeline *PipelineCache::GetOrCreate(const PipelineState &state,
                                                bool *out_created) {
  REX_PROFILE_SCOPE("GetOrCreatePipeline");
  if (out_created)
    *out_created = false;
  const u64 key = state.Hash();
  {
    std::lock_guard lock(mutex_);
    auto it = pipelines_.find(key);
    if (it != pipelines_.end())
      return it->second.get();
  }
  if (out_created)
    *out_created = true;
  auto p = Build(state);
  if (!p)
    return nullptr;
  std::lock_guard lock(mutex_);
  // try_emplace handles a concurrent build of the same key (lock was dropped).
  auto [it, inserted] = pipelines_.try_emplace(key, std::move(p));
  return it->second.get();
}

void PipelineCache::Reset() {
  std::lock_guard lock(mutex_);
  pipelines_.clear();
}

std::filesystem::path PipelineCache::FilePath(std::string_view name) {
  std::filesystem::path root = REX_PATHS().cache_root.Get();
  if (root.empty())
    root = rex::platform::GetUserFolder();
  return root / name;
}

void PipelineCache::InitVulkanCache(nri::Device &device) {
  StopSaver();

  const auto path = FilePath(kVulkanCacheFile);
  std::vector<u8> blob;
  if (auto bytes = rex::platform::ReadHostFile(path))
    blob = std::move(*bytes);
  nri::PipelineCache *cache = nullptr;
  if (blob.empty()) {
    REXBD_INFO("vulkan pipeline cache: none at {}",
               rex::string::PathToUTF8(path));
  } else {
    cache = CreateVulkanCache(device, blob);
    REXBD_INFO("vulkan pipeline cache: {} {} bytes from {}",
               cache ? "accepted" : "rejected", blob.size(),
               rex::string::PathToUTF8(path));
  }

  if (!cache)
    cache = CreateVulkanCache(device, {});
  if (!cache) {
    REXBD_WARN("vulkan pipeline cache: not created, pipelines build without it");
    return;
  }

  std::lock_guard lock(saveMutex_);
  savedSize_ = CacheDataSize(*cache);
  {
    std::unique_lock cacheLock(vulkanCacheMutex_);
    vulkanCache_ = cache;
  }
  saver_ = rex::platform::Spawn(
      "vulkan pipeline cache",
      [this](const std::stop_token &stop) { SaverLoop(stop); });
}

nri::Result PipelineCache::CreatePipeline(nri::Device &device,
                                          nri::GraphicsPipelineDesc desc,
                                          nri::Pipeline *&pipeline) {
  std::shared_lock lock(vulkanCacheMutex_);
  desc.cache = vulkanCache_;
  return NRIInterface::Get().CreateGraphicsPipeline(device, desc, pipeline);
}

void PipelineCache::ShutdownVulkanCache() {
  StopSaver();
  SaveIfGrown();
}

// Empty unless the cache grew since the last save.
std::vector<u8> PipelineCache::ReadGrownCacheData() {
  std::unique_lock lock(vulkanCacheMutex_);
  if (!vulkanCache_)
    return {};
  u64 size = CacheDataSize(*vulkanCache_);
  if (size <= savedSize_)
    return {};
  std::vector<u8> data(size);
  if (NRIInterface::Get().GetPipelineCacheData(*vulkanCache_, data.data(),
                                               size) != nri::Result::SUCCESS)
    return {};
  data.resize(size);
  return data;
}

void PipelineCache::SaveIfGrown() {
  std::lock_guard lock(saveMutex_);
  const std::vector<u8> data = ReadGrownCacheData();
  if (data.empty())
    return;

  const auto path = FilePath(kVulkanCacheFile);
  if (const auto written = rex::platform::WriteHostFile(path, data);
      !written) {
    REXBD_WARN("vulkan pipeline cache: not written: {}",
               written.error().GetDescription());
    return;
  }
  savedSize_ = data.size();
  REXBD_DEBUG("vulkan pipeline cache: saved {} bytes to {}", data.size(),
              rex::string::PathToUTF8(path));
}

void PipelineCache::SaverLoop(const std::stop_token &stop) {
  std::mutex waitMutex;
  std::condition_variable_any wake;
  std::unique_lock lock(waitMutex);
  while (!stop.stop_requested()) {
    wake.wait_for(lock, stop, kSaveInterval, [] { return false; });
    if (stop.stop_requested())
      break;
    SaveIfGrown();
  }
}

void PipelineCache::StopSaver() {
  std::jthread saver;
  {
    std::lock_guard lock(saveMutex_);
    saver.swap(saver_);
  }
  if (!saver.joinable())
    return;
  saver.request_stop();
  saver.join();
}

} // namespace bd::gpu
