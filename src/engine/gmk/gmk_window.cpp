/**
 * @file    engine/gmk/gmk_window.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "engine/gmk/gmk_window.h"

#include <utility>

#include <rex/ppc/hook.h>
#include <rex/ppc/midasm.h>

#include "core/mem.h"
#include "engine/events.h"
#include "engine/game/game.h"
#include "engine/script/message_record.h"
#include "engine/script/script.h"
#include "engine/script/script_man_task.h"
#include "engine/state_layout.h"

REX_IMPORT(__imp__Gmk__GmkWindow__Create, CreateGmkWindow, u32(u32));

namespace bd::engine {

namespace {

constexpr u32 kItemMessageId = 11;
constexpr u32 kKindMessage = 0;
constexpr u32 kKindItem = 0;
constexpr u32 kStateDone = 100;

struct GmkWindow_t {
  /* 0x00 */ u8 _pad00[0x68];
  /* 0x68 */ be_u32 ask;
  /* 0x6C */ be_u32 state;
  /* 0x70 */ be_i32 timer;
  /* 0x74 */ be_u32 mode;
  /* 0x78 */ be_u32 kind;
  /* 0x7C */ be_u32 id;
  /* 0x80 */ be_u32 value;
  /* 0x84 */ be_u32 choiceWindow;
  /* 0x88 */ be_u32 messageWindow;
  /* 0x8C */ be_i32 result;
  /* 0x90 */ be_u32 inputHeld;
  /* 0x94 */ u8 _pad94[0x98 - 0x94];
};
static_assert(offsetof(GmkWindow_t, ask) == 0x68);
static_assert(offsetof(GmkWindow_t, state) == 0x6C);
static_assert(offsetof(GmkWindow_t, mode) == 0x74);
static_assert(offsetof(GmkWindow_t, kind) == 0x78);
static_assert(offsetof(GmkWindow_t, id) == 0x7C);
static_assert(offsetof(GmkWindow_t, value) == 0x80);
static_assert(offsetof(GmkWindow_t, messageWindow) == 0x88);
static_assert(offsetof(GmkWindow_t, result) == 0x8C);
REX_STATIC_ASSERT_SIZE(GmkWindow_t, 0x98);

void SetBusy(bool busy) {
  if (auto *flag = addr::kGmkWindowBusy.TryGetHost())
    *flag = busy ? 1u : 0u;
}

} // namespace

GmkWindow &GmkWindow::Get() {
  static GmkWindow window;
  return window;
}

void GmkWindow::Init() {
  Events::Subscribe<PreMapUnloaded>(
      [](const PreMapUnloaded &) { GmkWindow::Get().Clear(); });
}

bool GmkWindow::ShowText(std::u16string page) {
  if (waiting_.size() >= kMaxWaiting)
    return false;
  waiting_.push_back({.page = std::move(page)});
  return true;
}

bool GmkWindow::ShowItem(u32 item, u32 count) {
  if (waiting_.size() >= kMaxWaiting)
    return false;
  waiting_.push_back({.item = item, .count = count});
  return true;
}

void GmkWindow::SetAskedItem(u32 window, u32 item, u32 count) {
  auto *self = mem::try_at<GmkWindow_t>(window);
  if (!self || !self->ask || self->kind != kKindItem)
    return;
  self->id = item;
  self->value = count;
}

void GmkWindow::Step() {
  if (open_) {
    const auto *window = mem::try_at<const GmkWindow_t>(live_.Address());
    if (window && window->state != kStateDone)
      return;
    Finish();
  }
  if (waiting_.empty() || !ScriptManTask::IsFieldFree())
    return;
  const Message message = std::move(waiting_.front());
  waiting_.pop_front();
  Open(message);
}

void GmkWindow::Clear() {
  waiting_.clear();
  const auto *window = mem::try_at<const GmkWindow_t>(live_.Address());
  if (open_ && (!window || window->state == 0))
    Finish();
}

void GmkWindow::Reset() {
  waiting_.clear();
  live_.Reset();
  record_ = 0;
  open_ = false;
}

bool GmkWindow::Open(const Message &message) {
  const ScriptManTask manager = Game::Get().ScriptManTask();
  if (!manager)
    return false;
  u32 record = 0;
  if (message.page) {
    record = MessageRecord::Write(kTextId, *message.page);
    if (!record)
      return false;
  }
  const u32 address = CreateGmkWindow(manager.Address());
  auto *window = mem::try_at<GmkWindow_t>(address);
  if (!window) {
    if (record)
      mem::SystemFree(record);
    return false;
  }
  window->ask = 0;
  window->kind = kKindMessage;
  if (message.page) {
    window->id = kTextId;
    window->value = 0;
    window->mode = 0;
  } else {
    window->id = kItemMessageId;
    window->value = message.item;
    window->mode = message.count;
  }
  live_ = Task(address);
  record_ = record;
  open_ = true;
  SetBusy(true);
  return true;
}

void GmkWindow::Finish() {
  if (live_)
    live_.Kill();
  live_.Reset();
  if (record_)
    mem::SystemFree(record_);
  record_ = 0;
  open_ = false;
  SetBusy(false);
}

} // namespace bd::engine

// Gmk__GmkWindow__ShowMessage finds message r4 of the system list in r5.
REX_MIDASM_HOOK(bdGmkWindowRecordHook, (u32 id, PPCRegister &record)) {
  const u32 held = bd::engine::GmkWindow::Get().Record();
  if (id == bd::engine::GmkWindow::kTextId && held)
    record.u32 = held;
}
REX_MIDASM_AT(bdGmkWindowRecordHook, kbdGmkWindowRecordHook, before, r4, r5);
