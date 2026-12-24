/**
 * @file    gpu/nri_interface.cpp
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "gpu/nri_interface.h"

namespace bd::gpu {

// Never destroyed. Statics that hold NRI objects free them during teardown.
NRIInterface &NRIInterface::Get() {
  static NRIInterface &table = *new NRIInterface{};
  return table;
}

bool NRIInterface::Load(const nri::Device &device) {
  return nri::nriGetInterface(device, NRI_INTERFACE(nri::CoreInterface),
                              static_cast<nri::CoreInterface *>(this)) ==
             nri::Result::SUCCESS &&
         nri::nriGetInterface(device, NRI_INTERFACE(nri::SwapChainInterface),
                              static_cast<nri::SwapChainInterface *>(this)) ==
             nri::Result::SUCCESS;
}

void NRIInterface::WriteDescriptors(
    nri::DescriptorSet *set, u32 first,
    std::span<const nri::Descriptor *const> views) const {
  const nri::UpdateDescriptorRangeDesc update{
      .descriptorSet = set,
      .rangeIndex = 0,
      .baseDescriptor = first,
      .descriptors = views.data(),
      .descriptorNum = static_cast<u32>(views.size())};
  UpdateDescriptorRanges(&update, 1);
}

void NRIDeleter::operator()(nri::Device *object) const {
  nri::nriDestroyDevice(object);
}

void NRIDeleter::operator()(nri::Buffer *object) const {
  NRIInterface::Get().DestroyBuffer(object);
}

void NRIDeleter::operator()(nri::CommandAllocator *object) const {
  NRIInterface::Get().DestroyCommandAllocator(object);
}

void NRIDeleter::operator()(nri::CommandBuffer *object) const {
  NRIInterface::Get().DestroyCommandBuffer(object);
}

void NRIDeleter::operator()(nri::Descriptor *object) const {
  NRIInterface::Get().DestroyDescriptor(object);
}

void NRIDeleter::operator()(nri::DescriptorPool *object) const {
  NRIInterface::Get().DestroyDescriptorPool(object);
}

void NRIDeleter::operator()(nri::Fence *object) const {
  NRIInterface::Get().DestroyFence(object);
}

void NRIDeleter::operator()(nri::Pipeline *object) const {
  NRIInterface::Get().DestroyPipeline(object);
}

void NRIDeleter::operator()(nri::PipelineCache *object) const {
  NRIInterface::Get().DestroyPipelineCache(object);
}

void NRIDeleter::operator()(nri::PipelineLayout *object) const {
  NRIInterface::Get().DestroyPipelineLayout(object);
}

void NRIDeleter::operator()(nri::QueryPool *object) const {
  NRIInterface::Get().DestroyQueryPool(object);
}

void NRIDeleter::operator()(nri::SwapChain *object) const {
  NRIInterface::Get().DestroySwapChain(object);
}

void NRIDeleter::operator()(nri::Texture *object) const {
  NRIInterface::Get().DestroyTexture(object);
}

} // namespace bd::gpu
