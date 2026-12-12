/**
 * @file    engine/task.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#include "engine/task.h"

#include <cstddef>

namespace bd::engine {

namespace {

// An address whose flags field no longer resolves counts as dead: a zero
// fallback would otherwise read back as a live task carrying no sentinel.
bool DeadAt(u32 address) {
  if (!address)
    return true;
  const auto *task = mem::try_at<const Task_t>(address);
  return !task || (static_cast<u32>(task->flags) & kTaskDeadSentinel) ==
                      kTaskDeadSentinel;
}

u64 UIDAt(u32 address) {
  const auto *task = mem::try_at<const Task_t>(address);
  return task ? static_cast<u64>(task->taskUID) : 0;
}

} // namespace

Task::Task(u32 address) : Object(address), uid_(UIDAt(address)) {}

bool Task::Live() const {
  return !DeadAt(address_) && UIDAt(address_) == uid_;
}

u64 Task::UID() const { return uid_; }

u32 Task::Vtable() const {
  const auto *self = Self<Task_t>();
  return self ? static_cast<u32>(self->vtable) : 0;
}

u32 Task::Flags() const {
  const auto *self = Self<Task_t>();
  return self ? static_cast<u32>(self->flags) : 0;
}

bool Task::IsDead() const { return !Live(); }

void Task::Kill() {
  auto *task = Self<Task_t>();
  if (!task)
    return;
  task->destroyFlag = 1u;
  task->flags = static_cast<u32>(task->flags) | kTaskDeadSentinel;
}

bool Task::SetFlag(u32 bits, bool on) {
  auto *task = Self<Task_t>();
  if (!task)
    return false;
  const u32 flags = task->flags;
  task->flags = on ? (flags | bits) : (flags & ~bits);
  return true;
}

Task Task::Parent() const {
  const auto *self = Self<Task_t>();
  return Task(self ? static_cast<u32>(self->parent) : 0);
}

Task Task::FirstChild() const {
  const auto *self = Self<Task_t>();
  return Task(self ? static_cast<u32>(self->firstChild) : 0);
}

Task Task::NextSibling() const {
  const auto *self = Self<Task_t>();
  return Task(self ? static_cast<u32>(self->nextSibling) : 0);
}

List<Task> Task::Children() const {
  const auto *self = Self<Task_t>();
  return List<Task>(self ? static_cast<u32>(self->firstChild) : 0,
                    offsetof(Task_t, nextSibling));
}

Task Task::NotifyParent() const {
  const auto *self = Self<Task_t>();
  return Task(self ? static_cast<u32>(self->notifyParent) : 0);
}

u64 Task::NotifyParentUID() const {
  const auto *self = Self<Task_t>();
  return self ? static_cast<u64>(self->notifyParentUID) : 0;
}

void Task::SetNotifyParent(const Task &parent) {
  auto *self = Self<Task_t>();
  if (!self)
    return;
  self->notifyParent = parent.Address();
  self->notifyParentUID = parent.UID();
}

bool Task::Is(u32 address) const { return address_ == address && Live(); }

bool Task::Rebind(u32 address) {
  if (Is(address))
    return false;
  *this = Task(address);
  return true;
}

void Task::Reset() { *this = Task(); }

} // namespace bd::engine
