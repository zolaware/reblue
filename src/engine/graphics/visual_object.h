/**
 * @file    engine/graphics/visual_object.h
 * @brief   The engine's VisualObject, the model instance the loader and the
 *          bone update both work on.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <array>
#include <cstddef>
#include <optional>

#include <rex/kernel/types/memory.h>
#include <rex/types.h>

#include "engine/graphics/frame_interp.h"
#include "engine/object.h"

namespace bd::engine {

struct AnimClip_t {
  /* 0x00 */ u8 unk_0x00[0x04];
  /* 0x04 */ be_u16 length;
};
static_assert(offsetof(AnimClip_t, length) == 0x04);

struct AnimSlot_t {
  /* 0x00 */ u8 unk_0x00[0x0C];
  /* 0x0C */ rex::kernel::be_ptr<AnimClip_t> clip;
};
static_assert(offsetof(AnimSlot_t, clip) == 0x0C);
REX_STATIC_ASSERT_SIZE(AnimSlot_t, 0x10);

// One thread's side of a double buffer. bdDoubleBufferAcquire locks it
// through the vtable of lock and returns the word buffer points at.
struct DoubleBufferSlot_t {
  /* 0x00 */ be_u32 lock;
  /* 0x04 */ be_u32 buffer;
  /* 0x08 */ u8 unk_0x08[0x04];
};
static_assert(offsetof(DoubleBufferSlot_t, buffer) == 0x04);
REX_STATIC_ASSERT_SIZE(DoubleBufferSlot_t, 0x0C);

// The game thread acquires slot 0 and every other thread slot 1.
struct DoubleBuffer_t {
  /* 0x00 */ u8 unk_0x00[0x04];
  /* 0x04 */ DoubleBufferSlot_t slots[2];
  /* 0x1C */ u8 unk_0x1C[0x04];

  // Both slots point at a buffer of at least bytes that resolves.
  bool Resolves(u32 bytes) const;
};
static_assert(offsetof(DoubleBuffer_t, slots) == 0x04);
REX_STATIC_ASSERT_SIZE(DoubleBuffer_t, 0x20);

// The engine takes boneStack, the bone matrix double buffer, by address.
struct VisualObject_t {
  /* 0x0000 */ u8 _pad0000[0x740];
  /* 0x0740 */ be_i32 renderPass;
  /* 0x0744 */ u8 unk_0x744[0x748 - 0x744];
  /* 0x0748 */ be_u32 alphaBlend; // how the model blends with the scene
  /* 0x074C */ be_i32 boneCount;
  /* 0x0750 */ u8 unk_0x750[0x754 - 0x750];
  /* 0x0754 */ be_i32 animLoop;
  /* 0x0758 */ be_i32 animLoopCount;
  /* 0x075C */ u8 unk_0x75C[0x768 - 0x75C];
  /* 0x0768 */ be_f32 animCursor;
  /* 0x076C */ be_f32 animCursorRate;
  /* 0x0770 */ u8 unk_0x770[0x780 - 0x770];
  /* 0x0780 */ rex::kernel::be_ptr<AnimSlot_t> anim;
  /* 0x0784 */ u8 unk_0x784[0x954 - 0x784];
  /* 0x0954 */ be_f32 matrix[16];
  /* 0x0994 */ u8 _pad0994[0xA48 - 0x994];
  /* 0x0A48 */ DoubleBuffer_t boneStack;
  /* 0x0A68 */ u8 unk_0xA68[0xB78 - 0xA68];
  /* 0x0B78 */ be_u32 optModels[2];
  /* 0x0B80 */ u8 unk_0xB80[0xBB8 - 0xB80];
  /* 0x0BB8 */ be_i32 baseTechnique;
  /* 0x0BBC */ be_f32 diffuse[3];
  /* 0x0BC8 */ be_f32 alpha;
  /* 0x0BCC */ u8 unk_0xBCC[0xBDC - 0xBCC];
  /* 0x0BDC */ be_u32 alphaDirty;
  /* 0x0BE0 */ u8 unk_0xBE0[0xD4C - 0xBE0];
  /* 0x0D4C */ be_f32 drawColor[4];
  /* 0x0D5C */ u8 unk_0xD5C[0xD70 - 0xD5C];
  /* 0x0D70 */ be_u32 uvScrollAll;
  /* 0x0D74 */ be_f32 uvScrollOffset[4];
  /* 0x0D84 */ be_f32 uvScrollSpeed[4]; // per tick
  /* 0x0D94 */ u8 unk_0xD94[0xDE8 - 0xD94];
  /* 0x0DE8 */ be_u32 uvAnim; // VisualUVAnimEntry_t array
  /* 0x0DEC */ be_i32 uvAnimCount;
  /* 0x0DF0 */ u8 unk_0xDF0[0x1228 - 0xDF0];
};
static_assert(offsetof(VisualObject_t, renderPass) == 0x740);
static_assert(offsetof(VisualObject_t, alphaBlend) == 0x748);
static_assert(offsetof(VisualObject_t, boneCount) == 0x74C);
static_assert(offsetof(VisualObject_t, animLoop) == 0x754);
static_assert(offsetof(VisualObject_t, animLoopCount) == 0x758);
static_assert(offsetof(VisualObject_t, animCursor) == 0x768);
static_assert(offsetof(VisualObject_t, animCursorRate) == 0x76C);
static_assert(offsetof(VisualObject_t, anim) == 0x780);
static_assert(offsetof(VisualObject_t, matrix) == 0x954);
static_assert(offsetof(VisualObject_t, boneStack) == 0xA48);
static_assert(offsetof(VisualObject_t, optModels) == 0xB78);
static_assert(offsetof(VisualObject_t, baseTechnique) == 0xBB8);
static_assert(offsetof(VisualObject_t, diffuse) == 0xBBC);
static_assert(offsetof(VisualObject_t, alpha) == 0xBC8);
static_assert(offsetof(VisualObject_t, alphaDirty) == 0xBDC);
static_assert(offsetof(VisualObject_t, drawColor) == 0xD4C);
static_assert(offsetof(VisualObject_t, uvScrollAll) == 0xD70);
static_assert(offsetof(VisualObject_t, uvScrollOffset) == 0xD74);
static_assert(offsetof(VisualObject_t, uvScrollSpeed) == 0xD84);
static_assert(offsetof(VisualObject_t, uvAnim) == 0xDE8);
static_assert(offsetof(VisualObject_t, uvAnimCount) == 0xDEC);
REX_STATIC_ASSERT_SIZE(VisualObject_t, 0x1228);

