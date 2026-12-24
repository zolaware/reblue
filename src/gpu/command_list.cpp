/**
 * @file    gpu/command_list.cpp
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "gpu/command_list.h"

#include <algorithm>
#include <array>

#include "core/logging.h"
#include "gpu/backend.h"
#include "gpu/resources.h"

namespace bd::gpu {

namespace {

constexpr u32 kMaxVertexSlots = 16;

nri::TextureBarrierDesc WholeTexture(nri::Texture *texture,
                                     const nri::AccessLayoutStage &before,
                                     const nri::AccessLayoutStage &after) {
  return {.texture = texture,
          .before = before,
          .after = after,
          .mipNum = nri::REMAINING,
          .layerNum = nri::REMAINING,
          .planes = nri::PlaneBits::ALL};
}

} // namespace

bool CommandList::Init(nri::Queue &queue, nri::Buffer &zeroBuffer) {
  const auto &nri = NRIInterface::Get();
  zero_buffer_ = &zeroBuffer;

  nri::CommandAllocator *allocator = nullptr;
  if (nri.CreateCommandAllocator(queue, allocator) != nri::Result::SUCCESS)
    return false;
  allocator_.reset(allocator);

  nri::CommandBuffer *buffer = nullptr;
  if (nri.CreateCommandBuffer(*allocator, buffer) != nri::Result::SUCCESS)
    return false;
  buffer_.reset(buffer);
  return true;
}

bool CommandList::Begin(const nri::DescriptorPool &pool) {
  const auto &nri = NRIInterface::Get();
  color_ = {};
  depth_ = {};
  pass_open_ = false;
  clear_color_.reset();
  clear_depth_.reset();
  clear_stencil_.reset();
  texture_barriers_.clear();
  buffer_barriers_.clear();
  nri.ResetCommandAllocator(*allocator_);
  return nri.BeginCommandBuffer(*buffer_, &pool) == nri::Result::SUCCESS;
}

bool CommandList::End() {
  ClearTargets();
  FlushBarriers();
  return NRIInterface::Get().EndCommandBuffer(*buffer_) ==
         nri::Result::SUCCESS;
}

void CommandList::SetTargets(const Attachment &color, const Attachment &depth) {
  if (color == color_ && depth == depth_)
    return;
  FlushClears();
  ClosePass();
  color_ = color;
  depth_ = depth;
}

void CommandList::RemoveTarget(const nri::Texture *texture) {
  if (texture && (color_.texture == texture || depth_.texture == texture))
    ClearTargets();
}

void CommandList::ClearColor(const nri::Color32f &color) {
  if (!color_)
    return;
  if (!pass_open_) {
    clear_color_ = color;
    return;
  }
  nri::ClearAttachmentDesc clear{};
  clear.value.color.f = color;
  clear.planes = nri::PlaneBits::COLOR;
  NRIInterface::Get().CmdClearAttachments(*buffer_, &clear, 1, nullptr, 0);
}

void CommandList::ClearDepthStencil(std::optional<f32> depth,
                                    std::optional<u8> stencil) {
  if (!depth_)
    return;
  if (!depth_.hasStencil)
    stencil.reset();
  if (!depth && !stencil)
    return;
  if (!pass_open_) {
    if (depth)
      clear_depth_ = depth;
    if (stencil)
      clear_stencil_ = stencil;
    return;
  }
  nri::ClearAttachmentDesc clear{};
  clear.value.depthStencil = {depth.value_or(0.0f), stencil.value_or(u8{0})};
  clear.planes = depth && stencil
                     ? nri::PlaneBits::DEPTH | nri::PlaneBits::STENCIL
                 : depth ? nri::PlaneBits::DEPTH
                         : nri::PlaneBits::STENCIL;
  NRIInterface::Get().CmdClearAttachments(*buffer_, &clear, 1, nullptr, 0);
}

void CommandList::Transition(nri::Texture *texture,
                             nri::AccessLayoutStage &state,
                             const nri::AccessLayoutStage &after) {
  if (!texture)
    return;
  // A clear waiting on this texture has to run before anything reads it.
  if (texture == color_.texture || texture == depth_.texture)
    FlushClears();
  if (state.layout == after.layout)
    return;
  ClosePass();
  QueueBarrier(texture, state, after);
}

void CommandList::QueueBarrier(nri::Texture *texture,
                               nri::AccessLayoutStage &state,
                               const nri::AccessLayoutStage &after) {
  const auto pending = std::ranges::find(texture_barriers_, texture,
                                         &nri::TextureBarrierDesc::texture);
  // Vulkan orders two passes on one target only through a barrier.
  const bool ordersPasses = g_vulkan && (after.layout == kStateColorWrite.layout ||
                                         after.layout == kStateDepthWrite.layout);
  if (state.layout == after.layout) {
    if (ordersPasses && pending == texture_barriers_.end())
      texture_barriers_.push_back(WholeTexture(texture, state, after));
    return;
  }
  if (pending == texture_barriers_.end())
    texture_barriers_.push_back(WholeTexture(texture, state, after));
  else if (pending->before.layout == after.layout && !ordersPasses)
    texture_barriers_.erase(pending);
  else
    pending->after = after;
  state = after;
  GuestTexture::MarkStateChanged();
}

void CommandList::Transition(GuestTexture &texture,
                             const nri::AccessLayoutStage &after) {
  texture.fresh = false;
  Transition(texture.texture, texture.state, after);
}

void CommandList::Transition(nri::Buffer *buffer,
                             const nri::AccessStage &before,
                             const nri::AccessStage &after) {
  ClosePass();
  buffer_barriers_.push_back(
      {.buffer = buffer, .before = before, .after = after});
}

void CommandList::CopyTexture(nri::Texture *dst, nri::Texture *src,
                              const nri::TextureRegionDesc *dstRegion,
                              const nri::TextureRegionDesc *srcRegion) {
  LeavePass();
  NRIInterface::Get().CmdCopyTexture(*buffer_, *dst, dstRegion, *src,
                                     srcRegion);
}

void CommandList::CopyBuffer(const BufferRef &dst, const BufferRef &src,
                             u64 size) {
  LeavePass();
  NRIInterface::Get().CmdCopyBuffer(*buffer_, *dst.buffer, dst.offset,
                                    *src.buffer, src.offset, size);
}

void CommandList::ZeroBuffer(const BufferRef &dst, u64 size) {
  LeavePass();
  NRIInterface::Get().CmdZeroBuffer(*buffer_, *dst.buffer, dst.offset, size);
}

void CommandList::UploadTexture(nri::Texture *dst,
                                const nri::TextureRegionDesc &region,
                                nri::Buffer *src,
                                const nri::TextureDataLayoutDesc &data) {
  LeavePass();
  NRIInterface::Get().CmdUploadBufferToTexture(*buffer_, *dst, region, *src,
                                               data);
}

void CommandList::SetPipelineLayout(const nri::PipelineLayout &layout) {
  NRIInterface::Get().CmdSetPipelineLayout(*buffer_, nri::BindPoint::GRAPHICS,
                                           layout);
}

void CommandList::SetDescriptorSet(u32 index, const nri::DescriptorSet *set) {
  NRIInterface::Get().CmdSetDescriptorSet(
      *buffer_, {.setIndex = index, .descriptorSet = set});
}

void CommandList::SetRootDescriptor(u32 index, nri::Descriptor *view,
                                    u32 offset) {
  NRIInterface::Get().CmdSetRootDescriptor(
      *buffer_,
      {.rootDescriptorIndex = index, .descriptor = view, .offset = offset});
}

void CommandList::SetRootConstants(u32 index, const void *data, u32 size,
                                   u32 offset) {
  NRIInterface::Get().CmdSetRootConstants(*buffer_,
                                          {.rootConstantIndex = index,
                                           .data = data,
                                           .size = size,
                                           .offset = offset});
}

void CommandList::SetPipeline(const nri::Pipeline &pipeline) {
  NRIInterface::Get().CmdSetPipeline(*buffer_, pipeline);
}

void CommandList::SetViewport(const nri::Viewport &viewport) {
  nri::Viewport adjusted = viewport;
  adjusted.originBottomLeft = g_vulkan;
  NRIInterface::Get().CmdSetViewports(*buffer_, &adjusted, 1);
}

void CommandList::SetScissor(const nri::Rect &rect) {
  NRIInterface::Get().CmdSetScissors(*buffer_, &rect, 1);
}

void CommandList::SetFullViewport(u32 width, u32 height) {
  SetViewport({.width = static_cast<f32>(width),
               .height = static_cast<f32>(height),
               .depthMax = 1.0f});
  SetScissor({.width = static_cast<nri::Dim_t>(width),
              .height = static_cast<nri::Dim_t>(height)});
}

void CommandList::SetStencilReference(u8 reference) {
  NRIInterface::Get().CmdSetStencilReference(*buffer_, reference, reference);
}

void CommandList::SetVertexBuffers(
    u32 first, std::span<const nri::VertexBufferDesc> views) {
  const u32 count =
      std::min(static_cast<u32>(views.size()), kMaxVertexSlots - first);
  if (!g_vulkan) {
    NRIInterface::Get().CmdSetVertexBuffers(*buffer_, first, views.data(),
                                            count);
    return;
  }
  std::array<nri::VertexBufferDesc, kMaxVertexSlots> bound{};
  for (u32 i = 0; i < count; ++i) {
    bound[i] = views[i];
    if (!bound[i].buffer)
      bound[i] = {.buffer = zero_buffer_};
  }
  NRIInterface::Get().CmdSetVertexBuffers(*buffer_, first, bound.data(), count);
}

void CommandList::SetIndexBuffer(const BufferRef &indices,
                                 nri::IndexType type) {
  NRIInterface::Get().CmdSetIndexBuffer(*buffer_, *indices.buffer,
                                        indices.offset, type);
}

void CommandList::Draw(const nri::DrawDesc &draw) {
  OpenPass();
  if (pass_open_)
    NRIInterface::Get().CmdDraw(*buffer_, draw);
}

void CommandList::DrawIndexed(const nri::DrawIndexedDesc &draw) {
  OpenPass();
  if (pass_open_)
    NRIInterface::Get().CmdDrawIndexed(*buffer_, draw);
}

void CommandList::BeginEvent(const char *name) {
  NRIInterface::Get().CmdBeginAnnotation(*buffer_, name, nri::BGRA_UNUSED);
}

void CommandList::EndEvent() {
  NRIInterface::Get().CmdEndAnnotation(*buffer_);
}

void CommandList::ResetQueries(nri::QueryPool &pool, u32 first, u32 count) {
  LeavePass();
  NRIInterface::Get().CmdResetQueries(*buffer_, pool, first, count);
}

bool CommandList::BeginQuery(nri::QueryPool &pool, u32 index) {
  OpenPass();
  if (!pass_open_)
    return false;
  NRIInterface::Get().CmdBeginQuery(*buffer_, pool, index);
  return true;
}

void CommandList::EndQuery(nri::QueryPool &pool, u32 index) {
  NRIInterface::Get().CmdEndQuery(*buffer_, pool, index);
}

void CommandList::CopyQueries(const nri::QueryPool &pool, u32 first, u32 count,
                              const BufferRef &dst) {
  LeavePass();
  NRIInterface::Get().CmdCopyQueries(*buffer_, pool, first, count, *dst.buffer,
                                     dst.offset);
}

bool CommandList::ContentUndefined(const Attachment &target) const {
  if (target.state->layout == nri::Layout::UNDEFINED)
    return true;
  const auto pending = std::ranges::find(texture_barriers_, target.texture,
                                         &nri::TextureBarrierDesc::texture);
  return pending != texture_barriers_.end() &&
         pending->before.layout == nri::Layout::UNDEFINED;
}

void CommandList::OpenPass() {
  if (pass_open_ || (!color_ && !depth_))
    return;

  nri::AttachmentDesc color{};
  nri::RenderingDesc pass{};
  if (color_) {
    if (ContentUndefined(color_) && !clear_color_)
      clear_color_ = nri::Color32f{};
    QueueBarrier(color_.texture, *color_.state, kStateColorWrite);
    color.descriptor = color_.view;
    if (clear_color_) {
      color.loadOp = nri::LoadOp::CLEAR;
      color.clearValue.color.f = *clear_color_;
    }
    pass.colors = &color;
    pass.colorNum = 1;
  }
  if (depth_) {
    if (ContentUndefined(depth_)) {
      if (!clear_depth_)
        clear_depth_ = 1.0f;
      if (!clear_stencil_)
        clear_stencil_ = u8{0};
    }
    QueueBarrier(depth_.texture, *depth_.state, kStateDepthWrite);
    pass.depth.descriptor = depth_.view;
    if (clear_depth_) {
      pass.depth.loadOp = nri::LoadOp::CLEAR;
      pass.depth.clearValue.depthStencil.depth = *clear_depth_;
    }
    if (depth_.hasStencil) {
      pass.stencil.descriptor = depth_.view;
      if (clear_stencil_) {
        pass.stencil.loadOp = nri::LoadOp::CLEAR;
        pass.stencil.clearValue.depthStencil.stencil = *clear_stencil_;
      }
    }
  }
  clear_color_.reset();
  clear_depth_.reset();
  clear_stencil_.reset();
  FlushBarriers();
  NRIInterface::Get().CmdBeginRendering(*buffer_, pass);
  pass_open_ = true;
}

void CommandList::ClosePass() {
  if (!pass_open_)
    return;
  NRIInterface::Get().CmdEndRendering(*buffer_);
  pass_open_ = false;
}

void CommandList::FlushClears() {
  if (clear_color_ || clear_depth_ || clear_stencil_) {
    OpenPass();
    ClosePass();
  }
}

void CommandList::FlushBarriers() {
  if (texture_barriers_.empty() && buffer_barriers_.empty())
    return;
  nri::BarrierDesc barriers{};
  barriers.buffers = buffer_barriers_.data();
  barriers.bufferNum = static_cast<u32>(buffer_barriers_.size());
  barriers.textures = texture_barriers_.data();
  barriers.textureNum = static_cast<u32>(texture_barriers_.size());
  NRIInterface::Get().CmdBarrier(*buffer_, barriers);
  texture_barriers_.clear();
  buffer_barriers_.clear();
}

void CommandList::LeavePass() {
  ClosePass();
  FlushBarriers();
}

} // namespace bd::gpu
