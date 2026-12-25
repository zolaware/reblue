/**
 * @file    gpu/pipeline/pipeline_cache.h
 * @brief   XXH3-keyed cache of native pipelines created from PipelineState,
 *          and the Vulkan VkPipelineCache kept between runs for drivers with
 *          no implicit disk cache.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <filesystem>
#include <mutex>
#include <shared_mutex>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

#include <rex/types.h>
#include <rex/utility.h>

#include "gpu/nri_interface.h"
#include "gpu/pipeline/pipeline_state.h"

namespace bd::gpu {

class PipelineCache : public rex::NonCopyable {
public:
  static PipelineCache &Get();

  // Call Sanitize on 'state' first.
  const nri::Pipeline *GetOrCreate(const PipelineState &state,
                                   bool *out_created = nullptr);

  // Only while the GPU is idle. The keys hold pointers that a new title load
  // reuses.
  void Reset();

  // Call after device creation and before any pipeline is compiled.
  void InitVulkanCache(nri::Device &device);

  // Any thread.
  nri::Result CreatePipeline(nri::Device &device,
                             nri::GraphicsPipelineDesc desc,
                             nri::Pipeline *&pipeline);

  void ShutdownVulkanCache();

  static std::filesystem::path FilePath(std::string_view name);

private:
  PipelineCache() = default;

  static NRIPtr<nri::Pipeline> Build(const PipelineState &state);

  std::vector<u8> ReadGrownCacheData();
  void SaveIfGrown();
  void SaverLoop(const std::stop_token &stop);
  void StopSaver();

  std::mutex mutex_;
  std::unordered_map<u64, NRIPtr<nri::Pipeline>> pipelines_;

  // Guards the saver and the file. Taken before vulkanCacheMutex_.
  std::mutex saveMutex_;
  size_t savedSize_ = 0;
  std::jthread saver_;

  // Shared by the builds, exclusive while the cache data is read.
  std::shared_mutex vulkanCacheMutex_;
  nri::PipelineCache *vulkanCache_ = nullptr;
};

} // namespace bd::gpu
