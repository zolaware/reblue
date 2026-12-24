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

#include <plume_render_interface.h>
#if defined(REBLUE_D3D12)
#include <plume_d3d12.h>
#else
#include <plume_vulkan.h>
#endif
#include <rex/math.h>

#include "core/logging.h"
#include "gpu/frame.h"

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
const plume::RenderIndexBufferView *PatternIndexBuffer() {
  static std::unique_ptr<plume::RenderBuffer> s_buffer;
  static plume::RenderIndexBufferView s_view{};
  static std::once_flag s_once;
  std::call_once(s_once, []() {
    auto *device = Video::HostDevice();
    if (!device)
      return;
    constexpr u32 kBytes = kPatternIndexCount * sizeof(u32);
    auto desc = plume::RenderBufferDesc::IndexBuffer(
        kBytes, GeometryHeapType(device, GeometryClass::Static));
    s_buffer = CreateHostBuffer(device, desc, "pattern-ib");
    if (!s_buffer)
      return;
    auto *mapped = static_cast<u32 *>(s_buffer->map());
    if (!mapped) {
      REXBD_ERROR("PatternIndexBuffer: map() null (resource null-backed?), "
                  "quad list and triangle fan draws will be skipped");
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
    s_buffer->unmap();
    s_view.buffer = s_buffer->at(0);
    s_view.size = kBytes;
    s_view.format = plume::RenderFormat::R32_UINT;
  });
  return s_buffer ? &s_view : nullptr;
}
} // namespace

