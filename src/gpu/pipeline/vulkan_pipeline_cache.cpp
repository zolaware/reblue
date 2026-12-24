/**
 * @file    gpu/pipeline/vulkan_pipeline_cache.cpp
 * @brief   Persists the Vulkan VkPipelineCache between runs, for drivers with
 *          no implicit disk cache.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "gpu/pipeline/vulkan_pipeline_cache.h"

#include <chrono>
#include <condition_variable>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <shared_mutex>
#include <span>
#include <thread>
#include <vector>

#include <rex/kernel/title_runtime.h>
#include <rex/path_settings.h>
#include <rex/platform/file.h>
#include <rex/platform/thread.h>
#include <rex/string/text.h>
#include <rex/types.h>

#include "core/cvar_table.h"
#include "core/logging.h"
#include "platform/platform.h"

namespace bd::gpu {

namespace {

constexpr auto kSaveInterval = std::chrono::seconds(60);

// Shared by the builds, exclusive while the cache data is read.
std::shared_mutex g_cacheMutex;
nri::PipelineCache *g_cache = nullptr;

// Guards the saver and the file. Taken before g_cacheMutex.
std::mutex g_mutex;
size_t g_savedSize = 0;
std::jthread *g_saver = nullptr;

std::filesystem::path CacheFilePath() {
  std::filesystem::path root = REX_PATHS().cache_root.Get();
  if (root.empty())
    root = rex::platform::GetUserFolder();
  return root / "vulkan_pipeline_cache.bin";
}

// The first fields of VkPipelineCacheHeaderVersionOne. A 16-byte cache UUID
// follows, which the driver checks along with the vendor.
struct CacheHeader {
  u32 headerSize;
  u32 headerVersion;
  u32 vendorId;
  u32 deviceId;
};
constexpr u32 kCacheHeaderSize = sizeof(CacheHeader) + 16;
constexpr u32 kCacheHeaderVersionOne = 1;

bool HeaderMatches(const nri::Device &device, std::span<const u8> blob) {
  if (blob.size() < kCacheHeaderSize)
    return false;
  CacheHeader header;
  std::memcpy(&header, blob.data(), sizeof(header));
  return header.headerSize >= kCacheHeaderSize &&
         header.headerSize <= blob.size() &&
         header.headerVersion == kCacheHeaderVersionOne &&
         header.deviceId ==
             NRIInterface::Get().GetDeviceDesc(device).adapterDesc.deviceId;
}

// Null when the driver refuses the data. An empty blob makes an empty cache.
nri::PipelineCache *CreateCache(nri::Device &device, std::span<const u8> blob) {
  nri::PipelineCache *cache = nullptr;
  const nri::PipelineCacheDesc desc{
      .data = blob.empty() ? nullptr : blob.data(), .size = blob.size()};
  if (NRIInterface::Get().CreatePipelineCache(device, desc, cache) !=
      nri::Result::SUCCESS)
    return nullptr;
  return cache;
}

u64 CacheDataSize(nri::PipelineCache &cache) {
  u64 size = 0;
  if (NRIInterface::Get().GetPipelineCacheData(cache, nullptr, size) !=
      nri::Result::SUCCESS)
    return 0;
  return size;
}

// Empty unless the cache grew since the last save.
std::vector<u8> ReadGrownCacheData() {
  std::unique_lock lock(g_cacheMutex);
  if (!g_cache)
    return {};
  u64 size = CacheDataSize(*g_cache);
  if (size <= g_savedSize)
    return {};
  std::vector<u8> data(size);
  if (NRIInterface::Get().GetPipelineCacheData(*g_cache, data.data(), size) !=
      nri::Result::SUCCESS)
    return {};
  data.resize(size);
  return data;
}

void SaveIfGrown() {
  std::lock_guard<std::mutex> lock(g_mutex);
  const std::vector<u8> data = ReadGrownCacheData();
  if (data.empty())
    return;

  const auto path = CacheFilePath();
  if (const auto written = rex::platform::WriteHostFile(path, data);
      !written) {
    REXBD_WARN("vulkan pipeline cache: not written: {}",
               written.error().GetDescription());
    return;
  }
  g_savedSize = data.size();
  REXBD_DEBUG("vulkan pipeline cache: saved {} bytes to {}", data.size(),
               rex::string::PathToUTF8(path));
}

void SaverLoop(const std::stop_token &stop) {
  std::mutex waitMutex;
  std::condition_variable_any wake;
  std::unique_lock<std::mutex> lock(waitMutex);
  while (!stop.stop_requested()) {
    wake.wait_for(lock, stop, kSaveInterval, [] { return false; });
    if (stop.stop_requested())
      break;
    SaveIfGrown();
  }
}

void StopSaver() {
  std::jthread *saver;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    saver = g_saver;
    g_saver = nullptr;
  }
  if (!saver)
    return;
  saver->request_stop();
  saver->join();
  delete saver;
}

} // namespace

void InitVulkanCache(nri::Device &device) {
  StopSaver();

  const auto path = CacheFilePath();
  std::vector<u8> blob;
  if (auto bytes = rex::platform::ReadHostFile(path))
    blob = std::move(*bytes);
  nri::PipelineCache *cache = nullptr;
  if (blob.empty()) {
    REXBD_INFO("vulkan pipeline cache: none at {}",
               rex::string::PathToUTF8(path));
  } else {
    if (HeaderMatches(device, blob))
      cache = CreateCache(device, blob);
    REXBD_INFO("vulkan pipeline cache: {} {} bytes from {}",
               cache ? "accepted" : "rejected", blob.size(),
               rex::string::PathToUTF8(path));
  }

  if (!cache)
    cache = CreateCache(device, {});
  if (!cache) {
    REXBD_WARN("vulkan pipeline cache: not created, pipelines build without it");
    return;
  }

  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_savedSize = CacheDataSize(*cache);
    {
      std::unique_lock cacheLock(g_cacheMutex);
      g_cache = cache;
    }
    g_saver = new std::jthread(
        rex::platform::Spawn("vulkan pipeline cache", SaverLoop));
  }
}

nri::Result CreatePipelineWithCache(nri::Device &device,
                                    nri::GraphicsPipelineDesc desc,
                                    nri::Pipeline *&pipeline) {
  std::shared_lock lock(g_cacheMutex);
  desc.cache = g_cache;
  return NRIInterface::Get().CreateGraphicsPipeline(device, desc, pipeline);
}

void ShutdownVulkanCache() {
  StopSaver();
  SaveIfGrown();
}

} // namespace bd::gpu
