/**
 * @file    engine/graphics/camera_view.h
 * @brief   One node of the engine's camera view list, g_bdCameraViewList.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <cstddef>

#include <rex/kernel/memory_view.h>
#include <rex/types.h>

#include "engine/graphics/frame_interp.h"
#include "engine/object.h"

namespace bd::engine {

namespace addr {
// The eye the shaders read, the start of the active camera bdBuildViewMatrix
// fills.
REX_GUEST_GLOBAL((be_f32[3]), kShaderEye, 0x82DE8770);
} // namespace addr

struct CameraViewParams_t {
  /* 0x000 */ u8 _pad000[0xA0];
  /* 0x0A0 */ be_f32 view[16];
  /* 0x0E0 */ be_f32 proj[16];
  /* 0x120 */ be_f32 eye[3];
  /* 0x12C */ be_f32 at[3];
  /* 0x138 */ u8 _pad138[0x178 - 0x138];
  /* 0x178 */ be_u32 renderList[7];
  /* 0x194 */ u8 _pad194[0x198 - 0x194];
};
static_assert(offsetof(CameraViewParams_t, view) == 0xA0);
static_assert(offsetof(CameraViewParams_t, proj) == 0xE0);
static_assert(offsetof(CameraViewParams_t, eye) == 0x120);
static_assert(offsetof(CameraViewParams_t, at) == 0x12C);
static_assert(offsetof(CameraViewParams_t, renderList) == 0x178);
REX_STATIC_ASSERT_SIZE(CameraViewParams_t, 0x198);

// Visual::Screen, the color or depth target of a camera view.
struct VisualScreen_t {
  /* 0x00 */ be_u32 vtable;
  /* 0x04 */ be_u32 texture;
};
static_assert(offsetof(VisualScreen_t, texture) == 0x04);

// Only the fields the host reads or writes. The list is linked through next and
// the main view is the first node whose id is zero.
struct CameraView_t {
  /* 0x000 */ be_i32 id;
  /* 0x004 */ u8 _pad004[0x1C - 0x04];
  /* 0x01C */ be_u32 next;
  /* 0x020 */ u8 _pad020[0x38 - 0x20];
  /* 0x038 */ be_f32 texSize[2];
  /* 0x040 */ u8 _pad040[0xB8 - 0x40];
  /* 0x0B8 */ be_f32 view[16];
  /* 0x0F8 */ be_f32 proj[16];
  /* 0x138 */ u8 _pad138[0x1D0 - 0x138];
  // The sub-view pass memcpys the block at 0x18 up to 0x1B0, so this is the
  // copy of texSize, which it then scales by rate.
  /* 0x1D0 */ be_f32 renderSize[2];
  /* 0x1D8 */ u8 _pad1D8[0x348 - 0x1D8];
  /* 0x348 */ be_f32 rate;
  /* 0x34C */ u8 _pad34C[0x20F0 - 0x34C];
};
static_assert(offsetof(CameraView_t, id) == 0x00);
static_assert(offsetof(CameraView_t, next) == 0x1C);
static_assert(offsetof(CameraView_t, texSize) == 0x38);
static_assert(offsetof(CameraView_t, view) == 0xB8);
static_assert(offsetof(CameraView_t, proj) == 0xF8);
static_assert(offsetof(CameraView_t, renderSize) == 0x1D0);
static_assert(offsetof(CameraView_t, rate) == 0x348);
REX_STATIC_ASSERT_SIZE(CameraView_t, 0x20F0);

// The frustum of the view being rendered. The planes face outward.
struct RenderFrustum_t {
  /* 0x00 */ u8 _pad00[0x40];
  /* 0x40 */ be_f32 planes[6][4];
};
static_assert(offsetof(RenderFrustum_t, planes) == 0x40);
REX_STATIC_ASSERT_SIZE(RenderFrustum_t, 0xA0);

class CameraView : public Object {
public:
  CameraView() = default;
  explicit CameraView(u32 address) : Object(address) {}

  // The first node of the camera view list whose id is zero.
  static CameraView Main();

  // False when the view does not resolve.
  bool Matrices(float view[16], float proj[16]) const;

  // The main view shows another shot since the last tick. A cut is only marked
  // when the view renders, which is after the tasks have updated and drawn.
  // Game thread.
  static bool MainCut();
};

class CameraViewParams : public Object {
public:
  // The view, projection and camera point tracks, defined in camera_view.cpp.
  struct HostState;

  CameraViewParams() = default;
  explicit CameraViewParams(u32 address) : Object(address) {}

  // Points view and proj at blended copies of the matrices they name when one
  // is due. Takes the lock.
  static void ServeCameraMatrices(u32 &view, u32 &proj);

  // The render view holds the sun or the cube shadow light's view.
  static bool InShadowDepthPass();

  // Replaces bdSphereInView, the cull test of the current render mode. center
  // is three floats. Returns 0 when the sphere is outside.
  static u32 SphereInView(u32 center, f32 radius);

  // The CameraViewParams of the view being submitted on this thread, or 0
  // outside a view submit. BD rebuilds the sun light view once per view.
  static u32 SubmittingView();

  static void Prune(const FrameInterp::Lock &);

  // Before the title launches.
  static void AttachTitle();

  // After the title unloaded. Clears every track without touching game
  // memory.
  static void DetachTitle();
};

} // namespace bd::engine