GuestTexture *GetOrCreateDebugTexture() {
  auto &s = state();
  std::lock_guard lock(s.mutex);
  if (s.debug_texture)
    return s.debug_texture;
  if (!s.ready)
    return nullptr;
  BeginCommandList(s);
  if (!s.command_list_open)
    return nullptr;

  auto *t = new GuestTexture(ResourceType::RenderTarget);
  t->SetSize(4, 4);
  t->format = plume::RenderFormat::R8G8B8A8_UNORM;
  t->mipLevels = 1;
  t->SetViewDimension(plume::RenderTextureViewDimension::TEXTURE_2D);

  const plume::RenderTextureDesc desc = plume::RenderTextureDesc::ColorTarget(
      t->hostWidth, t->hostHeight, t->format);
  t->textureHolder = CreateHostTexture(s.device.get(), desc, "debug-fallback");
  if (!t->textureHolder) {
    REXBD_ERROR(
        "GetOrCreateDebugTexture: createTexture for fallback texture failed");
    delete t;
    return nullptr;
  }
  t->SetTexture(t->textureHolder.get());

  plume::RenderTextureViewDesc view_desc =
      plume::RenderTextureViewDesc::Texture2D(t->format);
  view_desc.mipLevels = 1;
  t->textureView = t->texture->createTextureView(view_desc);

  const u32 slot = AllocateSlot(s);
  if (slot == kInvalidDescriptorIndex) {
    REXBD_ERROR("GetOrCreateDebugTexture: bindless heap full, fallback texture "
             "dropped");
    delete t;
    return nullptr;
  }
  s.texture_descriptor_set->setTexture(slot, t->texture,
                                       plume::RenderTextureLayout::SHADER_READ,
                                       t->textureView.get());
  t->SetDescriptorIndex(slot);

  plume::RenderTextureBarrier to_rt(t->texture,
                                    plume::RenderTextureLayout::COLOR_WRITE);
  s.command_list->barriers(plume::RenderBarrierStage::GRAPHICS, &to_rt, 1);
  if (plume::RenderFramebuffer *fb = GetOrCreateFramebuffer(s, t, nullptr)) {
    s.command_list->setFramebuffer(fb);
    s.command_list->clearColor(0, plume::RenderColor(1.0f, 1.0f, 1.0f, 1.0f));
    s.command_list->setFramebuffer(nullptr);
  }
  plume::RenderTextureBarrier to_read(t->texture,
                                      plume::RenderTextureLayout::SHADER_READ);
  s.command_list->barriers(plume::RenderBarrierStage::GRAPHICS, &to_read, 1);
  t->SetLayout(plume::RenderTextureLayout::SHADER_READ);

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

std::unique_ptr<plume::RenderBuffer>
CreateHostBuffer(plume::RenderDevice *device,
                 const plume::RenderBufferDesc &desc, const char *tag) {
  if (!device) {
    REXBD_ERROR("CreateHostBuffer({}): no host device", tag ? tag : "?");
    return nullptr;
  }
  auto buffer = device->createBuffer(desc);
  // plume returns a non-null wrapper even when the allocation failed, so probe
  // the backend handle. GPU_UPLOAD makes that reachable: DEVICE_LOCAL and
  // HOST_VISIBLE are requiredFlags, so unlike UPLOAD it has no fallback heap.
  if (!buffer
#if defined(REBLUE_D3D12)
      || static_cast<plume::D3D12Buffer *>(buffer.get())->d3d == nullptr
#else
      || static_cast<plume::VulkanBuffer *>(buffer.get())->vk == VK_NULL_HANDLE
#endif
  ) {
    REXBD_ERROR(
        "CreateHostBuffer({}) failed: backend resource null (size={} bytes)",
        tag ? tag : "?", desc.size);
    // A whole-device failure (driver reset/TDR/sleep) nulls every create, so
    // turn that into an explicit device-lost dialog instead of a silent
    // cascade.
    CheckDeviceRemoved(tag ? tag : "buffer");
    return nullptr;
  }
  return buffer;
}

std::unique_ptr<plume::RenderTexture>
CreateHostTexture(plume::RenderDevice *device,
                  const plume::RenderTextureDesc &desc, std::string_view tag) {
  const std::string name(tag.empty() ? "?" : tag);
  if (!device) {
    REXBD_ERROR("CreateHostTexture({}): no host device", name);
    return nullptr;
  }
  auto texture = device->createTexture(desc);
  if (!texture
#if defined(REBLUE_D3D12)
      || static_cast<plume::D3D12Texture *>(texture.get())->d3d == nullptr
#else
      ||
      static_cast<plume::VulkanTexture *>(texture.get())->vk == VK_NULL_HANDLE
#endif
  ) {
    REXBD_ERROR(
        "CreateHostTexture({}) failed: backend resource null ({}x{} fmt={})",
        name, desc.width, desc.height, static_cast<u32>(desc.format));
    CheckDeviceRemoved(tag.empty() ? "texture" : name.c_str());
    return nullptr;
  }
  texture->setName(name);
  return texture;
}

std::unique_ptr<plume::RenderPipeline>
CreateHostGraphicsPipeline(plume::RenderDevice *device,
                           const plume::RenderGraphicsPipelineDesc &desc,
                           std::string_view tag) {
  const std::string name(tag.empty() ? "?" : tag);
  if (!device) {
    REXBD_ERROR("CreateHostGraphicsPipeline({}): no host device", name);
    return nullptr;
  }
  auto pipeline = device->createGraphicsPipeline(desc);
  // Both backends fail soft: a failed
  // vkCreateGraphicsPipelines/CreatePipelineState still hands back a live
  // wrapper holding a null pipeline, which only faults later at bind time.
  if (!pipeline
#if defined(REBLUE_D3D12)
      || static_cast<plume::D3D12GraphicsPipeline *>(pipeline.get())->d3d ==
             nullptr
#else
      || static_cast<plume::VulkanGraphicsPipeline *>(pipeline.get())->vk ==
             VK_NULL_HANDLE
#endif
  ) {
    REXBD_ERROR("CreateHostGraphicsPipeline({}) failed: backend pipeline null",
             name);
    CheckDeviceRemoved(tag.empty() ? "pipeline" : name.c_str());
    return nullptr;
  }
  pipeline->setName(name);
  return pipeline;
}

plume::RenderHeapType GeometryHeapType(plume::RenderDevice *device,
                                       GeometryClass cls) {
  // plume reports gpuUploadHeap as plain UMA on Vulkan, so this branch is
  // APU-only there. On D3D12 it also covers ReBAR discrete.
  const bool gpu_upload =
      device != nullptr && device->getCapabilities().gpuUploadHeap;
  return gpu_upload && cls == GeometryClass::Static
             ? plume::RenderHeapType::GPU_UPLOAD
             : plume::RenderHeapType::UPLOAD;
}

u32 ComputeTexturePitch(const GuestTexture *tex) {
  // X360 texture pitch alignment is 0x100. RenderFormatSize is the per-texel
  // (uncompressed) byte size, and UNKNOWN -> 0, which the callers treat as
  // "skip this texture".
  constexpr u32 kPitchAlignment = 0x100u;
  const u32 texel = plume::RenderFormatSize(tex->format);
  return rex::RoundUpPow2(tex->width * texel, kPitchAlignment);
}

} // namespace bd::gpu
