/**
 * @file    gpu/pipeline/vulkan_pipeline_cache.h
 * @brief   Persists the Vulkan VkPipelineCache between runs, for drivers with
 *          no implicit disk cache.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include "gpu/nri_interface.h"

namespace bd::gpu {

// Loads the saved cache and starts the periodic saver. Call after device
// creation and before any pipeline is compiled.
void InitVulkanCache(nri::Device &device);

// Builds a pipeline through the cache, or without one before InitVulkanCache.
// Any thread. The saver reads the cache data only between builds.
nri::Result CreatePipelineWithCache(nri::Device &device,
                                    nri::GraphicsPipelineDesc desc,
                                    nri::Pipeline *&pipeline);

// Stops the saver and writes a final save if the cache grew.
void ShutdownVulkanCache();

} // namespace bd::gpu
