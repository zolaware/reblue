/**
 * @file    engine/task.h
 * @brief   The engine's Task, root of every task subclass reblue touches.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#pragma once

#include <cstddef>

#include <rex/types.h>

#include "engine/list.h"
#include "engine/object.h"

namespace bd::engine {

// TaskBase and Task in one layout. destroyFlag is what Kill sets beside the
// dead sentinel.
struct Task_t {
  /* 0x000 */ be_u32 vtable;
  /* 0x004 */ u8 _pad004[0x04];
  /* 0x008 */ be_u64 magic;
  /* 0x010 */ be_u64 taskUID;
  /* 0x018 */ char name[0x20];
  /* 0x038 */ be_u32 firstChild;
  /* 0x03C */ be_u32 nextSibling;
  /* 0x040 */ be_u32 parent;
  /* 0x044 */ be_u32 root;
  /* 0x048 */ be_u32 notifyParent;
  /* 0x04C */ u8 _pad04C[0x04];
  /* 0x050 */ be_u64 notifyParentUID;
  /* 0x058 */ be_u32 flags;
  /* 0x05C */ be_u32 count;
  /* 0x060 */ be_u32 destroyFlag;
  /* 0x064 */ be_u32 destroyFn;
};
static_assert(offsetof(Task_t, vtable) == 0x000);
static_assert(offsetof(Task_t, taskUID) == 0x010);
static_assert(offsetof(Task_t, name) == 0x018);
static_assert(offsetof(Task_t, firstChild) == 0x038);
static_assert(offsetof(Task_t, nextSibling) == 0x03C);
static_assert(offsetof(Task_t, parent) == 0x040);
static_assert(offsetof(Task_t, root) == 0x044);
static_assert(offsetof(Task_t, notifyParent) == 0x048);
static_assert(offsetof(Task_t, notifyParentUID) == 0x050);
static_assert(offsetof(Task_t, flags) == 0x058);
static_assert(offsetof(Task_t, count) == 0x05C);
static_assert(offsetof(Task_t, destroyFlag) == 0x060);
static_assert(offsetof(Task_t, destroyFn) == 0x064);
REX_STATIC_ASSERT_SIZE(Task_t, 0x68);

// Task_vtbl, with the TaskBase destructor in the first slot.
struct TaskVtbl_t {
  /* 0x00 */ be_u32 dtor;
  /* 0x04 */ be_u32 init;
  /* 0x08 */ be_u32 update;
  /* 0x0C */ be_u32 draw;
  /* 0x10 */ be_u32 onChildComplete;
};
static_assert(offsetof(TaskVtbl_t, update) == 0x08);
REX_STATIC_ASSERT_SIZE(TaskVtbl_t, 0x14);

// The address alone is not an identity: the heap hands a freed task's address
// straight to the next allocation, and the task that sits there is mapped,
// live and correctly flagged. Only the UID tells them apart, so a Task
// captures it at construction and every accessor checks it.
class Task : public Object {
public:
  Task() = default;
  explicit Task(u32 address);

  u64 UID() const;
  u32 Vtable() const;
  u32 Flags() const;
  bool IsDead() const;
  void Kill();

  // Sets or clears bits of the flags word, false when the task is gone.
  bool SetFlag(u32 bits, bool on);

  Task Parent() const;
  Task FirstChild() const;
  Task NextSibling() const;
  List<Task> Children() const;

  Task NotifyParent() const;
  u64 NotifyParentUID() const;
  void SetNotifyParent(const Task &parent);

  // Same address and still the same object, which a bare == misses.
  bool Is(u32 address) const;

  // Rebinds and reports whether the object changed, a recycled address
  // included.
  bool Rebind(u32 address);
  void Reset();

protected:
  bool Live() const override;

private:
  u64 uid_ = 0;
};

inline constexpr u32 kTaskDeadSentinel = 0xDEAD0000;

// A task with this bit and its whole subtree are skipped by the update walk
// and the draw walk.
inline constexpr u32 kTaskFlagHidden = 4;

// Set once the task's own Init (vtable slot 1) has returned nonzero.
inline constexpr u32 kTaskFlagInitialized = 2;

// The update walk runs the Init of a task with this bit and skips its update.
inline constexpr u32 kTaskFlagSuspended = 1;

} // namespace bd::engine
