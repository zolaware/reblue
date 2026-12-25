/**
 * @file    gpu/device_pipelines.cpp
 * @brief   Null texture descriptors, the pipeline layout every draw shares,
 *          and the fullscreen pipelines built from the renderer's own shader
 *          blobs.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "gpu/device.h"

#include <array>
#include <utility>

#include "core/logging.h"
#include "gpu/backend.h"
#include "gpu/format.h"
#include "gpu/frame.h"
#include "gpu/nri_interface.h"

#if defined(REBLUE_D3D12)
#include "src/gpu/shaders/hlsl/copy_vs.hlsl.dxil.h"
#include "src/gpu/shaders/hlsl/gamma_correction_ps.hlsl.dxil.h"
#else
#include "src/gpu/shaders/hlsl/copy_vs.hlsl.spirv.h"
#include "src/gpu/shaders/hlsl/gamma_correction_ps.hlsl.spirv.h"
#endif

namespace bd::gpu {

namespace {

constexpr nri::StageBits kDrawStages =
    nri::StageBits::VERTEX_SHADER | nri::StageBits::FRAGMENT_SHADER;
constexpr nri::DescriptorRangeBits kBindlessRange =
    nri::DescriptorRangeBits::PARTIALLY_BOUND |
    nri::DescriptorRangeBits::ARRAY |
    nri::DescriptorRangeBits::ALLOW_UPDATE_AFTER_SET;

// Past the last mip of any texture size.
constexpr f32 kMaxSamplerLOD = 16.0f;

nri::SamplerDesc ClampSamplerDesc(nri::Filter filter, nri::Filter mip) {
  nri::SamplerDesc desc{};
  desc.filters = {.min = filter, .mag = filter, .mip = mip};
  desc.addressModes = {nri::AddressMode::CLAMP_TO_EDGE,
                       nri::AddressMode::CLAMP_TO_EDGE,
                       nri::AddressMode::CLAMP_TO_EDGE};
  desc.mipMax = kMaxSamplerLOD;
  return desc;
}

bool BuildNullDescriptors(VideoState &s) {
  struct NullTexture {
    nri::TextureType type;
    nri::TextureView view;
    nri::Dim_t layers;
  };
  constexpr nri::Dim_t kCubeFaces = 6;
  std::array<NullTexture, kNullTextureDescriptorCount> kinds{};
  kinds[kNullTexture2DDescriptorIndex] = {nri::TextureType::TEXTURE_2D,
                                          nri::TextureView::TEXTURE, 1};
  kinds[kNullTexture3DDescriptorIndex] = {nri::TextureType::TEXTURE_3D,
                                          nri::TextureView::TEXTURE, 1};
  kinds[kNullTextureCubeDescriptorIndex] = {nri::TextureType::TEXTURE_2D,
                                            nri::TextureView::TEXTURE_CUBE,
                                            kCubeFaces};

  for (u32 i = 0; i < kNullTextureDescriptorCount; ++i) {
    nri::TextureDesc desc{};
    desc.type = kinds[i].type;
    desc.usage = nri::TextureUsageBits::SHADER_RESOURCE;
    desc.format = nri::Format::R8_UNORM;
    desc.width = 1;
    desc.height = 1;
    desc.depth = 1;
    desc.mipNum = 1;
    desc.layerNum = kinds[i].layers;
    desc.sampleNum = 1;
    s.null_textures[i] = CreateHostTexture(desc, "null-descriptor");
    s.null_texture_states[i] = kStateUndefined;
    if (!s.null_textures[i]) {
      REXBD_ERROR("Create null texture descriptor {} failed", i);
      return false;
    }

    // The swizzle makes every read zero, whatever the texel holds.
    nri::TextureViewDesc view{};
    view.texture = s.null_textures[i].get();
    view.type = kinds[i].view;
    view.format = desc.format;
    view.mipNum = nri::REMAINING;
    view.layerNum = nri::REMAINING;
    view.sliceNum = nri::REMAINING;
    view.components = {nri::ComponentSwizzle::ZERO, nri::ComponentSwizzle::ZERO,
                       nri::ComponentSwizzle::ZERO,
                       nri::ComponentSwizzle::ZERO};
    s.null_texture_views[i] = CreateHostTextureView(view, "null-descriptor");
    if (!s.null_texture_views[i]) {
      REXBD_ERROR("Create null texture view descriptor {} failed", i);
      return false;
    }
    s.texture_slots.Write(i, s.null_texture_views[i].get());
  }

  return true;
}

bool BuildReservedSampler(VideoState &s, u32 slot, nri::Filter filter,
                          NRIPtr<nri::Descriptor> &out) {
  nri::Descriptor *sampler = nullptr;
  const nri::Result result = NRIInterface::Get().CreateSampler(
      *s.device, ClampSamplerDesc(filter, filter), sampler);
  if (result != nri::Result::SUCCESS) {
    REXBD_ERROR("Create sampler for slot {} failed ({})", slot,
                static_cast<i32>(result));
    return false;
  }
  out.reset(sampler);
  s.sampler_slots.Write(slot, sampler);
  return true;
}

bool AllocateSet(VideoState &s, u32 index, nri::DescriptorSet *&out) {
  const nri::Result result = NRIInterface::Get().AllocateDescriptorSets(
      *s.descriptor_pool, *s.pipeline_layout, index, &out, 1, 0);
  if (result == nri::Result::SUCCESS)
    return true;
  REXBD_ERROR("Allocate descriptor set {} failed ({})", index,
              static_cast<i32>(result));
  return false;
}

} // namespace

bool BuildPipelineLayout(VideoState &s) {
  const nri::DescriptorRangeDesc textures{
      .baseRegisterIndex = 0,
      .descriptorNum = kBindlessTextureCount,
      .descriptorType = nri::DescriptorType::TEXTURE,
      .shaderStages = kDrawStages,
      .flags = kBindlessRange};
  const nri::DescriptorRangeDesc samplers{
      .baseRegisterIndex = 0,
      .descriptorNum = kBindlessSamplerCount,
      .descriptorType = nri::DescriptorType::SAMPLER,
      .shaderStages = kDrawStages,
      .flags = kBindlessRange};
  std::array<nri::DescriptorSetDesc, kDescriptorSetCount> sets{};
  for (u32 i = 0; i < kTextureSetCount; ++i)
    sets[i] = {.registerSpace = i, .ranges = &textures, .rangeNum = 1};
  sets[kSamplerSetIndex] = {
      .registerSpace = kSamplerSetIndex, .ranges = &samplers, .rangeNum = 1};

  // Vulkan numbers the root constants, root descriptors and root samplers of
  // the root space as one binding range: the counter is 0, the sampler is 1.
  const nri::RootConstantDesc constants{
      .registerIndex = g_vulkan ? 0u : 3u,
      .size = kHostConstantsOffset + kCopyPushConstantBlockSize,
      .shaderStages = kDrawStages};
  const nri::RootDescriptorDesc counter{
      .registerIndex = 0,
      .descriptorType = nri::DescriptorType::STORAGE_STRUCTURED_BUFFER,
      .shaderStages = nri::StageBits::FRAGMENT_SHADER};
  const auto constant_buffer = [](u32 index) {
    return nri::RootDescriptorDesc{
        .registerIndex = index,
        .descriptorType = nri::DescriptorType::CONSTANT_BUFFER,
        .shaderStages = kDrawStages};
  };
  std::array<nri::RootDescriptorDesc, kOcclusionCounterRoot + 1> descriptors{};
  for (u32 i = 0; i < kOcclusionCounterRoot; ++i)
    descriptors[i] = constant_buffer(i);
  descriptors[kOcclusionCounterRoot] = counter;

  // Excludes comparison state from the game's sampler cache.
  nri::RootSamplerDesc shadow{};
  shadow.registerIndex = g_vulkan ? 1 : 0;
  shadow.desc = ClampSamplerDesc(nri::Filter::LINEAR, nri::Filter::NEAREST);
  shadow.desc.compareOp = nri::CompareOp::LESS;
  shadow.shaderStages = nri::StageBits::FRAGMENT_SHADER;

  nri::PipelineLayoutDesc desc{};
  desc.rootRegisterSpace = kRootSpace;
  desc.rootConstants = &constants;
  desc.rootConstantNum = 1;
  desc.rootDescriptors = descriptors.data();
  desc.rootDescriptorNum = static_cast<u32>(descriptors.size());
  desc.rootSamplers = &shadow;
  desc.rootSamplerNum = 1;
  desc.descriptorSets = sets.data();
  desc.descriptorSetNum = static_cast<u32>(sets.size());
  desc.shaderStages = kDrawStages;
  nri::PipelineLayout *layout = nullptr;
  const nri::Result result =
      NRIInterface::Get().CreatePipelineLayout(*s.device, desc, layout);
  if (result != nri::Result::SUCCESS) {
    REXBD_ERROR("Create pipeline layout failed ({})",
                static_cast<i32>(result));
    return false;
  }
  s.pipeline_layout.reset(layout);

  nri::DescriptorSet *texture_set = nullptr;
  nri::DescriptorSet *sampler_set = nullptr;
  if (!AllocateSet(s, 0, texture_set) ||
      !AllocateSet(s, kSamplerSetIndex, sampler_set))
    return false;
  s.texture_slots.Init(texture_set, kBindlessTextureCount,
                       kNullTextureDescriptorCount);
  s.sampler_slots.Init(sampler_set, kBindlessSamplerCount,
                       kReservedSamplerCount);

  if (!BuildNullDescriptors(s))
    return false;

  // The linear slot on a same-size blit blurs the scene every frame, so the
  // host blits read the point slot.
  return BuildReservedSampler(s, kDefaultSamplerSlot, nri::Filter::LINEAR,
                              s.default_sampler) &&
         BuildReservedSampler(s, kPointSamplerSlot, nri::Filter::NEAREST,
                              s.point_sampler);
}

const nri::Pipeline *
FullscreenPipelines::GetOrCreate(const void *bytecode, u64 size,
                                 nri::Format format, const char *tag,
                                 FullscreenOutput output,
                                 nri::Sample_t samples) {
  for (const Entry &entry : entries_) {
    if (entry.bytecode == bytecode && entry.format == format &&
        entry.output == output && entry.samples == samples)
      return entry.pipeline.get();
  }

  const std::array shaders{
      ShaderStage(nri::StageBits::VERTEX_SHADER, REBLUE_SHADER_BLOB(copy_vs)),
      ShaderStage(nri::StageBits::FRAGMENT_SHADER, bytecode, size)};
  nri::MultisampleDesc multisample{};
  multisample.sampleMask = nri::ALL;
  multisample.sampleNum = samples;

  nri::ColorAttachmentDesc color{};
  color.format = format;
  color.colorWriteMask = output == FullscreenOutput::Copy
                             ? nri::ColorWriteBits::RGBA
                             : nri::ColorWriteBits::RGB;
  if (output == FullscreenOutput::MultiplyRGB) {
    color.colorBlend = {nri::BlendFactor::ZERO, nri::BlendFactor::SRC_COLOR,
                        nri::BlendOp::ADD};
    color.alphaBlend = {nri::BlendFactor::ZERO, nri::BlendFactor::ONE,
                        nri::BlendOp::ADD};
    color.blendEnabled = true;
  }

  nri::GraphicsPipelineDesc desc{};
  desc.pipelineLayout = Video::MainPipelineLayout();
  desc.inputAssembly.topology = nri::Topology::TRIANGLE_LIST;
  desc.rasterization.fillMode = nri::FillMode::SOLID;
  desc.rasterization.cullMode = nri::CullMode::NONE;
  desc.multisample = &multisample;
  desc.shaders = shaders.data();
  desc.shaderNum = static_cast<u32>(shaders.size());
  if (IsDepthFormat(format)) {
    desc.outputMerger.depth.compareOp = nri::CompareOp::ALWAYS;
    desc.outputMerger.depth.write = true;
    desc.outputMerger.depthStencilFormat = format;
  } else {
    desc.outputMerger.colors = &color;
    desc.outputMerger.colorNum = 1;
  }
  auto pipeline = CreateHostGraphicsPipeline(desc, tag);
  if (!pipeline)
    return nullptr;
  entries_.push_back({bytecode, format, output, samples, std::move(pipeline)});
  return entries_.back().pipeline.get();
}

// Runs again after each swap chain rebuild, with the GPU idle.
bool BuildCopyPipeline(VideoState &s) {
  if (s.swap_chain.format == nri::Format::UNKNOWN)
    return true;
  const nri::Pipeline *pipeline = s.fullscreen_pipelines.GetOrCreate(
      REBLUE_SHADER_BLOB(gamma_correction_ps), s.swap_chain.format,
      "gamma-correction");
  if (!pipeline)
    return false;
  s.gamma_correction_pipeline = pipeline;
  return true;
}

} // namespace bd::gpu
