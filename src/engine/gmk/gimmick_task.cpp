/**
 * @file    engine/gmk/gimmick_task.cpp
 * @brief   Position, yaw and visibility of a gimmick's parts, read off its
 *          instance and set through the engine's own setters.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "engine/gmk/gimmick_task.h"

#include <optional>

#include <rex/ppc/hook.h>
#include <rex/ppc/image.h>

#include "core/mem.h"
#include "reblue_addresses.h"

// Both take the gimmick instance, three floats and a part index, where an
// index below zero means every part.
REX_IMPORT(__imp__Gimmick__SetPosition, GmkSetPosition,
           void(u32, f64, f64, f64, u32));
REX_IMPORT(__imp__Gimmick__SetRotation, GmkSetRotation,
           void(u32, f64, f64, f64, u32));
// Slot 10 of the shared base, taking the visible word and a part index.
REX_IMPORT(__imp__Gimmick__SetVisibility, GmkSetVisibility,
           void(u32, u32, u32));

namespace bd::engine {

namespace addr {
REX_GUEST_GLOBAL(be_u32, kGimmickManTask, 0x82DC9A48);
} // namespace addr

namespace {

constexpr u32 kAllParts = 0xFFFFFFFF;
constexpr u32 kMaxGimmicks = 4096;

u32 InstanceOf(const GimmickTask_t *task) {
  return task ? static_cast<u32>(task->instance) : 0;
}

} // namespace

bool GimmickTask::HasInstance() const {
  return Instance() != 0;
}

u32 GimmickTask::Instance() const {
  return InstanceOf(Self<GimmickTask_t>());
}

std::optional<Vec3> GimmickTask::Position() const {
  const auto *instance =
      mem::try_at<const Gimmick_t>(InstanceOf(Self<GimmickTask_t>()));
  if (!instance || static_cast<i32>(instance->partCount) <= 0)
    return std::nullopt;
  const auto *part =
      mem::try_at<const GimmickPart_t>(static_cast<u32>(instance->partsBegin));
  if (!part)
    return std::nullopt;
  return Vec3{static_cast<f32>(part->position[0]),
               static_cast<f32>(part->position[1]),
               static_cast<f32>(part->position[2])};
}

std::optional<f32> GimmickTask::Yaw() const {
  const auto *instance =
      mem::try_at<const Gimmick_t>(InstanceOf(Self<GimmickTask_t>()));
  if (!instance || static_cast<i32>(instance->partCount) <= 0)
    return std::nullopt;
  const auto *part =
      mem::try_at<const GimmickPart_t>(static_cast<u32>(instance->partsBegin));
  if (!part)
    return std::nullopt;
  return static_cast<f32>(part->rotation[1]);
}

bool GimmickTask::SetPosition(const Vec3 &position) {
  const u32 instance = InstanceOf(Self<GimmickTask_t>());
  if (!instance)
    return false;
  GmkSetPosition(instance, position[0], position[1], position[2], kAllParts);
  return true;
}

u32 GimmickTask::Visible() const {
  const auto *instance =
      mem::try_at<const Gimmick_t>(InstanceOf(Self<GimmickTask_t>()));
  return instance ? static_cast<u32>(instance->visible) : 0;
}

bool GimmickTask::SetVisible(u32 visible) {
  const u32 address = InstanceOf(Self<GimmickTask_t>());
  const auto *instance = mem::try_at<const Gimmick_t>(address);
  if (!instance)
    return false;
  const auto *vtable =
      mem::try_at<const GimmickVtbl_t>(static_cast<u32>(instance->vtable));
  if (!vtable || static_cast<u32>(vtable->setVisibility) !=
                     rex::ppc::AddressOf(kGimmickBaseSetVisibility))
    return false;
  GmkSetVisibility(address, visible, kAllParts);
  return true;
}

bool GimmickTask::SetYaw(f32 radians) {
  const u32 instance = InstanceOf(Self<GimmickTask_t>());
  if (!instance)
    return false;
  GmkSetRotation(instance, 0.0, radians, 0.0, kAllParts);
  return true;
}

GimmickManTask GimmickManTask::Get() {
  return GimmickManTask(mem::global_load(addr::kGimmickManTask));
}

std::vector<GimmickTask> GimmickManTask::Gimmicks() const {
  std::vector<GimmickTask> out;
  const auto *self = Self<GimmickManTask_t>();
  u32 at = self ? static_cast<u32>(self->firstGimmick) : 0;
  for (u32 n = 0; at && n < kMaxGimmicks; ++n) {
    const auto *node = mem::try_at<const GimmickTask_t>(at);
    if (!node)
      break;
    if (const GimmickTask task(at); task)
      out.push_back(task);
    at = node->nextInMan;
  }
  return out;
}

} // namespace bd::engine
