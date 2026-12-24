/**
 * @file    gpu/imgui_overlay_drawer.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "gpu/imgui_overlay_drawer.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <utility>
#include <vector>

#include <imgui.h>

#include <rex/assert.h>
#include <rex/math.h>

#include "core/logging.h"
#include "gpu/backend.h"
#include "gpu/constant_buffers.h"
#include "gpu/device.h"
#include "gpu/nri_interface.h"
#include "gpu/texture_upload.h"

#if defined(REBLUE_D3D12)
#include "src/gpu/shaders/hlsl/imgui_ps.hlsl.dxil.h"
#include "src/gpu/shaders/hlsl/imgui_vs.hlsl.dxil.h"
#else
#include "src/gpu/shaders/hlsl/imgui_ps.hlsl.spirv.h"
#include "src/gpu/shaders/hlsl/imgui_vs.hlsl.spirv.h"
#endif

namespace bd::gpu {

namespace {

// Matches PushConstants in imgui_vs.hlsl and imgui_ps.hlsl.
struct OverlayConstants {
  f32 scale[2];
  f32 translate[2];
  u32 textureSlot;
  u32 samplerSlot;
};
REX_STATIC_ASSERT_SIZE(OverlayConstants, 24);

constexpr u32 kDefaultSamplerSlot = 0;

NRIPtr<nri::Pipeline> BuildOverlayPipeline(const nri::PipelineLayout &layout,
                                           nri::Format format) {
  const std::array attributes{
      nri::VertexAttributeDesc{.d3d = {"POSITION", 0},
                               .vk = {0},
                               .offset = offsetof(ImDrawVert, pos),
                               .format = nri::Format::RG32_SFLOAT},
      nri::VertexAttributeDesc{.d3d = {"TEXCOORD", 0},
                               .vk = {1},
                               .offset = offsetof(ImDrawVert, uv),
                               .format = nri::Format::RG32_SFLOAT},
      nri::VertexAttributeDesc{.d3d = {"COLOR", 0},
                               .vk = {2},
                               .offset = offsetof(ImDrawVert, col),
                               .format = nri::Format::RGBA8_UNORM}};
  const nri::VertexStreamDesc stream{
      .bindingSlot = 0,
      .stepRate = nri::VertexStreamStepRate::PER_VERTEX,
      .stride = sizeof(ImDrawVert)};
  const nri::VertexInputDesc input{
      .attributes = attributes.data(),
      .attributeNum = static_cast<u8>(attributes.size()),
      .streams = &stream,
      .streamNum = 1};
  const std::array shaders{
      nri::ShaderDesc{.stage = nri::StageBits::VERTEX_SHADER,
                      .bytecode = REBLUE_BLOB_SYMBOL(imgui_vs),
                      .size = sizeof(REBLUE_BLOB_SYMBOL(imgui_vs)),
                      .entryPointName = "main"},
      nri::ShaderDesc{.stage = nri::StageBits::FRAGMENT_SHADER,
                      .bytecode = REBLUE_BLOB_SYMBOL(imgui_ps),
                      .size = sizeof(REBLUE_BLOB_SYMBOL(imgui_ps)),
                      .entryPointName = "main"}};
  const nri::ColorAttachmentDesc output{
      .format = format,
      .colorBlend = {nri::BlendFactor::SRC_ALPHA,
                     nri::BlendFactor::ONE_MINUS_SRC_ALPHA, nri::BlendOp::ADD},
      .alphaBlend = {nri::BlendFactor::ONE,
                     nri::BlendFactor::ONE_MINUS_SRC_ALPHA, nri::BlendOp::ADD},
      .colorWriteMask = nri::ColorWriteBits::RGBA,
      .blendEnabled = true};

  nri::GraphicsPipelineDesc desc{};
  desc.pipelineLayout = &layout;
  desc.vertexInput = &input;
  desc.inputAssembly.topology = nri::Topology::TRIANGLE_LIST;
  desc.rasterization.fillMode = nri::FillMode::SOLID;
  desc.rasterization.cullMode = nri::CullMode::NONE;
  desc.outputMerger.colors = &output;
  desc.outputMerger.colorNum = 1;
  desc.shaders = shaders.data();
  desc.shaderNum = static_cast<u32>(shaders.size());
  return CreateHostGraphicsPipeline(desc, "imgui-overlay");
}

} // namespace

ImmediateTexture::ImmediateTexture(u32 tex_slot, NRIPtr<nri::Texture> texture,
                                   NRIPtr<nri::Descriptor> view)
    : tex_slot_(tex_slot), texture_(std::move(texture)),
      view_(std::move(view)) {}

ImmediateTexture::~ImmediateTexture() {
  // Outside the overlay pass nothing is parked holding the video state lock, so
  // the locking park is safe. The slot's null rewrite is fence-deferred, so the
  // image and view must stay alive until the same boundary: park them, don't
  // free.
  if (tex_slot_ == kInvalidDescriptorIndex)
    return;
  Video::FreeBindlessSlot(tex_slot_);
  Video::ParkTextureUntilFence(std::move(texture_));
  Video::ParkTextureUntilFence(std::move(view_));
}

void ImmediateTexture::Retire() {
  // The parked Present holds the video state lock for the UI thread, so the
  // locking park would deadlock against it.
  const u32 slot = tex_slot_;
  tex_slot_ = kInvalidDescriptorIndex;
  Video::FreeBindlessSlotLocked(slot);
  Video::ParkTextureUntilFenceLocked(std::move(texture_));
  Video::ParkTextureUntilFenceLocked(std::move(view_));
}

ImGuiOverlayDrawer::ImGuiOverlayDrawer() = default;
ImGuiOverlayDrawer::~ImGuiOverlayDrawer() = default;

bool ImGuiOverlayDrawer::UploadRGBA8Texture(u32 w, u32 h, const u8 *rgba,
                                            NRIPtr<nri::Texture> &out_tex,
                                            NRIPtr<nri::Descriptor> &out_view,
                                            u32 &out_slot) {
  nri::TextureDesc desc{};
  desc.type = nri::TextureType::TEXTURE_2D;
  desc.usage = nri::TextureUsageBits::SHADER_RESOURCE;
  desc.format = nri::Format::RGBA8_UNORM;
  desc.width = static_cast<nri::Dim_t>(w);
  desc.height = static_cast<nri::Dim_t>(h);
  desc.depth = 1;
  desc.mipNum = 1;
  desc.layerNum = 1;
  desc.sampleNum = 1;
  NRIPtr<nri::Texture> tex = CreateHostTexture(desc, "imgui-overlay");
  if (!tex)
    return false;

  nri::TextureViewDesc view_desc{};
  view_desc.texture = tex.get();
  view_desc.type = nri::TextureView::TEXTURE;
  view_desc.format = desc.format;
  view_desc.mipNum = 1;
  view_desc.layerNum = 1;
  view_desc.sliceNum = 1;
  NRIPtr<nri::Descriptor> view =
      CreateHostTextureView(view_desc, "imgui-overlay");
  if (!view)
    return false;

  // Upload before allocating the bindless slot so a failure can't leak a slot.
  // D3D12_TEXTURE_DATA_PITCH_ALIGNMENT and the placement alignment.
  constexpr u32 kRowPitchAlign = 256;
  constexpr u32 kPlacementAlign = 512;
  const u32 bytes_per_row = w * 4;
  const u32 row_pitch = rex::RoundUpPow2(bytes_per_row, kRowPitchAlign);
  ConstantAllocation up;
  if (row_pitch == bytes_per_row) {
    up = UploadHostBytes(rgba, row_pitch * h, kPlacementAlign);
  } else {
    std::vector<u8> padded(static_cast<size_t>(row_pitch) * h, 0);
    for (u32 y = 0; y < h; ++y) {
      std::memcpy(padded.data() + static_cast<size_t>(y) * row_pitch,
                  rgba + static_cast<size_t>(y) * bytes_per_row, bytes_per_row);
    }
    up = UploadHostBytes(padded.data(), row_pitch * h, kPlacementAlign);
  }
  if (!up.memory) {
    REXBD_WARN("ImGui overlay: pixel upload allocation failed ({}x{})", w, h);
    return false;
  }

  const u32 slot = Video::AllocateBindlessSlot();
  if (slot == kInvalidDescriptorIndex) {
    REXBD_ERROR("ImGui overlay: bindless texture slot pool exhausted");
    return false;
  }
  const nri::Descriptor *const descriptor = view.get();
  const nri::UpdateDescriptorRangeDesc update{
      .descriptorSet = state().texture_descriptor_set,
      .rangeIndex = 0,
      .baseDescriptor = slot,
      .descriptors = &descriptor,
      .descriptorNum = 1};
  NRIInterface::Get().UpdateDescriptorRanges(&update, 1);

  nri::AccessLayoutStage tex_state = kStateUndefined;
  cmd_->Transition(tex.get(), tex_state, kStateCopyDestination);
  cmd_->UploadTexture(tex.get(), {}, up.ref.buffer,
                      UploadLayout(up.ref.offset, row_pitch, h));
  cmd_->Transition(tex.get(), tex_state, kStateShaderRead);

  out_tex = std::move(tex);
  out_view = std::move(view);
  out_slot = slot;
  return true;
}

bool ImGuiOverlayDrawer::TryInitDeviceResources() {
  const auto &s = state();
  if (!s.pipeline_layout || s.swap_chain.format == nri::Format::UNKNOWN)
    return false;

  // The format changes only when the swap chain is rebuilt, and the GPU is idle
  // then, so no list in flight uses the pipeline this replaces.
  if (!pipeline_ || pipeline_format_ != s.swap_chain.format) {
    pipeline_ = BuildOverlayPipeline(*s.pipeline_layout, s.swap_chain.format);
    if (!pipeline_)
      return false;
    pipeline_format_ = s.swap_chain.format;
  }

  // 1x1 white for null texture (solid color) draws.
  static constexpr u8 kWhite[4] = {0xFF, 0xFF, 0xFF, 0xFF};
  if (!white_texture_ && !UploadRGBA8Texture(1, 1, kWhite, white_texture_,
                                             white_view_, white_slot_)) {
    REXBD_ERROR("ImGui overlay: white texture upload failed");
    return false;
  }
  return true;
}

void ImGuiOverlayDrawer::SetTarget(CommandList &cmd, u32 width, u32 height) {
  cmd_ = &cmd;
  rt_w_ = width;
  rt_h_ = height;
}

void ImGuiOverlayDrawer::RetireTexture(ImTextureData &texture) {
  auto *old = static_cast<ImmediateTexture *>(texture.BackendUserData);
  if (!old)
    return;
  old->Retire();
  delete old;
}

// An atlas update replaces the whole image. The font atlas changes rarely, so a
// partial upload is not worth the copy region bookkeeping.
void ImGuiOverlayDrawer::UpdateTexture(ImTextureData &texture) {
  if (texture.Status == ImTextureStatus_WantDestroy) {
    RetireTexture(texture);
    texture.BackendUserData = nullptr;
    texture.SetTexID(ImTextureID_Invalid);
    texture.SetStatus(ImTextureStatus_Destroyed);
    return;
  }
  if (texture.Status != ImTextureStatus_WantCreate &&
      texture.Status != ImTextureStatus_WantUpdates)
    return;

  const u32 w = static_cast<u32>(texture.Width);
  const u32 h = static_cast<u32>(texture.Height);
  std::vector<u8> rgba(static_cast<size_t>(w) * h * 4);
  const u8 *src = static_cast<const u8 *>(texture.GetPixels());
  if (texture.Format == ImTextureFormat_Alpha8) {
    for (size_t i = 0; i < size_t(w) * h; ++i) {
      rgba[i * 4 + 0] = 0xFF;
      rgba[i * 4 + 1] = 0xFF;
      rgba[i * 4 + 2] = 0xFF;
      rgba[i * 4 + 3] = src[i];
    }
  } else {
    std::memcpy(rgba.data(), src, rgba.size());
  }

  NRIPtr<nri::Texture> tex;
  NRIPtr<nri::Descriptor> view;
  u32 slot = 0;
  if (!UploadRGBA8Texture(w, h, rgba.data(), tex, view, slot)) {
    REXBD_WARN("ImGui overlay: texture upload failed ({}x{})", w, h);
    return;
  }
  RetireTexture(texture);
  texture.BackendUserData =
      new ImmediateTexture(slot, std::move(tex), std::move(view));
  texture.SetTexID(static_cast<ImTextureID>(slot));
  texture.SetStatus(ImTextureStatus_OK);
}

void ImGuiOverlayDrawer::RenderOverlays(ImDrawData &draw_data) {
  // The device does not exist yet, or the frame has no open command list.
  // Textures stay queued in ImGui and go up on a later frame.
  if (!cmd_ || !TryInitDeviceResources())
    return;

  if (draw_data.Textures) {
    for (ImTextureData *texture : *draw_data.Textures)
      UpdateTexture(*texture);
  }

  const float disp_w = draw_data.DisplaySize.x;
  const float disp_h = draw_data.DisplaySize.y;
  if (!(disp_w > 0.0f) || !(disp_h > 0.0f) || !rt_w_ || !rt_h_)
    return;

  cmd_->SetViewport({0.0f, 0.0f, static_cast<f32>(rt_w_),
                     static_cast<f32>(rt_h_), 0.0f, 1.0f});
  cmd_->SetPipeline(*pipeline_);

  // Pixel space to clip space, y flipped.
  OverlayConstants constants{};
  constants.scale[0] = 2.0f / disp_w;
  constants.scale[1] = -2.0f / disp_h;
  constants.translate[0] = -1.0f - draw_data.DisplayPos.x * constants.scale[0];
  constants.translate[1] = 1.0f - draw_data.DisplayPos.y * constants.scale[1];
  constants.samplerSlot = kDefaultSamplerSlot;

  const float scale_x = static_cast<float>(rt_w_) / disp_w;
  const float scale_y = static_cast<float>(rt_h_) / disp_h;

  for (const ImDrawList *list : draw_data.CmdLists) {
    const u32 vbytes = u32(sizeof(ImDrawVert)) * u32(list->VtxBuffer.Size);
    const u32 ibytes = u32(sizeof(ImDrawIdx)) * u32(list->IdxBuffer.Size);
    if (!vbytes || !ibytes)
      continue;
    ConstantAllocation va = UploadHostBytes(list->VtxBuffer.Data, vbytes, 16);
    ConstantAllocation ia = UploadHostBytes(list->IdxBuffer.Data, ibytes, 4);
    if (!va.memory || !ia.memory)
      continue;
    const nri::VertexBufferDesc vertices{.buffer = va.ref.buffer,
                                         .offset = va.ref.offset,
                                         .stride = sizeof(ImDrawVert)};
    cmd_->SetVertexBuffers(0, {&vertices, 1});
    cmd_->SetIndexBuffer(ia.ref, sizeof(ImDrawIdx) == sizeof(u16)
                                     ? nri::IndexType::UINT16
                                     : nri::IndexType::UINT32);

    for (const ImDrawCmd &pcmd : list->CmdBuffer) {
      if (pcmd.UserCallback || pcmd.ElemCount == 0)
        continue;
      const float x0 = rex::clamp_float(
          (pcmd.ClipRect.x - draw_data.DisplayPos.x) * scale_x, 0.0f,
          static_cast<float>(rt_w_));
      const float y0 = rex::clamp_float(
          (pcmd.ClipRect.y - draw_data.DisplayPos.y) * scale_y, 0.0f,
          static_cast<float>(rt_h_));
      const float x1 = rex::clamp_float(
          (pcmd.ClipRect.z - draw_data.DisplayPos.x) * scale_x, x0,
          static_cast<float>(rt_w_));
      const float y1 = rex::clamp_float(
          (pcmd.ClipRect.w - draw_data.DisplayPos.y) * scale_y, y0,
          static_cast<float>(rt_h_));
      if (x1 <= x0 || y1 <= y0)
        continue;
      const i32 left = static_cast<i32>(x0);
      const i32 top = static_cast<i32>(y0);
      const i32 right = static_cast<i32>(std::ceil(x1));
      const i32 bottom = static_cast<i32>(std::ceil(y1));
      cmd_->SetScissor({static_cast<i16>(left), static_cast<i16>(top),
                        static_cast<nri::Dim_t>(right - left),
                        static_cast<nri::Dim_t>(bottom - top)});

      const ImTextureID id = pcmd.GetTexID();
      constants.textureSlot = id ? static_cast<u32>(id) : white_slot_;
      cmd_->SetRootConstants(kRootConstantsIndex, &constants, sizeof(constants),
                             kHostConstantsOffset);
      cmd_->DrawIndexed({pcmd.ElemCount, 1, pcmd.IdxOffset,
                         static_cast<i32>(pcmd.VtxOffset), 0});
    }
  }
  cmd_ = nullptr;
}

} // namespace bd::gpu
