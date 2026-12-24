/**
 * @file    gpu/nri_interface.h
 * @brief   The NRI function table and the owning pointer for NRI objects.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <memory>
#include <span>

#include <NRI.h>

#include <Extensions/NRIDeviceCreation.h>
#include <Extensions/NRIHelper.h>
#include <Extensions/NRISwapChain.h>

#include <rex/types.h>

namespace bd::gpu {

struct NRIInterface : nri::CoreInterface, nri::SwapChainInterface {
  // Every function is null until Load succeeds.
  static NRIInterface &Get();

  bool Load(const nri::Device &device);

  void WriteDescriptors(nri::DescriptorSet *set, u32 first,
                        std::span<const nri::Descriptor *const> views) const;
};

struct NRIDeleter {
  void operator()(nri::Device *object) const;
  void operator()(nri::Buffer *object) const;
  void operator()(nri::CommandAllocator *object) const;
  void operator()(nri::CommandBuffer *object) const;
  void operator()(nri::Descriptor *object) const;
  void operator()(nri::DescriptorPool *object) const;
  void operator()(nri::Fence *object) const;
  void operator()(nri::Pipeline *object) const;
  void operator()(nri::PipelineCache *object) const;
  void operator()(nri::PipelineLayout *object) const;
  void operator()(nri::QueryPool *object) const;
  void operator()(nri::SwapChain *object) const;
  void operator()(nri::Texture *object) const;
};

template <typename T> using NRIPtr = std::unique_ptr<T, NRIDeleter>;

} // namespace bd::gpu
