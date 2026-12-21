/**
 * @file    engine/gmk/gimmick_task.h
 * @brief   The engine's GimmickTask, the link task a scene entry of type Link
 *          builds, and the gimmick instance it holds.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <cstddef>
#include <optional>
#include <vector>

#include <rex/types.h>

#include "engine/object.h"
#include "engine/task.h"

namespace bd::engine {

struct GimmickTask_t {
  /* 0x00 */ Task_t base;
  /* 0x68 */ u8 unk_0x68[0x14];
  /* 0x7C */ be_u32 nextInMan;
  /* 0x80 */ be_u32 instance;
};
static_assert(offsetof(GimmickTask_t, nextInMan) == 0x7C);
static_assert(offsetof(GimmickTask_t, instance) == 0x80);

struct GimmickManTask_t {
  /* 0x00 */ Task_t base;
  /* 0x68 */ u8 unk_0x68[0x04];
  /* 0x6C */ be_u32 firstGimmick;
};
static_assert(offsetof(GimmickManTask_t, firstGimmick) == 0x6C);

struct GimmickPart_t {
  /* 0x00 */ u8 _pad00[0x08];
  /* 0x08 */ be_f32 position[3];
  /* 0x14 */ be_f32 rotation[3];
  /* 0x20 */ u8 _pad20[0x78 - 0x20];
};
REX_STATIC_ASSERT_SIZE(GimmickPart_t, 0x78);
static_assert(offsetof(GimmickPart_t, position) == 0x08);
static_assert(offsetof(GimmickPart_t, rotation) == 0x14);

// Gimmick_vtbl, the shared base every gimmick class starts its table with.
struct GimmickVtbl_t {
  /* 0x00 */ be_u32 dtor;
  /* 0x04 */ be_u32 actModelPathBuild;
  /* 0x08 */ be_u32 modelPathResolve;
  /* 0x0C */ be_u32 init;
  /* 0x10 */ be_u32 loadModel;
  /* 0x14 */ be_u32 loadEffect;
  /* 0x18 */ be_u32 updateModels;
  /* 0x1C */ be_u32 updateAnimation;
  /* 0x20 */ be_u32 draw;
  /* 0x24 */ be_u32 unk_0x24;
  /* 0x28 */ be_u32 setVisibility;
};
static_assert(offsetof(GimmickVtbl_t, setVisibility) == 0x28);
REX_STATIC_ASSERT_SIZE(GimmickVtbl_t, 0x2C);

struct Gimmick_t {
  /* 0x000 */ be_u32 vtable;
  /* 0x004 */ be_i32 loadState;
  /* 0x008 */ be_i32 parseState;
  /* 0x00C */ be_i32 rotationOrder;
  /* 0x010 */ be_i32 partCount;
  /* 0x014 */ be_u32 partsAllocator;
  /* 0x018 */ be_u32 partsBegin;
  /* 0x01C */ be_u32 partsEnd;
  /* 0x020 */ be_u32 partsCapacityEnd;
  /* 0x024 */ be_i32 effFileCount;
  /* 0x028 */ be_i32 efpFileCount;
  /* 0x02C */ be_u32 effFiles[4];
  /* 0x03C */ be_u32 efpFiles[4];
  /* 0x04C */ u8 gml[0x784 - 0x04C];
  /* 0x784 */ be_u32 visible;
};
static_assert(offsetof(Gimmick_t, loadState) == 0x04);
static_assert(offsetof(Gimmick_t, parseState) == 0x08);
static_assert(offsetof(Gimmick_t, rotationOrder) == 0x0C);
static_assert(offsetof(Gimmick_t, partCount) == 0x10);
static_assert(offsetof(Gimmick_t, partsAllocator) == 0x14);
static_assert(offsetof(Gimmick_t, partsBegin) == 0x18);
static_assert(offsetof(Gimmick_t, partsEnd) == 0x1C);
static_assert(offsetof(Gimmick_t, partsCapacityEnd) == 0x20);
static_assert(offsetof(Gimmick_t, effFileCount) == 0x24);
static_assert(offsetof(Gimmick_t, efpFileCount) == 0x28);
static_assert(offsetof(Gimmick_t, effFiles) == 0x2C);
static_assert(offsetof(Gimmick_t, efpFiles) == 0x3C);
static_assert(offsetof(Gimmick_t, gml) == 0x4C);
static_assert(offsetof(Gimmick_t, visible) == 0x784);
REX_STATIC_ASSERT_SIZE(Gimmick_t, 0x788);

// A treasure chest is one. Its gimmick instance, a list of parts, is zero
// until the model is built. Every method refuses and reads a fallback until
// then.
class GimmickTask : public Task {
public:
  GimmickTask() = default;
  explicit GimmickTask(u32 address) : Task(address) {}

  bool HasInstance() const;
  u32 Instance() const;

  // Where the first part sits.
  std::optional<Vec3> Position() const;

  std::optional<f32> Yaw() const;

  // Moves every part.
  bool SetPosition(const Vec3 &position);
  bool SetYaw(f32 radians);

  // The instance's visible word. The engine's inactive refresh clears it and
  // every part's own, and nothing sets them again until an active refresh.
  u32 Visible() const;

  // Runs the instance's own visibility setter over every part. Refuses an
  // instance whose class does not use the shared setter.
  bool SetVisible(u32 visible);
};

class GimmickManTask : public Task {
public:
  GimmickManTask() = default;
  explicit GimmickManTask(u32 address) : Task(address) {}

  static GimmickManTask Get();

  // The live gimmick tasks, newest first.
  std::vector<GimmickTask> Gimmicks() const;
};

} // namespace bd::engine
