/**
 * @file    gpu/device_pipelines.cpp
 * @brief   Null texture descriptors, the pipeline layout every draw shares,
 *          and the copy and resolve pipelines built from the renderer's own
 *          shader blobs.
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
#include "gpu/bindless_allocator.h"
#include "gpu/format.h"
#include "gpu/frame.h"
#include "gpu/nri_interface.h"

#if defined(REBLUE_D3D12)
#include "src/gpu/shaders/hlsl/ao_blur_ps.hlsl.dxil.h"
#include "src/gpu/shaders/hlsl/ao_composite_ps.hlsl.dxil.h"
#include "src/gpu/shaders/hlsl/ao_occlusion_ps.hlsl.dxil.h"
#include "src/gpu/shaders/hlsl/copy_color_ps.hlsl.dxil.h"
#include "src/gpu/shaders/hlsl/copy_depth_ps.hlsl.dxil.h"
#include "src/gpu/shaders/hlsl/copy_vs.hlsl.dxil.h"
#include "src/gpu/shaders/hlsl/gtao_occlusion_ps.hlsl.dxil.h"
#include "src/gpu/shaders/hlsl/gamma_correction_ps.hlsl.dxil.h"
#include "src/gpu/shaders/hlsl/resolve_msaa_color_2x.hlsl.dxil.h"
#include "src/gpu/shaders/hlsl/resolve_msaa_color_4x.hlsl.dxil.h"
#include "src/gpu/shaders/hlsl/resolve_msaa_color_8x.hlsl.dxil.h"
#include "src/gpu/shaders/hlsl/resolve_msaa_depth_2x.hlsl.dxil.h"
#include "src/gpu/shaders/hlsl/resolve_msaa_depth_4x.hlsl.dxil.h"
#include "src/gpu/shaders/hlsl/resolve_msaa_depth_8x.hlsl.dxil.h"
#else
#include "src/gpu/shaders/hlsl/ao_blur_ps.hlsl.spirv.h"
#include "src/gpu/shaders/hlsl/ao_composite_ps.hlsl.spirv.h"
#include "src/gpu/shaders/hlsl/ao_occlusion_ps.hlsl.spirv.h"
#include "src/gpu/shaders/hlsl/copy_color_ps.hlsl.spirv.h"
#include "src/gpu/shaders/hlsl/copy_depth_ps.hlsl.spirv.h"
#include "src/gpu/shaders/hlsl/copy_vs.hlsl.spirv.h"
#include "src/gpu/shaders/hlsl/gtao_occlusion_ps.hlsl.spirv.h"
#include "src/gpu/shaders/hlsl/gamma_correction_ps.hlsl.spirv.h"
#include "src/gpu/shaders/hlsl/resolve_msaa_color_2x.hlsl.spirv.h"
#include "src/gpu/shaders/hlsl/resolve_msaa_color_4x.hlsl.spirv.h"
#include "src/gpu/shaders/hlsl/resolve_msaa_color_8x.hlsl.spirv.h"
#include "src/gpu/shaders/hlsl/resolve_msaa_depth_2x.hlsl.spirv.h"
#include "src/gpu/shaders/hlsl/resolve_msaa_depth_4x.hlsl.spirv.h"
#include "src/gpu/shaders/hlsl/resolve_msaa_depth_8x.hlsl.spirv.h"
#endif

namespace bd::gpu {

namespace {

constexpr nri::StageBits kDrawStages =
    nri::StageBits::VERTEX_SHADER | nri::StageBits::FRAGMENT_SHADER;
constexpr nri::DescriptorRangeBits kBindlessRange =
    nri::DescriptorRangeBits::PARTIALLY_BOUND |
    nri::DescriptorRangeBits::ARRAY |
    nri::DescriptorRangeBits::ALLOW_UPDATE_AFTER_SET;

// Sampler slots the host passes read. Slot 0 is the D3D9 reset state.
constexpr u32 kDefaultSamplerSlot = 0;
constexpr u32 kPointSamplerSlot = 1;

// Past the last mip of any texture size.
constexpr f32 kMaxSamplerLOD = 16.0f;

constexpr nri::ShaderDesc PixelShader(const void *bytecode, u64 size) {
  return {.stage = nri::StageBits::FRAGMENT_SHADER,
          .bytecode = bytecode,
          .size = size,
          .entryPointName = "main"};
}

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

  std::array<const nri::Descriptor *, kNullTextureDescriptorCount> views{};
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
    views[i] = s.null_texture_views[i].get();
  }

  const nri::UpdateDescriptorRangeDesc update{
      .descriptorSet = s.texture_descriptor_set,
      .rangeIndex = 0,
      .baseDescriptor = 0,
      .descriptors = views.data(),
      .descriptorNum = kNullTextureDescriptorCount};
  NRIInterface::Get().UpdateDescriptorRanges(&update, 1);
  return true;
}

bool BuildReservedSampler(VideoState &s, u32 slot, nri::Filter filter,
                          NRIPtr<nri::Descriptor> &out) {
  const auto &nri = NRIInterface::Get();
  nri::Descriptor *sampler = nullptr;
  const nri::Result result =
      nri.CreateSampler(*s.device, ClampSamplerDesc(filter, filter), sampler);
  if (result != nri::Result::SUCCESS) {
    REXBD_ERROR("Create sampler for slot {} failed ({})", slot,
                static_cast<i32>(result));
    return false;
  }
  out.reset(sampler);
  const nri::Descriptor *const descriptor = sampler;
  const nri::UpdateDescriptorRangeDesc update{
      .descriptorSet = s.sampler_descriptor_set,
      .rangeIndex = 0,
      .baseDescriptor = slot,
      .descriptors = &descriptor,
      .descriptorNum = 1};
  nri.UpdateDescriptorRanges(&update, 1);
  s.sampler_descriptor_used[slot] = true;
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

constexpr nri::ColorAttachmentDesc CopyOutput(nri::Format format) {
  return {.format = format, .colorWriteMask = nri::ColorWriteBits::RGBA};
}

// Multiplies the scene color by the occlusion term, or with view set replaces
// it. Alpha is never written.
constexpr nri::ColorAttachmentDesc AOCompositeOutput(nri::Format format,
                                                     bool view) {
  nri::ColorAttachmentDesc output{.format = format,
                                  .colorWriteMask = nri::ColorWriteBits::RGB};
  if (!view) {
    output.colorBlend = {nri::BlendFactor::ZERO, nri::BlendFactor::SRC_COLOR,
                         nri::BlendOp::ADD};
    output.alphaBlend = {nri::BlendFactor::ZERO, nri::BlendFactor::ONE,
                         nri::BlendOp::ADD};
    output.blendEnabled = true;
  }
  return output;
}

// A null 'color' makes the pass write depth in 'depth_format'.
NRIPtr<nri::Pipeline>
BuildFullscreenPipeline(VideoState &s, const nri::ShaderDesc &ps,
                        const nri::ColorAttachmentDesc *color,
                        nri::Format depth_format, const char *tag,
                        nri::Sample_t samples = 1) {
  const std::array shaders{
      nri::ShaderDesc{.stage = nri::StageBits::VERTEX_SHADER,
                      .bytecode = REBLUE_BLOB_SYMBOL(copy_vs),
                      .size = sizeof(REBLUE_BLOB_SYMBOL(copy_vs)),
                      .entryPointName = "main"},
      ps};
  nri::MultisampleDesc multisample{};
  multisample.sampleMask = nri::ALL;
  multisample.sampleNum = samples;

  nri::GraphicsPipelineDesc desc{};
  desc.pipelineLayout = s.pipeline_layout.get();
  desc.inputAssembly.topology = nri::Topology::TRIANGLE_LIST;
  desc.rasterization.fillMode = nri::FillMode::SOLID;
  desc.rasterization.cullMode = nri::CullMode::NONE;
  desc.multisample = &multisample;
  desc.shaders = shaders.data();
  desc.shaderNum = static_cast<u32>(shaders.size());
  if (color) {
    desc.outputMerger.colors = color;
    desc.outputMerger.colorNum = 1;
  } else {
    desc.outputMerger.depth.compareOp = nri::CompareOp::ALWAYS;
    desc.outputMerger.depth.write = true;
    desc.outputMerger.depthStencilFormat = depth_format;
  }
  return CreateHostGraphicsPipeline(desc, tag);
}

NRIPtr<nri::Pipeline> BuildColorPipeline(VideoState &s,
                                         const nri::ShaderDesc &ps,
                                         nri::Format format, const char *tag) {
  const nri::ColorAttachmentDesc output = CopyOutput(format);
  return BuildFullscreenPipeline(s, ps, &output, nri::Format::UNKNOWN, tag);
}

NRIPtr<nri::Pipeline> BuildDepthPipeline(VideoState &s,
                                         const nri::ShaderDesc &ps,
                                         nri::Format format, const char *tag) {
  return BuildFullscreenPipeline(s, ps, nullptr, format, tag);
}

u64 AOCompositeKey(nri::Format format, nri::Sample_t samples, bool view) {
  return (static_cast<u64>(format) << 16) | (static_cast<u64>(samples) << 1) |
         (view ? 1u : 0u);
}

const nri::Pipeline *GetOrCreateAOPipeline(VideoState &s,
                                           NRIPtr<nri::Pipeline> &pipeline,
                                           const nri::ShaderDesc &ps,
                                           const char *tag) {
  if (!pipeline)
    pipeline = BuildColorPipeline(s, ps, kAOFormat, tag);
  return pipeline.get();
}

// Resolve shader of each sample count, 2 then 4 then 8.
constexpr u32 kMSAATierCount = 3;
constexpr std::array<nri::ShaderDesc, kMSAATierCount> kResolveMSAAColor{
    PixelShader(REBLUE_SHADER_BLOB(resolve_msaa_color_2x)),
    PixelShader(REBLUE_SHADER_BLOB(resolve_msaa_color_4x)),
    PixelShader(REBLUE_SHADER_BLOB(resolve_msaa_color_8x))};
constexpr std::array<nri::ShaderDesc, kMSAATierCount> kResolveMSAADepth{
    PixelShader(REBLUE_SHADER_BLOB(resolve_msaa_depth_2x)),
    PixelShader(REBLUE_SHADER_BLOB(resolve_msaa_depth_4x)),
    PixelShader(REBLUE_SHADER_BLOB(resolve_msaa_depth_8x))};

// Index into the tables above, or -1.
i32 MSAATierIndex(nri::Sample_t count) {
  switch (count) {
  case 2:
    return 0;
  case 4:
    return 1;
  case 8:
    return 2;
  default:
    return -1;
  }
}

// What s.gamma_correction_pipeline was built for.
nri::Format g_gammaFormat = nri::Format::UNKNOWN;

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

  if (!AllocateSet(s, 0, s.texture_descriptor_set) ||
      !AllocateSet(s, kSamplerSetIndex, s.sampler_descriptor_set))
    return false;

  s.descriptor_slot_used.assign(kBindlessTextureCount, false);
  for (u32 i = 0; i < kNullTextureDescriptorCount; ++i)
    s.descriptor_slot_used[i] = true;
  if (!BuildNullDescriptors(s))
    return false;

  // The linear slot on a same-size blit blurs the scene every frame, so the
  // host blits read the point slot.
  s.sampler_descriptor_used.assign(kBindlessSamplerCount, false);
  return BuildReservedSampler(s, kDefaultSamplerSlot, nri::Filter::LINEAR,
                              s.default_sampler) &&
         BuildReservedSampler(s, kPointSamplerSlot, nri::Filter::NEAREST,
                              s.point_sampler);
}

// Runs again after each swap chain rebuild, with the GPU idle.
bool BuildCopyPipeline(VideoState &s) {
  const nri::Format format = s.swap_chain.format;
  if (format == nri::Format::UNKNOWN ||
      (s.gamma_correction_pipeline && format == g_gammaFormat))
    return true;
  auto pipeline = BuildColorPipeline(
      s, PixelShader(REBLUE_SHADER_BLOB(gamma_correction_ps)), format,
      "gamma-correction");
  if (!pipeline)
    return false;
  s.gamma_correction_pipeline = std::move(pipeline);
  g_gammaFormat = format;
  return true;
}

const nri::Pipeline *GetOrCreateCopyDepthPipeline(VideoState &s,
                                                  nri::Format fmt) {
  if (!IsDepthFormat(fmt))
    return nullptr;
  auto it = s.copy_depth_pipelines_by_format.find(fmt);
  if (it != s.copy_depth_pipelines_by_format.end())
    return it->second.get();
  auto pipeline = BuildDepthPipeline(
      s, PixelShader(REBLUE_SHADER_BLOB(copy_depth_ps)), fmt, "copy-depth");
  if (!pipeline)
    return nullptr;
  return s.copy_depth_pipelines_by_format.emplace(fmt, std::move(pipeline))
      .first->second.get();
}

// D3DDevice_Resolve targets can be any format, and one pipeline cannot cover
// all of them.
const nri::Pipeline *GetOrCreateResolvePipeline(VideoState &s,
                                                nri::Format format) {
  auto it = s.resolve_pipelines_by_format.find(format);
  if (it != s.resolve_pipelines_by_format.end())
    return it->second.get();
  auto pipeline = BuildColorPipeline(
      s, PixelShader(REBLUE_SHADER_BLOB(copy_color_ps)), format, "resolve");
  if (!pipeline)
    return nullptr;
  return s.resolve_pipelines_by_format.emplace(format, std::move(pipeline))
      .first->second.get();
}

// Renders single-sample, reading the multisampled source as a Texture2DMS.
const nri::Pipeline *GetOrCreateResolveMSAAPipeline(VideoState &s,
                                                    nri::Format dst_format,
                                                    nri::Sample_t src_samples,
                                                    bool depth) {
  const i32 tier = MSAATierIndex(src_samples);
  if (tier < 0)
    return nullptr;
  const u64 key = (static_cast<u64>(dst_format) << 8) |
                  (static_cast<u64>(tier) << 1) | (depth ? 1u : 0u);
  auto it = s.resolve_msaa_pipelines.find(key);
  if (it != s.resolve_msaa_pipelines.end())
    return it->second.get();

  auto pipeline =
      depth ? BuildDepthPipeline(s, kResolveMSAADepth[tier], dst_format,
                                 "resolve-msaa")
            : BuildColorPipeline(s, kResolveMSAAColor[tier], dst_format,
                                 "resolve-msaa");
  if (!pipeline)
    return nullptr;
  return s.resolve_msaa_pipelines.emplace(key, std::move(pipeline))
      .first->second.get();
}

const nri::Pipeline *GetOrCreateAOOcclusionPipeline(VideoState &s, bool gtao) {
  if (gtao) {
    return GetOrCreateAOPipeline(
        s, s.gtao_occlusion_pipeline,
        PixelShader(REBLUE_SHADER_BLOB(gtao_occlusion_ps)), "gtao-occlusion");
  }
  return GetOrCreateAOPipeline(s, s.ao_occlusion_pipeline,
                               PixelShader(REBLUE_SHADER_BLOB(ao_occlusion_ps)),
                               "ao-occlusion");
}

const nri::Pipeline *GetOrCreateAOBlurPipeline(VideoState &s) {
  return GetOrCreateAOPipeline(s, s.ao_blur_pipeline,
                               PixelShader(REBLUE_SHADER_BLOB(ao_blur_ps)),
                               "ao-blur");
}

const nri::Pipeline *
GetOrCreateAOCompositePipeline(VideoState &s, nri::Format format,
                               nri::Sample_t samples, bool view) {
  const u64 key = AOCompositeKey(format, samples, view);
  auto it = s.ao_composite_pipelines.find(key);
  if (it != s.ao_composite_pipelines.end())
    return it->second.get();
  const nri::ColorAttachmentDesc output = AOCompositeOutput(format, view);
  auto pipeline = BuildFullscreenPipeline(
      s, PixelShader(REBLUE_SHADER_BLOB(ao_composite_ps)), &output,
      nri::Format::UNKNOWN, "ao-composite", samples);
  if (!pipeline)
    return nullptr;
  return s.ao_composite_pipelines.emplace(key, std::move(pipeline))
      .first->second.get();
}

} // namespace bd::gpu
