/**
 * @file    gpu/imgui_overlay_drawer.h
 * @brief   The IOverlayRenderer for the overlays and dialogs.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <memory>
#include <rex/result.h>
#include <rex/types.h>

#include <rex/overlay_renderer.h>

#include "gpu/command_list.h"

struct ImDrawData;
struct ImTextureData;

namespace bd::gpu {

// Created before reblue's device, so it binds the device lazily.
class ImGuiOverlayDrawer final : public rex::IOverlayRenderer {
public:
  ImGuiOverlayDrawer();
  ~ImGuiOverlayDrawer() override;

  void SetTarget(CommandList &cmd, u32 width, u32 height);

  void RenderOverlays(ImDrawData &draw_data) override;

private:
  bool TryInitDeviceResources();

  void UpdateTexture(ImTextureData &texture);

  // Only inside the overlay pass, where the parked Present holds the video
  // state lock.
  void RetireTexture(ImTextureData &texture);

  u32 rt_w_ = 0;
  u32 rt_h_ = 0;
  CommandList *cmd_ = nullptr;

  NRIPtr<nri::Pipeline> pipeline_;
  nri::Format pipeline_format_ = nri::Format::UNKNOWN;
  std::unique_ptr<GuestTexture> white_texture_;
};

} // namespace bd::gpu
