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
#include <filesystem>
#include <mutex>
#include <thread>
#include <vector>

#include <plume_render_interface.h>
#include <rex/path_settings.h>
#include <rex/platform/thread.h>
#include <rex/platform/file.h>
#include <rex/kernel/title_runtime.h>
#include <rex/string/text.h>
#include <rex/types.h>

#include "core/logging.h"
#include "platform/platform.h"
#include "core/cvar_table.h"

namespace bd::gpu {

namespace {

constexpr auto kSaveInterval = std::chrono::seconds(60);

std::mutex g_mutex;
plume::RenderDevice *g_device = nullptr;
size_t g_savedSize = 0;
std::jthread *g_saver = nullptr;

std::filesystem::path CacheFilePath() {
  std::filesystem::path root = REX_PATHS().cache_root.Get();
  if (root.empty())
    root = rex::platform::GetUserFolder();
  return root / "vulkan_pipeline_cache.bin";
}

void SaveIfGrown() {
  std::lock_guard<std::mutex> lock(g_mutex);
  std::vector<u8> data;
  if (!g_device || !g_device->getPipelineCacheData(data) ||
      data.size() <= g_savedSize)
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

void InitVulkanCache(plume::RenderDevice *device) {
  StopSaver();

  const auto path = CacheFilePath();
  std::vector<u8> blob;
  if (auto bytes = rex::platform::ReadHostFile(path))
    blob = std::move(*bytes);
  if (blob.empty()) {
    REXBD_INFO("vulkan pipeline cache: none at {}",
               rex::string::PathToUTF8(path));
  } else {
    const bool accepted =
        device->loadPipelineCacheData(blob.data(), blob.size());
    REXBD_INFO("vulkan pipeline cache: {} {} bytes from {}",
                accepted ? "accepted" : "rejected", blob.size(),
               rex::string::PathToUTF8(path));
  }

  std::vector<u8> current;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_device = device;
    g_savedSize = device->getPipelineCacheData(current) ? current.size() : 0;
    g_saver = new std::jthread(
        rex::platform::Spawn("vulkan pipeline cache", SaverLoop));
  }
}

void ShutdownVulkanCache() {
  StopSaver();
  SaveIfGrown();
  std::lock_guard<std::mutex> lock(g_mutex);
  g_device = nullptr;
}

} // namespace bd::gpu
