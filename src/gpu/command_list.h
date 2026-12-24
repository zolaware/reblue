/**
 * @file    gpu/command_list.h
 * @brief   One frame slot's command buffer, with the render pass and barrier
 *          tracking every GPU command goes through.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <optional>
#include <span>
#include <vector>

#include <rex/types.h>
#include <rex/utility.h>

#include "gpu/nri_interface.h"

namespace bd::gpu {

struct GuestTexture;

inline constexpr nri::AccessLayoutStage kStateUndefined{
    nri::AccessBits::NONE, nri::Layout::UNDEFINED, nri::StageBits::NONE};
inline constexpr nri::AccessLayoutStage kStateShaderRead{
    nri::AccessBits::SHADER_RESOURCE, nri::Layout::SHADER_RESOURCE,
    nri::StageBits::VERTEX_SHADER | nri::StageBits::FRAGMENT_SHADER};
inline constexpr nri::AccessLayoutStage kStateColorWrite{
    nri::AccessBits::COLOR_ATTACHMENT, nri::Layout::COLOR_ATTACHMENT,
    nri::StageBits::COLOR_ATTACHMENT};
inline constexpr nri::AccessLayoutStage kStateDepthWrite{
    nri::AccessBits::DEPTH_STENCIL_ATTACHMENT,
    nri::Layout::DEPTH_STENCIL_ATTACHMENT,
    nri::StageBits::DEPTH_STENCIL_ATTACHMENT};
inline constexpr nri::AccessLayoutStage kStateCopySource{
    nri::AccessBits::COPY_SOURCE, nri::Layout::COPY_SOURCE,
    nri::StageBits::COPY};
inline constexpr nri::AccessLayoutStage kStateCopyDestination{
    nri::AccessBits::COPY_DESTINATION, nri::Layout::COPY_DESTINATION,
    nri::StageBits::COPY};
inline constexpr nri::AccessLayoutStage kStatePresent{
    nri::AccessBits::NONE, nri::Layout::PRESENT, nri::StageBits::NONE};

struct BufferRef {
  nri::Buffer *buffer = nullptr;
  u64 offset = 0;

  bool operator==(const BufferRef &) const = default;
};

// A texture a pass renders to. 'state' is the tracked state of the texture and
// must outlive the binding.
struct Attachment {
  nri::Texture *texture = nullptr;
  nri::Descriptor *view = nullptr;
  nri::AccessLayoutStage *state = nullptr;
  bool hasStencil = false;

  explicit operator bool() const { return texture != nullptr; }
  bool operator==(const Attachment &) const = default;
};

// Every call needs exclusive use of the VideoState.
class CommandList : public rex::NonCopyable {
public:
  // 'zeroBuffer' backs vertex slots that have no buffer bound on Vulkan, where
  // an empty binding needs an optional feature. Reads past its end return zero
  // or its content.
  bool Init(nri::Queue &queue, nri::Buffer &zeroBuffer);

  bool Begin(const nri::DescriptorPool &pool);
  // Closes the pass and submits every pending barrier.
  bool End();

  nri::CommandBuffer *Buffer() const { return buffer_.get(); }

  // Stores the targets. The first draw or clear after it opens the pass, moves
  // the targets to their write states and clears one with undefined content,
  // color to 0 and depth to 1.
  void SetTargets(const Attachment &color, const Attachment &depth);
  void ClearTargets() { SetTargets({}, {}); }
  // Unbinds a texture that is about to be freed.
  void RemoveTarget(const nri::Texture *texture);

  void ClearColor(const nri::Color32f &color);
  // An empty value leaves that plane as it is.
  void ClearDepthStencil(std::optional<f32> depth, std::optional<u8> stencil);

  // Queues a barrier for the whole texture and updates 'state'. Does nothing
  // when the texture is in 'after'.
  void Transition(nri::Texture *texture, nri::AccessLayoutStage &state,
                  const nri::AccessLayoutStage &after);
  void Transition(GuestTexture &texture, const nri::AccessLayoutStage &after);
  void Transition(nri::Buffer *buffer, const nri::AccessStage &before,
                  const nri::AccessStage &after);

  // Without regions the whole resource is copied.
  void CopyTexture(nri::Texture *dst, nri::Texture *src,
                   const nri::TextureRegionDesc *dstRegion = nullptr,
                   const nri::TextureRegionDesc *srcRegion = nullptr);
  void CopyBuffer(const BufferRef &dst, const BufferRef &src, u64 size);
  void ZeroBuffer(const BufferRef &dst, u64 size);
  void UploadTexture(nri::Texture *dst, const nri::TextureRegionDesc &region,
                     nri::Buffer *src, const nri::TextureDataLayoutDesc &data);

  void SetPipelineLayout(const nri::PipelineLayout &layout);
  void SetDescriptorSet(u32 index, const nri::DescriptorSet *set);
  void SetRootDescriptor(u32 index, nri::Descriptor *view, u32 offset);
  void SetRootConstants(u32 index, const void *data, u32 size, u32 offset);
  void SetPipeline(const nri::Pipeline &pipeline);
  // The Vulkan vertex shaders negate y, so NRI must not flip the viewport too.
  void SetViewport(const nri::Viewport &viewport);
  void SetScissor(const nri::Rect &rect);
  void SetFullViewport(u32 width, u32 height);
  void SetStencilReference(u8 reference);
  void SetVertexBuffers(u32 first, std::span<const nri::VertexBufferDesc> views);
  void SetIndexBuffer(const BufferRef &indices, nri::IndexType type);
  void Draw(const nri::DrawDesc &draw);
  void DrawIndexed(const nri::DrawIndexedDesc &draw);

  void BeginEvent(const char *name);
  void EndEvent();

  // BeginQuery opens the pass of the bound targets and returns false when there
  // is none. The query must end before anything that leaves the pass.
  // EndQuery writes the timestamp of a timestamp pool.
  void ResetQueries(nri::QueryPool &pool, u32 first, u32 count);
  bool BeginQuery(nri::QueryPool &pool, u32 index);
  void EndQuery(nri::QueryPool &pool, u32 index);
  void CopyQueries(const nri::QueryPool &pool, u32 first, u32 count,
                   const BufferRef &dst);

private:
  void QueueBarrier(nri::Texture *texture, nri::AccessLayoutStage &state,
                    const nri::AccessLayoutStage &after);
  bool ContentUndefined(const Attachment &target) const;
  void OpenPass();
  void ClosePass();
  // Runs clears no draw picked up.
  void FlushClears();
  void FlushBarriers();
  // For work that is illegal inside a pass.
  void LeavePass();

  NRIPtr<nri::CommandAllocator> allocator_;
  NRIPtr<nri::CommandBuffer> buffer_;
  nri::Buffer *zero_buffer_ = nullptr;

  Attachment color_;
  Attachment depth_;
  bool pass_open_ = false;
  std::optional<nri::Color32f> clear_color_;
  std::optional<f32> clear_depth_;
  std::optional<u8> clear_stencil_;

  std::vector<nri::TextureBarrierDesc> texture_barriers_;
  std::vector<nri::BufferBarrierDesc> buffer_barriers_;
};

} // namespace bd::gpu
