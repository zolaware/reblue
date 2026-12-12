/**
 * @file    engine/graphics/field_camera.h
 * @brief   Raw mouse look on the field camera.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#pragma once

#include <chrono>
#include <cstddef>

#include <rex/types.h>

namespace bd::engine {

// output is the camera the issCamera of an event scene writes each update,
// and dir its heading.
struct GameCamera_t {
  u8 _pad000[0x04];
  be_f32 output[64];
  u8 _pad104[0x130 - 0x104];
  be_f32 yawMode;
  u8 _pad134[0x14C - 0x134];
  be_f32 pitchLimitPos;
  be_f32 pitchLimitNeg;
  u8 _pad154[0x190 - 0x154];
  be_u32 realignTick;
  u8 _pad194[0x1AC - 0x194];
  be_u32 scriptedMoveFlag;
  u8 _pad1B0[0x1EC - 0x1B0];
  be_u32 stickDisabled;
  u8 _pad1F0[0x218 - 0x1F0];
  be_f32 eye[3];
  u8 _pad224[0x254 - 0x224];
  be_f32 pitch;
  be_f32 yaw;
  u8 _pad25C[0x26C - 0x25C];
  be_f32 pitchSpeed;
  be_f32 yawSpeed;
  u8 _pad274[0x27C - 0x274];
  be_f32 dir[2];
  be_u32 stickActivity;
  u8 _pad288[0x294 - 0x288];
  be_f32 wallYaw;
  be_f32 wallYawTarget;
  be_u32 steerLinger;
  be_u32 steering;
  be_f32 lookTarget[3];
  be_u32 scriptedMoveCancelable;
  u8 _pad2B4[0x424 - 0x2B4];
  be_u32 scriptedMove;
  be_u32 locked;
  u8 _pad42C[0x49C - 0x42C];
};
static_assert(offsetof(GameCamera_t, output) == 0x004);
static_assert(offsetof(GameCamera_t, yawMode) == 0x130);
static_assert(offsetof(GameCamera_t, pitchLimitPos) == 0x14C);
static_assert(offsetof(GameCamera_t, pitchLimitNeg) == 0x150);
static_assert(offsetof(GameCamera_t, realignTick) == 0x190);
static_assert(offsetof(GameCamera_t, scriptedMoveFlag) == 0x1AC);
static_assert(offsetof(GameCamera_t, stickDisabled) == 0x1EC);
static_assert(offsetof(GameCamera_t, eye) == 0x218);
static_assert(offsetof(GameCamera_t, pitch) == 0x254);
static_assert(offsetof(GameCamera_t, yaw) == 0x258);
static_assert(offsetof(GameCamera_t, pitchSpeed) == 0x26C);
static_assert(offsetof(GameCamera_t, yawSpeed) == 0x270);
static_assert(offsetof(GameCamera_t, dir) == 0x27C);
static_assert(offsetof(GameCamera_t, stickActivity) == 0x284);
static_assert(offsetof(GameCamera_t, wallYaw) == 0x294);
static_assert(offsetof(GameCamera_t, wallYawTarget) == 0x298);
static_assert(offsetof(GameCamera_t, steerLinger) == 0x29C);
static_assert(offsetof(GameCamera_t, steering) == 0x2A0);
static_assert(offsetof(GameCamera_t, lookTarget) == 0x2A4);
static_assert(offsetof(GameCamera_t, scriptedMoveCancelable) == 0x2B0);
static_assert(offsetof(GameCamera_t, scriptedMove) == 0x424);
static_assert(offsetof(GameCamera_t, locked) == 0x428);
REX_STATIC_ASSERT_SIZE(GameCamera_t, 0x49C);

// Motion taken after a longer gap than this is discarded, to prevent a jump
// when look resumes.
inline constexpr auto kStaleLook = std::chrono::milliseconds(250);

// Radians of turn per count of mouse motion, with the invert settings
// applied. Yaw follows dx and pitch follows dy.
struct LookGain {
  f32 yaw = 0.0f;
  f32 pitch = 0.0f;
};

LookGain MouseLookGain();

struct PendingLook {
  f32 yaw = 0.0f;
  f32 pitch = 0.0f;
  f32 pivot[3] = {};
};

bool PendingMouseLook(u64 tick, f32 alpha, PendingLook &out);

// After the title unloaded. Clears the published look and the pitch latches.
void ResetFieldCamera();

} // namespace bd::engine
