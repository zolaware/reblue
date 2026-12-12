/**
 * @file    engine/achievements/achievement_icon_tex.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "engine/achievements/achievements.h"

#include <format>
#include <memory>
#include <mutex>

#include <rex/bit.h>
#include <rex/ppc/image.h>
#include <rex/kernel/title_runtime.h>
#include <rex/filesystem/xdbf.h>
#include <rex/xam/achievement_manager.h>
#include <rex/xam/content_manager.h>

#include <stb_image.h>

#include "core/logging.h"
#include "engine/graphics/guest_texture.h"
#include "engine/graphics/live_texture_stamp.h"
#include "platform/platform.h"

namespace bd::engine {

namespace {

// Cells are the size the icons ship at, and both atlas dimensions stay powers
// of two so a row's UV rect is exact and no cell bleeds into its neighbor.
constexpr u32 kCellSize = 64;
constexpr u32 kAtlasCols = 8;
constexpr u32 kAtlasWidth = kCellSize * kAtlasCols;
constexpr u32 kMaxAtlasRows = 16;

// Cell 0 is never drawn into: a row that asks for a cell past the end of the
// atlas resolves there and draws nothing, rather than a corner of somebody
// else's icon.
constexpr u32 kFirstIconCell = 1;

std::vector<u8> LoadIconPng(const rex::Achievement &info) {
  // Ours are baked into the executable and registered as metadata assets at
  // catalog time. The title's live in its own XDBF image table.
  if (!info.icon_path.empty()) {
    if (const auto asset = rex::ppc::FindEmbeddedMetadataAsset(info.icon_path))
      return {asset->bytes.begin(), asset->bytes.end()};
  }
  if (info.image_id) {
    auto *rt = REX_RUNTIME();
    const std::unique_ptr<rex::filesystem::IXDBFTitleData> xdbf =
        rt ? rt->GetTitleXDBF() : nullptr;
    if (xdbf && xdbf->IsValid()) {
      const auto block =
          xdbf->GetEntry(rex::filesystem::XDBFSection::kImage, info.image_id);
      if (block)
        return {block.buffer, block.buffer + block.size};
    }
  }
  return {};
}

// Nearest-neighbor into the cell: the icons ship at cell size, so this only
// covers a title whose XDBF images are authored at some other resolution.
void BlitCell(std::vector<u8> &rgba, u32 atlasHeight, u32 cell,
              const stbi_uc *src, int srcW, int srcH) {
  const u32 col = cell % kAtlasCols;
  const u32 row = cell / kAtlasCols;
  if (row >= atlasHeight / kCellSize)
    return;

  for (u32 y = 0; y < kCellSize; ++y) {
    const u32 sy = static_cast<u32>(srcH) * y / kCellSize;
    for (u32 x = 0; x < kCellSize; ++x) {
      const u32 sx = static_cast<u32>(srcW) * x / kCellSize;
      const stbi_uc *px = src + (size_t(sy) * static_cast<u32>(srcW) + sx) * 4;
      u8 *dst = rgba.data() + ((size_t(row) * kCellSize + y) * kAtlasWidth +
                               col * kCellSize + x) *
                                  4;
      dst[0] = px[0];
      dst[1] = px[1];
      dst[2] = px[2];
      dst[3] = px[3];
    }
  }
}

} // namespace

void Achievements::BuildAtlas() {
  auto *rt = REX_RUNTIME();
  // Registration order, not the viewer's display order: this is cached for the
  // life of the process, and the viewer re-sorts its rows on every visit.
  const auto catalog = rt ? rt->GetAchievementManager().ListAchievements()
                          : std::vector<rex::Achievement>();
  // Left unbuilt rather than cached empty, so a read once the runtime is up
  // still gets an atlas.
  if (catalog.empty()) {
    REXBD_WARN("achv no catalog to build an icon atlas from");
    return;
  }

  builtCount_ = catalog.size();
  const u32 cells = static_cast<u32>(catalog.size()) + kFirstIconCell;
  atlasRows_ = rex::next_pow2((cells + kAtlasCols - 1u) / kAtlasCols);
  if (atlasRows_ > kMaxAtlasRows) {
    atlasRows_ = kMaxAtlasRows;
    REXBD_WARN("achv {} achievements exceed the {} the icon atlas holds, the "
            "rest draw without one",
            catalog.size(), kMaxAtlasRows * kAtlasCols - kFirstIconCell);
  }
  const u32 height = atlasRows_ * kCellSize;

  std::vector<u8> rgba(size_t(kAtlasWidth) * height * 4, 0);
  cells_.clear();
  for (size_t i = 0; i < catalog.size(); ++i) {
    const u32 cell = static_cast<u32>(i) + kFirstIconCell;
    if (cell / kAtlasCols >= atlasRows_)
      break;

    const std::vector<u8> png = LoadIconPng(catalog[i]);
    if (png.empty())
      continue;

    int w = 0, h = 0, channels = 0;
    stbi_uc *pixels = stbi_load_from_memory(
        png.data(), static_cast<int>(png.size()), &w, &h, &channels, 4);
    if (!pixels || w <= 0 || h <= 0) {
      if (pixels)
        stbi_image_free(pixels);
      REXBD_WARN("achv icon for 0x{:X} is not a decodable image", catalog[i].id);
      continue;
    }
    BlitCell(rgba, height, cell, pixels, w, h);
    stbi_image_free(pixels);
    cells_[catalog[i].id] = cell;
  }

  atlas_ = BuildGuestTexture(rgba, kAtlasWidth, height);
  REXBD_DEBUG("achv icon atlas {}x{} holds {} of {} icons", kAtlasWidth, height,
           cells_.size(), catalog.size());
}

const std::vector<u8> *Achievements::IconAtlas() {
  std::lock_guard lock(mutex_);
  if (!atlas_)
    BuildAtlas();
  return atlas_ ? &*atlas_ : nullptr;
}

void Achievements::SyncIconAtlas() {
  auto *rt = REX_RUNTIME();
  const size_t count = rt ? rt->GetAchievementManager().ListAchievements().size() : 0;

  std::lock_guard lock(mutex_);
  if (count != 0 && (!atlas_ || count != builtCount_))
    BuildAtlas();
  if (!atlas_)
    return;
  stamp_.Sync(kIconAtlasRef, static_cast<u32>(builtCount_),
              [this] { return *atlas_; });
}

AchievementIconUv Achievements::IconUV(u32 id) {
  std::lock_guard lock(mutex_);
  if (!atlas_)
    BuildAtlas();

  if (atlasRows_ == 0)
    return {};

  const auto it = cells_.find(id);
  const u32 cell = it != cells_.end() ? it->second : 0;

  const u32 col = cell % kAtlasCols;
  const u32 row = cell / kAtlasCols;

  AchievementIconUv uv;
  uv.u0 = static_cast<float>(col) / kAtlasCols;
  uv.u1 = static_cast<float>(col + 1) / kAtlasCols;
  uv.v0 = static_cast<float>(row) / atlasRows_;
  uv.v1 = static_cast<float>(row + 1) / atlasRows_;
  return uv;
}

std::string Achievements::IconKey(std::string_view csvDir) {
  return std::format("{}\\{}.dds", csvDir, kIconAtlasRef);
}

} // namespace bd::engine
