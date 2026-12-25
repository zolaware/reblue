/**
 * @file    gpu/descriptors.h
 * @brief   The bindless texture and sampler slots, and the sampler cache.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <unordered_map>
#include <vector>

#include <rex/types.h>
#include <rex/xenos/fetch.h>

#include "gpu/nri_interface.h"

namespace bd::gpu {

constexpr u32 kBindlessTextureCount = 65536;
constexpr u32 kBindlessSamplerCount = 1024;

// Slot 0 is the D3D9 reset state.
enum : u32 {
  kDefaultSamplerSlot = 0,
  kPointSamplerSlot = 1,
  kReservedSamplerCount = 2,
};

// Caller holds state().mutex.
class DescriptorSlots {
public:
  void Init(nri::DescriptorSet *set, u32 count, u32 reserved);

  nri::DescriptorSet *Set() const { return set_; }

  u32 Allocate();
  void Free(u32 slot);
  void Write(u32 slot, const nri::Descriptor *descriptor);

private:
  nri::DescriptorSet *set_ = nullptr;
  std::vector<bool> used_;
  u32 reserved_ = 0;
};

// Caller holds state().mutex.
class SamplerCache {
public:
  static nri::SamplerDesc Decode(const rex::xenos::TextureFetch &fetch);

  u32 SlotLocked(const nri::SamplerDesc &desc);

private:
  struct Entry {
    NRIPtr<nri::Descriptor> sampler;
    u32 slot = 0;
  };
  std::unordered_map<u64, Entry> entries_;
};

} // namespace bd::gpu
