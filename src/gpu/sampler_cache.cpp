/**
 * @file    gpu/sampler_cache.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "gpu/sampler_cache.h"

#include <algorithm>
#include <cstring>
#include <limits>
#include <mutex>
#include <unordered_map>

#include <rex/logging/log_category.h>
#include <rex/xenos/fetch.h>

#include "core/cvar_table.h"
#include "core/logging.h"
#include "gpu/bindless_allocator.h"
#include "gpu/device.h"

namespace bd::gpu {

namespace {

namespace xe = rex::xenos;

constexpr u32 kFirstSamplerSlot = 1;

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

struct CachedSampler {
  NRIPtr<nri::Descriptor> sampler;
  u32 slot = 0;
};

struct Cache {
  std::unordered_map<u64, CachedSampler> map;
  std::mutex mutex;
};

Cache &cache() {
  static Cache c;
  return c;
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

nri::SamplerDesc DecodeFromFetch(const u32 fc[6]) {
  xe::TextureFetch fetch;
  std::memcpy(&fetch, fc, sizeof(fetch));

  nri::SamplerDesc d{};
  d.addressModes = {ConvertClamp(fetch.clamp_x), ConvertClamp(fetch.clamp_y),
                    ConvertClamp(fetch.clamp_z)};
  d.filters.min = ConvertFilter(fetch.min_filter);
  d.filters.mag = ConvertFilter(fetch.mag_filter);
  d.filters.mip = ConvertFilter(fetch.mip_filter);
  d.mipMax = std::numeric_limits<f32>::max();

  // Anisotropy is off by default, as BD's fetch constant sets aniso_filter to
  // 0. bd_anisotropy opts in, and only when every filter is already LINEAR:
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

u32 ResolveSlotLocked(const nri::SamplerDesc &desc) {
  auto &s = state();
  if (!s.ready || !s.device || !s.sampler_descriptor_set)
    return 0;

  // The border color is dead without a border mode.
  nri::SamplerDesc wanted = desc;
  constexpr auto kBorder = nri::AddressMode::CLAMP_TO_BORDER;
  if (wanted.addressModes.u != kBorder && wanted.addressModes.v != kBorder &&
      wanted.addressModes.w != kBorder)
    wanted.borderColor = {};
  const u64 key = SamplerKey(wanted);

  auto &c = cache();
  std::lock_guard lock(c.mutex);
  if (const auto it = c.map.find(key); it != c.map.end())
    return it->second.slot;

  // Heap slot alloc relies on the state().mutex the caller already holds.
  const u32 slot =
      BindlessAllocateSlot(s.sampler_descriptor_used, kFirstSamplerSlot, 0);
  if (slot == 0) {
    REXBD_WARN_FIRST(
        4, "sampler-cache bindless sampler heap full, falling back to slot 0");
    return 0;
  }

  const auto &nri = NRIInterface::Get();
  nri::Descriptor *sampler = nullptr;
  if (nri.CreateSampler(*s.device, wanted, sampler) != nri::Result::SUCCESS) {
    REXBD_ERROR_FIRST(4, "sampler-cache sampler creation failed");
    BindlessFreeSlot(s.sampler_descriptor_used, slot, kFirstSamplerSlot);
    return 0;
  }
  const nri::UpdateDescriptorRangeDesc update{
      .descriptorSet = s.sampler_descriptor_set,
      .rangeIndex = 0,
      .baseDescriptor = slot,
      .descriptors = &sampler,
      .descriptorNum = 1};
  nri.UpdateDescriptorRanges(&update, 1);
  c.map.emplace(key, CachedSampler{NRIPtr<nri::Descriptor>(sampler), slot});
  return slot;
}

} // namespace bd::gpu
