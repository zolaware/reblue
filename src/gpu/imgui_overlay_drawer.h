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

class ImmediateTexture final {
public:
  ImmediateTexture(u32 tex_slot, NRIPtr<nri::Texture> texture,
                   NRIPtr<nri::Descriptor> view);
  ~ImmediateTexture();

  // Parks the image, view and slot without taking the video state lock. Only
  // for the overlay pass, where Present is parked holding it. The destructor
  // does the same through the locking path when Retire never ran.
  void Retire();

private:
  u32 tex_slot_;
  NRIPtr<nri::Texture> texture_;
  NRIPtr<nri::Descriptor> view_;
};

// Binds the device lazily because it exists before reblue's device.
class ImGuiOverlayDrawer final : public rex::IOverlayRenderer {
public:
  ImGuiOverlayDrawer();
  ~ImGuiOverlayDrawer() override;

  // The list the next RenderOverlays draws into. Its bound target is the back
  // buffer.
  void SetTarget(CommandList &cmd, u32 width, u32 height);

  void RenderOverlays(ImDrawData &draw_data) override;

private:
  bool TryInitDeviceResources(); // lazy GPU init, false if device not ready

  void UpdateTexture(ImTextureData &texture);

  // Only valid inside the overlay pass, see ImmediateTexture::Retire.
  void RetireTexture(ImTextureData &texture);

  // Requires an open Present command list.
  bool UploadRGBA8Texture(u32 w, u32 h, const u8 *rgba,
                          NRIPtr<nri::Texture> &out_tex,
                          NRIPtr<nri::Descriptor> &out_view,
                          u32 &out_slot);

  u32 rt_w_ = 0;
  u32 rt_h_ = 0;
  CommandList *cmd_ = nullptr;

  NRIPtr<nri::Pipeline> pipeline_;
  // The swap chain format pipeline_ was built for.
  nri::Format pipeline_format_ = nri::Format::UNKNOWN;
  NRIPtr<nri::Texture> white_texture_;
  NRIPtr<nri::Descriptor> white_view_;
  u32 white_slot_ = 0;
};

} // namespace bd::gpu
