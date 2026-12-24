/**
 * @file    gpu/device_resources.cpp
 * @brief   Host buffer, texture and pipeline creation with the null backing
 *          check, the geometry heap choice, the index patterns for quad lists
 *          and triangle fans, and the debug fallback texture.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "gpu/device.h"

#include <algorithm>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>

#include <rex/math.h>

#include "core/logging.h"
#include "gpu/backend.h"
#include "gpu/format.h"
#include "gpu/frame.h"
#include "gpu/pipeline/vulkan_pipeline_cache.h"

namespace bd::gpu {

namespace {
// The pattern index buffer holds the quads first and the fan triangles after.
constexpr u32 kPatternMaxQuads = 16384;
constexpr u32 kPatternMaxFanTriangles = 1024;
constexpr u32 kFanPatternStart = kPatternMaxQuads * 6;
constexpr u32 kPatternIndexCount =
    kFanPatternStart + kPatternMaxFanTriangles * 3;

// Quad q's four vertices {4q..4q+3} become {4q+0,4q+1,4q+2, 4q+0,4q+2,4q+3}.
// Fan triangle t becomes {0,t+1,t+2}, with the winding of the fan.
// Fixed capacity, built once: rebuilding mid-frame would free a buffer the
// open command list still references.
nri::Buffer *PatternIndexBuffer() {
  static NRIPtr<nri::Buffer> s_buffer;
  static std::once_flag s_once;
  std::call_once(s_once, []() {
    if (!Video::HostDevice())
      return;
    s_buffer = CreateHostBuffer({.size = kPatternIndexCount * sizeof(u32),
                                 .usage = nri::BufferUsageBits::INDEX},
                                GeometryMemory(GeometryClass::Static),
                                "pattern-ib");
    if (!s_buffer)
      return;
    const auto &nri = NRIInterface::Get();
    auto *mapped =
        static_cast<u32 *>(nri.MapBuffer(*s_buffer, 0, nri::WHOLE_SIZE));
    if (!mapped) {
      REXBD_ERROR("PatternIndexBuffer: map failed, quad list and triangle fan "
                  "draws will be skipped");
      s_buffer.reset();
      return;
    }
    for (u32 q = 0; q < kPatternMaxQuads; ++q) {
      const u32 v = q * 4;
      u32 *o = mapped + q * 6;
      o[0] = v + 0;
      o[1] = v + 1;
      o[2] = v + 2;
      o[3] = v + 0;
      o[4] = v + 2;
      o[5] = v + 3;
    }
    for (u32 t = 0; t < kPatternMaxFanTriangles; ++t) {
      u32 *o = mapped + kFanPatternStart + t * 3;
      o[0] = 0;
      o[1] = t + 1;
      o[2] = t + 2;
    }
    nri.UnmapBuffer(*s_buffer);
  });
  return s_buffer.get();
}

} // namespace

bool FinishCreate(nri::Result result, nri::Object *object, const char *kind,
                  std::string_view tag) {
  if (result != nri::Result::SUCCESS) {
    REXBD_ERROR("Creating {} '{}' failed with result {}", kind, tag,
                static_cast<i32>(result));
    // Every create fails on a removed device, so the loss is reported here
    // instead of at the first null resource.
    if (!ReportDeviceLostResult(result, kind))
      CheckDeviceRemoved(kind);
    return false;
  }
  NRIInterface::Get().SetDebugName(object, std::string(tag).c_str());
  return true;
}

GuestTexture *GetOrCreateDebugTexture() {
  auto &s = state();
  std::lock_guard lock(s.mutex);
  if (s.debug_texture)
    return s.debug_texture;
  if (!s.ready || !BeginCommandList(s))
    return nullptr;

  auto *t = new GuestTexture(ResourceType::RenderTarget);
  t->SetSize(4, 4);
  t->format = nri::Format::RGBA8_UNORM;
  t->mipLevels = 1;
  t->SetViewDimension(TextureDimension::k2D);

  t->textureHolder = CreateHostTexture(
      HostTextureDesc(t->format, t->hostWidth, t->hostHeight),
      "debug-fallback");
  if (!t->textureHolder) {
    delete t;
    return nullptr;
  }
  t->SetTexture(t->textureHolder.get());

  // The slot comes last, so a failure has none to give back.
  const Attachment target = t->Target();
  if (!target || BindTextureSRVLocked(s, t) == kInvalidDescriptorIndex) {
    REXBD_ERROR("GetOrCreateDebugTexture: no view or bindless slot for the "
                "fallback texture");
    delete t;
    return nullptr;
  }

  s.command_list->SetTargets(target, {});
  s.command_list->ClearColor({1.0f, 1.0f, 1.0f, 1.0f});
  s.command_list->ClearTargets();
  s.command_list->Transition(*t, kStateShaderRead);
  s.draw_framebuffer_bound = false;

  s.debug_texture = t;
  return s.debug_texture;
}

Video::IndexPattern Video::QuadListPattern(u32 vertexCount) {
  const u32 quads = std::min(vertexCount / 4, kPatternMaxQuads);
  return {PatternIndexBuffer(), 0, quads * 6};
}

Video::IndexPattern Video::TriangleFanPattern(u32 vertexCount) {
  u32 triangles = vertexCount > 2 ? vertexCount - 2 : 0;
  if (triangles > kPatternMaxFanTriangles) {
    REXBD_WARN_FIRST(4, "TriangleFanPattern: fan of {} vertices cut to {}",
                     vertexCount, kPatternMaxFanTriangles + 2);
    triangles = kPatternMaxFanTriangles;
  }
  return {PatternIndexBuffer(), kFanPatternStart, triangles * 3};
}

NRIPtr<nri::Buffer> CreateHostBuffer(const nri::BufferDesc &desc,
                                     nri::MemoryLocation location,
                                     const char *tag) {
  // The NRI heap macros expand to a null memory object with the location as the
  // offset.
  return CreateHostObject<nri::Buffer>(
      "buffer", tag, [&](nri::Device &device, nri::Buffer *&buffer) {
        return NRIInterface::Get().CreatePlacedBuffer(
            device, nullptr, static_cast<u64>(location), desc, buffer);
      });
}

NRIPtr<nri::Texture> CreateHostTexture(const nri::TextureDesc &desc,
                                       std::string_view tag) {
  nri::TextureDesc cleared = desc;
  const bool depth =
      (desc.usage & nri::TextureUsageBits::DEPTH_STENCIL_ATTACHMENT) != 0;
  const bool color =
      (desc.usage & nri::TextureUsageBits::COLOR_ATTACHMENT) != 0;
  if (depth)
    cleared.optimizedClearValue.depthStencil = {1.0f, 0};

  return CreateHostObject<nri::Texture>(
      "texture", tag, [&](nri::Device &device, nri::Texture *&texture) {
        const auto &nri = NRIInterface::Get();
        // Legacy D3D12 barriers cannot discard, and a suballocated attachment
        // needs a discard or a clear of each subresource before its first use.
        const bool committed =
            !g_vulkan && (depth || color) &&
            (desc.mipNum > 1 || desc.layerNum > 1) &&
            !nri.GetDeviceDesc(device).features.enhancedBarriers;
        const nri::Result result =
            committed ? nri.CreateCommittedTexture(
                            device, nri::MemoryLocation::DEVICE, 0.0f, cleared,
                            texture)
                      : nri.CreatePlacedTexture(device, NriDeviceHeap, cleared,
                                                texture);
        if (result != nri::Result::SUCCESS)
          REXBD_ERROR("CreateHostTexture({}): {}x{} fmt={}", tag, desc.width,
                      desc.height, static_cast<u32>(desc.format));
        return result;
      });
}

NRIPtr<nri::Descriptor> CreateHostTextureView(const nri::TextureViewDesc &desc,
                                              const char *tag) {
  return CreateHostObject<nri::Descriptor>(
      "texture view", tag, [&](nri::Device &, nri::Descriptor *&view) {
        return NRIInterface::Get().CreateTextureView(desc, view);
      });
}

NRIPtr<nri::Descriptor> CreateHostBufferView(const nri::BufferViewDesc &desc,
                                             const char *tag) {
  return CreateHostObject<nri::Descriptor>(
      "buffer view", tag, [&](nri::Device &, nri::Descriptor *&view) {
        return NRIInterface::Get().CreateBufferView(desc, view);
      });
}

NRIPtr<nri::Fence> CreateHostFence(u64 initial, const char *tag) {
  return CreateHostObject<nri::Fence>(
      "fence", tag, [&](nri::Device &device, nri::Fence *&fence) {
        return NRIInterface::Get().CreateFence(
            device, {.initialValue = initial}, fence);
      });
}

NRIPtr<nri::Pipeline>
CreateHostGraphicsPipeline(const nri::GraphicsPipelineDesc &desc,
                           std::string_view tag) {
  return CreateHostObject<nri::Pipeline>(
      "pipeline", tag, [&](nri::Device &device, nri::Pipeline *&pipeline) {
        return CreatePipelineWithCache(device, desc, pipeline);
      });
}

nri::MemoryLocation GeometryMemory(GeometryClass cls) {
  const nri::Device *device = Video::HostDevice();
  if (!device || cls != GeometryClass::Static)
    return nri::MemoryLocation::HOST_UPLOAD;
  // Without resizable BAR, Vulkan reports a window of about 256 MB as the
  // device upload heap, which is too small for the static geometry.
  const nri::DeviceDesc &desc = NRIInterface::Get().GetDeviceDesc(*device);
  const bool device_upload =
      desc.adapterDesc.architecture == nri::Architecture::INTEGRATED ||
      (desc.memory.deviceUploadHeapSize != 0 &&
       desc.memory.deviceUploadHeapSize >= desc.adapterDesc.videoMemorySize / 2);
  return device_upload ? nri::MemoryLocation::DEVICE_UPLOAD
                       : nri::MemoryLocation::HOST_UPLOAD;
}

u32 ComputeTexturePitch(const GuestTexture *tex) {
  // X360 texture pitch alignment is 0x100. The stride of UNKNOWN is 0, which
  // the callers treat as "skip this texture".
  constexpr u32 kPitchAlignment = 0x100u;
  const u32 texel = FormatStride(tex->format);
  return rex::RoundUpPow2(tex->width * texel, kPitchAlignment);
}

} // namespace bd::gpu