struct VisualUVAnimEntry_t {
  /* 0x00 */ be_i32 patternIndex; // negative for none
  /* 0x04 */ be_i32 materialIndex;
  /* 0x08 */ u8 unk_0x08[0x04];
  /* 0x0C */ be_i32 nodeIndex;
  /* 0x10 */ be_u32 uvconRot; // the offsets follow the angles of a node
  /* 0x14 */ be_u32 scrollEnable;
  /* 0x18 */ be_u32 patternEnable;
  /* 0x1C */ be_f32 offsetU;
  /* 0x20 */ be_f32 offsetV;
  /* 0x24 */ u8 unk_0x24[0x98 - 0x24];
};
static_assert(offsetof(VisualUVAnimEntry_t, patternIndex) == 0x00);
static_assert(offsetof(VisualUVAnimEntry_t, materialIndex) == 0x04);
static_assert(offsetof(VisualUVAnimEntry_t, nodeIndex) == 0x0C);
static_assert(offsetof(VisualUVAnimEntry_t, uvconRot) == 0x10);
static_assert(offsetof(VisualUVAnimEntry_t, scrollEnable) == 0x14);
static_assert(offsetof(VisualUVAnimEntry_t, patternEnable) == 0x18);
static_assert(offsetof(VisualUVAnimEntry_t, offsetU) == 0x1C);
static_assert(offsetof(VisualUVAnimEntry_t, offsetV) == 0x20);
REX_STATIC_ASSERT_SIZE(VisualUVAnimEntry_t, 0x98);

class VisualObject : public Object {
public:
  // The host state of the bone palette interpolation, defined in
  // visual_object.cpp.
  struct HostState;

  VisualObject() = default;
  explicit VisualObject(u32 address) : Object(address) {}

  // The object whose bone double buffer sits at holder.
  static VisualObject FromBoneHolder(u32 holder);

  // Zero when the object does not resolve.
  u32 BoneCount() const;

  // The address of boneStack, which bdDoubleBufferAcquire takes.
  u32 BoneHolder() const;

  // An element of the particle model pool, whose bones are never blended.
  bool InParticleModelPool() const;

  // Notes the color and the texture offsets the object is submitted with. Task
  // draws only, since the render thread reads them without a lock.
  void Sample() const;

  // Puts the noted U (axis 0) or V (axis 1) of the pair at address into offset,
  // blended at the frame's alpha, or as noted when interpolation is off. False
  // when none was noted this tick. The render thread calls it without a lock,
  // since submits only happen while it waits.
  static bool ServeTextureOffset(u32 address, u32 axis, f64 &offset);

  // Red, green, blue and alpha.
  using Color = std::array<f32, 4>;

  // The color to draw with this frame, or nothing when the object's own is
  // right.
  std::optional<Color> ShownColor() const;

  // Starts tracking the bone palette of an object a camera renders. Takes the
  // lock.
  void RegisterBones();

  // The task whose draw is running, or zero. Every object submitted meanwhile
  // is tracked as one of its own. Task draws only.
  static void SetDrawer(u32 task);

  // On a tick the task does not draw its objects, notes the poses the logic
  // gave them, so that the next tick blends from there. Task draws only, takes
  // the lock.
  static void KeepPoses(u32 task);

  // va lies in a bone palette or a blended copy of one.
  static bool OwnsBoneAddress(const FrameInterp::Lock &, u32 va);

  static void PruneBones(const FrameInterp::Lock &);

  // Steps when a stage loads or unloads and when the title unloads. A return to
  // the title screen destroys the Scripts without an unload.
  static u32 StageEpoch();
  static void AdvanceStageEpoch();

  // Clears a table that holds one stage's objects when the epoch differs from
  // seen. Each table belongs to one thread.
  template <class Map> static void ClearOnStageChange(Map &table, u32 &seen) {
    const u32 epoch = StageEpoch();
    if (seen == epoch)
      return;
    seen = epoch;
    table.clear();
  }

  // Before the title launches.
  static void AttachTitle();

  // After the title unloaded. Clears every bone track without touching game
  // memory.
  static void DetachTitle();
};

} // namespace bd::engine
