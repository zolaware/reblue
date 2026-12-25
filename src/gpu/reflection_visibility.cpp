/**
 * @file    gpu/reflection_visibility.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "gpu/reflection_visibility.h"

#include <algorithm>
#include <mutex>

#include "gpu/command_list.h"
#include "gpu/device.h"
#include "gpu/host_resource_heap.h"
#include "gpu/nri_interface.h"

namespace bd::gpu {

namespace {

// ReflectTexture of the water and mirror shaders.
constexpr u32 kPlaneReflectSampler = 7;
constexpr u32 kQueriesPerSlot = 32;
constexpr u64 kSlotBytes = kQueriesPerSlot * sizeof(u64);
constexpr u32 kHiddenFrames = 8;

} // namespace

struct ReflectionVisibility::Queries {
  struct Slot {
    u32 used = 0;
    bool uncounted = false;
    bool pending = false;
  };

  NRIPtr<nri::QueryPool> pool;
  // The results of slot i start at i * kSlotBytes.
  NRIPtr<nri::Buffer> readback;
  Slot slots[kNumFrames];
  bool createTried = false;
};

ReflectionVisibility::ReflectionVisibility()
    : queries_(std::make_unique<Queries>()) {}

ReflectionVisibility::~ReflectionVisibility() = default;

// Never destroyed, like the VideoState whose device made the queries.
ReflectionVisibility &ReflectionVisibility::Get() {
  static ReflectionVisibility &visibility = *new ReflectionVisibility();
  return visibility;
}

bool ReflectionVisibility::CreateQueries() {
  if (queries_->createTried)
    return queries_->readback != nullptr;
  queries_->createTried = true;
  const auto &nri = NRIInterface::Get();
  if (!nri.GetDeviceDesc(*state().device).features.occlusion)
    return false;
  const nri::QueryPoolDesc pool_desc{.queryType = nri::QueryType::OCCLUSION,
                                     .capacity = kNumFrames * kQueriesPerSlot};
  queries_->pool = CreateHostObject<nri::QueryPool>(
      "query pool", "reflection-visibility",
      [&](nri::Device &device, nri::QueryPool *&pool) {
        return nri.CreateQueryPool(device, pool_desc, pool);
      });
  if (!queries_->pool)
    return false;
  nri::BufferDesc readback_desc{};
  readback_desc.size = kNumFrames * kSlotBytes;
  queries_->readback =
      CreateHostBuffer(readback_desc, nri::MemoryLocation::HOST_READBACK,
                       "reflection-visibility");
  return queries_->readback != nullptr;
}

bool ReflectionVisibility::Hidden(u32 texture, bool reset) {
  const auto *resolved = HostResourceHeap::FromGuest<GuestTexture>(texture);
  std::lock_guard lock(state().mutex);
  ReflectionVisibility &visibility = Get();
  if (reset)
    visibility.Reset();
  return visibility.HiddenLocked(resolved);
}

bool ReflectionVisibility::HiddenLocked(const GuestTexture *texture) {
  if (texture != texture_) {
    Reset();
    texture_ = texture;
  }
  return texture && hiddenFrames_ >= kHiddenFrames;
}

void ReflectionVisibility::Reset() {
  hiddenFrames_ = 0;
  for (Queries::Slot &slot : queries_->slots)
    slot.pending = false;
}

void ReflectionVisibility::BeginList(CommandList &cmd, u32 slot) {
  activeSlot_ = -1;
  used_ = 0;
  uncounted_ = false;
  if (!texture_ || !CreateQueries())
    return;
  cmd.ResetQueries(*queries_->pool, slot * kQueriesPerSlot, kQueriesPerSlot);
  activeSlot_ = static_cast<i32>(slot);
}

bool ReflectionVisibility::BeginDraw(const VideoState &s) {
  const GuestShader *pixel_shader = s.pipelineState.pixelShader;
  if (!texture_ || s.textures[kPlaneReflectSampler] != texture_ ||
      !pixel_shader || !pixel_shader->samplesReflection)
    return false;
  if (activeSlot_ < 0 || used_ == kQueriesPerSlot) {
    uncounted_ = true;
    return false;
  }
  return s.command_list->BeginQuery(
      *queries_->pool, static_cast<u32>(activeSlot_) * kQueriesPerSlot + used_);
}

void ReflectionVisibility::EndDraw(CommandList &cmd) {
  cmd.EndQuery(*queries_->pool,
               static_cast<u32>(activeSlot_) * kQueriesPerSlot + used_);
  ++used_;
}

void ReflectionVisibility::EndFrame(CommandList &cmd, u32 slot) {
  if (!texture_)
    return;
  if (used_)
    cmd.CopyQueries(*queries_->pool, slot * kQueriesPerSlot, used_,
                    {queries_->readback.get(), slot * kSlotBytes});
  queries_->slots[slot] = {
      .used = used_, .uncounted = uncounted_, .pending = true};
}

bool ReflectionVisibility::AnyVisible(u32 slot) const {
  const Queries::Slot &counted = queries_->slots[slot];
  if (counted.uncounted)
    return true;
  if (!counted.used)
    return false;
  const auto &nri = NRIInterface::Get();
  const void *mapped = nri.MapBuffer(*queries_->readback, 0, nri::WHOLE_SIZE);
  if (!mapped)
    return true;
  const u64 *samples =
      static_cast<const u64 *>(mapped) + slot * kQueriesPerSlot;
  const bool visible = std::any_of(samples, samples + counted.used,
                                   [](u64 count) { return count != 0; });
  nri.UnmapBuffer(*queries_->readback);
  return visible;
}

void ReflectionVisibility::Collect(u32 slot) {
  Queries::Slot &counted = queries_->slots[slot];
  if (!counted.pending)
    return;
  counted.pending = false;
  hiddenFrames_ =
      AnyVisible(slot) ? 0 : std::min(hiddenFrames_ + 1, kHiddenFrames);
}

} // namespace bd::gpu
