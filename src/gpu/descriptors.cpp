/**
 * @file    gpu/descriptors.cpp
 * @brief   The bindless texture and sampler slots, the texture views bound to
 *          them, the fence-deferred retire of a released slot, and the sampler
 *          cache.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "gpu/descriptors.h"

#include <algorithm>
#include <limits>
#include <mutex>

#include "core/cvar_table.h"
#include "core/logging.h"
#include "gpu/device.h"
#include "gpu/format.h"

namespace bd::gpu {

namespace {

namespace xe = rex::xenos;

// Only these fields ever vary, so they form the key, not the full desc.
u64 SamplerKey(const nri::SamplerDesc &d) {
  u64 key = 0;
  key |= static_cast<u64>(d.addressModes.u);
  key |= static_cast<u64>(d.addressModes.v) << 4;
  key |= static_cast<u64>(d.addressModes.w) << 8;
  key |= static_cast<u64>(d.filters.min) << 12;
  key |= static_cast<u64>(d.filters.mag) << 16;
  key |= static_cast<u64>(d.filters.mip) << 20;
  key |= static_cast<u64>(d.borderColor.f.x != 0.0f) << 24;
  key |= static_cast<u64>(d.anisotropy) << 28;
  return key;
}

// No host API has a half-way clamp or a mirrored border, so those take the
// closest edge clamp of the same mirroring.
nri::AddressMode ConvertClamp(xe::ClampMode mode) {
  using A = nri::AddressMode;
  switch (mode) {
  case xe::ClampMode::kRepeat:
    return A::REPEAT;
  case xe::ClampMode::kMirroredRepeat:
    return A::MIRRORED_REPEAT;
  case xe::ClampMode::kClampToEdge:
  case xe::ClampMode::kClampToHalfway:
    return A::CLAMP_TO_EDGE;
  case xe::ClampMode::kMirrorClampToEdge:
  case xe::ClampMode::kMirrorClampToHalfway:
  case xe::ClampMode::kMirrorClampToBorder:
    return A::MIRROR_CLAMP_TO_EDGE;
  case xe::ClampMode::kClampToBorder:
    return A::CLAMP_TO_BORDER;
  }
  return A::CLAMP_TO_EDGE;
}

// Only kPoint is nearest: kLinear, kBaseMap and kUseFetchConst all sample
// linearly.
nri::Filter ConvertFilter(xe::TextureFilter filter) {
  return filter == xe::TextureFilter::kPoint ? nri::Filter::NEAREST
                                             : nri::Filter::LINEAR;
}

} // namespace

void DescriptorSlots::Init(nri::DescriptorSet *set, u32 count, u32 reserved) {
  set_ = set;
  used_.assign(count, false);
  reserved_ = reserved;
}

u32 DescriptorSlots::Allocate() {
  for (size_t i = reserved_; i < used_.size(); ++i) {
    if (!used_[i]) {
      used_[i] = true;
      return static_cast<u32>(i);
    }
  }
  return kInvalidDescriptorIndex;
}

void DescriptorSlots::Free(u32 slot) { used_[slot] = false; }

void DescriptorSlots::Write(u32 slot, const nri::Descriptor *descriptor) {
  const nri::UpdateDescriptorRangeDesc update{.descriptorSet = set_,
                                              .rangeIndex = 0,
                                              .baseDescriptor = slot,
                                              .descriptors = &descriptor,
                                              .descriptorNum = 1};
  NRIInterface::Get().UpdateDescriptorRanges(&update, 1);
}

// Retire a GuestTexture's bindless slot. The slot keeps its live SRV until the
// fence-deferred drain rewrites it to the dimension-matched null sentinel, and
// descriptorIndex is invalidated immediately so no new reference is recorded.
// Caller holds s.mutex.
void ReleaseTextureSRVLocked(VideoState &s, GuestTexture *tex) {
  if (!tex || tex->descriptorIndex == kInvalidDescriptorIndex)
    return;
  const u32 slot = tex->descriptorIndex;
  tex->SetDescriptorIndex(kInvalidDescriptorIndex);
  u32 null_index = kNullTexture2DDescriptorIndex;
  switch (tex->viewDimension) {
  case TextureDimension::k3D:
    null_index = kNullTexture3DDescriptorIndex;
    break;
  case TextureDimension::kCube:
    null_index = kNullTextureCubeDescriptorIndex;
    break;
  default:
    break;
  }
  s.RecordingSlot().retired_descriptors.push_back({slot, null_index});
}

u32 BindTextureSRVLocked(VideoState &s, GuestTexture *tex) {
  if (!tex || !tex->texture || !s.texture_slots.Set()) {
    return kInvalidDescriptorIndex;
  }
  if (tex->descriptorIndex != kInvalidDescriptorIndex) {
    return tex->descriptorIndex;
  }
  if (!tex->textureView && tex->format != nri::Format::UNKNOWN) {
    const bool cube = tex->viewDimension == TextureDimension::kCube;
    tex->textureView = CreateHostTextureView(
        {.texture = tex->texture,
         .type = cube ? nri::TextureView::TEXTURE_CUBE
                      : nri::TextureView::TEXTURE,
         .format = tex->format,
         .mipNum =
             static_cast<nri::Dim_t>(tex->mipLevels ? tex->mipLevels : 1),
         .layerNum = static_cast<nri::Dim_t>(cube ? 6 : 1),
         .sliceNum = nri::REMAINING,
         .planes = IsDepthFormat(tex->format) ? nri::PlaneBits::DEPTH
                                              : nri::PlaneBits::ALL},
        "texture-srv");
  }
  if (!tex->textureView) {
    return kInvalidDescriptorIndex;
  }
  const u32 slot = s.texture_slots.Allocate();
  if (slot == kInvalidDescriptorIndex) {
    REXBD_ERROR("Bindless texture heap full at {} slots, SRV bind dropped",
             kBindlessTextureCount);
    return kInvalidDescriptorIndex;
  }
  s.texture_slots.Write(slot, tex->textureView.get());
  tex->SetDescriptorIndex(slot);
  return slot;
}

u32 Video::BindTextureSRV(GuestTexture *tex) {
  auto &s = state();
  std::lock_guard lock(s.mutex);
  return BindTextureSRVLocked(s, tex);
}

nri::SamplerDesc SamplerCache::Decode(const xe::TextureFetch &fetch) {
  nri::SamplerDesc d{};
  d.addressModes = {ConvertClamp(fetch.clamp_x), ConvertClamp(fetch.clamp_y),
                    ConvertClamp(fetch.clamp_z)};
  d.filters.min = ConvertFilter(fetch.min_filter);
  d.filters.mag = ConvertFilter(fetch.mag_filter);
  d.filters.mip = ConvertFilter(fetch.mip_filter);
  d.mipMax = std::numeric_limits<f32>::max();

  // Anisotropy is off by default, as BD's fetch constant sets aniso_filter to
  // 0. bd.anisotropy opts in, and only when every filter is already LINEAR:
  // D3D12_FILTER_ANISOTROPIC hardcodes LINEAR min/mag, so enabling aniso on a
  // POINT sampler silently upgrades it to bilinear on D3D12 but not on Vulkan.
  const i32 aniso = bd::cvars::Get().anisotropy.Get();
  const bool aniso_on = aniso > 0 && d.filters.mip == nri::Filter::LINEAR &&
                        d.filters.min == nri::Filter::LINEAR &&
                        d.filters.mag == nri::Filter::LINEAR;
  d.anisotropy = aniso_on ? static_cast<u8>(std::min(aniso, 16)) : u8{1};

  if (fetch.border_color == xe::BorderColor::k_ABGR_White)
    d.borderColor.f = {1.0f, 1.0f, 1.0f, 1.0f};
  return d;
}

u32 SamplerCache::SlotLocked(const nri::SamplerDesc &desc) {
  auto &s = state();
  if (!s.ready || !s.sampler_slots.Set())
    return kDefaultSamplerSlot;

  // The border color is dead without a border mode.
  nri::SamplerDesc wanted = desc;
  constexpr auto kBorder = nri::AddressMode::CLAMP_TO_BORDER;
  if (wanted.addressModes.u != kBorder && wanted.addressModes.v != kBorder &&
      wanted.addressModes.w != kBorder)
    wanted.borderColor = {};
  const u64 key = SamplerKey(wanted);
  if (const auto it = entries_.find(key); it != entries_.end())
    return it->second.slot;

  const u32 slot = s.sampler_slots.Allocate();
  if (slot == kInvalidDescriptorIndex) {
    REXBD_WARN_FIRST(
        4, "sampler-cache bindless sampler heap full, falling back to slot 0");
    return kDefaultSamplerSlot;
  }

  nri::Descriptor *sampler = nullptr;
  if (NRIInterface::Get().CreateSampler(*s.device, wanted, sampler) !=
      nri::Result::SUCCESS) {
    REXBD_ERROR_FIRST(4, "sampler-cache sampler creation failed");
    s.sampler_slots.Free(slot);
    return kDefaultSamplerSlot;
  }
  s.sampler_slots.Write(slot, sampler);
  entries_.emplace(key, Entry{NRIPtr<nri::Descriptor>(sampler), slot});
  return slot;
}

} // namespace bd::gpu
