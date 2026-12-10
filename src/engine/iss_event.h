/**
 * @file    engine/iss_event.h
 * @brief   The engine's issEvent, one compiled .evt scene in playback, and the
 *          up to eight of them live at once.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#pragma once

#include <cstddef>
#include <string>

#include <rex/kernel/types/memory.h>
#include <rex/types.h>

#include "engine/task.h"

namespace bd::engine {

struct IssEvent_t;

struct IssCommonTask_t {
  /* 0x00 */ be_u32 vtable;
  /* 0x04 */ u8 _pad04[0x68 - 0x04];
  /* 0x68 */ be_f32 frame;
  /* 0x6C */ u8 _pad6C[0x70 - 0x6C];
  /* 0x70 */ be_u32 type;
  /* 0x74 */ u8 _pad74[0x7C - 0x74];
  /* 0x7C */ be_u32 loaded;
  /* 0x80 */ rex::kernel::be_ptr<IssEvent_t> event;
  /* 0x84 */ rex::kernel::be_ptr<IssCommonTask_t> next;
};
static_assert(offsetof(IssCommonTask_t, vtable) == 0x00);
static_assert(offsetof(IssCommonTask_t, frame) == 0x68);
static_assert(offsetof(IssCommonTask_t, type) == 0x70);
static_assert(offsetof(IssCommonTask_t, loaded) == 0x7C);
static_assert(offsetof(IssCommonTask_t, event) == 0x80);
static_assert(offsetof(IssCommonTask_t, next) == 0x84);
static_assert(sizeof(IssCommonTask_t) == 0x88);

enum class IssEventState : u32 {
  None = 0,
  Loaded = 1,
  Playing = 2,
};

struct IssFrame_t;

struct IssEvent_t {
  /* 0x000 */ u8 _pad000[0x68];
  /* 0x068 */ be_f32 frame;
  /* 0x06C */ u8 _pad06C[0x88 - 0x6C];
  /* 0x088 */ rex::BE<IssEventState> state;
  /* 0x08C */ u8 _pad08C[0x3AC - 0x8C];
  /* 0x3AC */ be_i32 eventId;
  /* 0x3B0 */ u8 _pad3B0[0x3EC - 0x3B0];
  /* 0x3EC */ be_f32 speed;
  /* 0x3F0 */ rex::kernel::be_ptr<IssCommonTask_t> childList;
  /* 0x3F4 */ rex::kernel::be_ptr<IssFrame_t> issFrame;
  /* 0x3F8 */ u8 _pad3F8[0x468 - 0x3F8];
};
static_assert(offsetof(IssEvent_t, frame) == 0x68);
static_assert(offsetof(IssEvent_t, state) == 0x88);
static_assert(offsetof(IssEvent_t, eventId) == 0x3AC);
static_assert(offsetof(IssEvent_t, speed) == 0x3EC);
static_assert(offsetof(IssEvent_t, childList) == 0x3F0);
static_assert(offsetof(IssEvent_t, issFrame) == 0x3F4);
static_assert(sizeof(IssEvent_t) == 0x468);

struct EvtChara_t {
  /* 0x00 */ be_u32 vtable;
  /* 0x04 */ be_u32 chara;
  /* 0x08 */ be_u32 owns;
  /* 0x0C */ u8 _pad0C[0x04];
};
static_assert(offsetof(EvtChara_t, vtable) == 0x00);
static_assert(offsetof(EvtChara_t, chara) == 0x04);
static_assert(offsetof(EvtChara_t, owns) == 0x08);
static_assert(sizeof(EvtChara_t) == 0x10);

struct IssActor_t {
  /* 0x000 */ u8 _pad000[0x88];
  /* 0x088 */ be_u32 borrowedTask;
  /* 0x08C */ be_u32 fieldTask;
  /* 0x090 */ be_u32 evtChara;
  /* 0x094 */ be_u32 visualObject;
  /* 0x098 */ u8 _pad098[0x04];
  /* 0x09C */ char modelName[0x10];
  /* 0x0AC */ u8 _pad0AC[0x84];
  /* 0x130 */ u8 _pad130[0x150 - 0x130];
  /* 0x150 */ be_u32 hidePending;
  /* 0x154 */ u8 _pad154[0x238 - 0x154];
  /* 0x238 */ be_f32 motionCursor;
  /* 0x23C */ be_f32 motionEnd;
  /* 0x240 */ u8 _pad240[0x2CC - 0x240];
  /* 0x2CC */ be_u32 guided;
  /* 0x2D0 */ u8 _pad2D0[0x570 - 0x2D0];
};
static_assert(offsetof(IssActor_t, borrowedTask) == 0x88);
static_assert(offsetof(IssActor_t, fieldTask) == 0x8C);
static_assert(offsetof(IssActor_t, evtChara) == 0x90);
static_assert(offsetof(IssActor_t, visualObject) == 0x94);
static_assert(offsetof(IssActor_t, modelName) == 0x9C);
static_assert(offsetof(IssActor_t, hidePending) == 0x150);
static_assert(offsetof(IssActor_t, motionCursor) == 0x238);
static_assert(offsetof(IssActor_t, motionEnd) == 0x23C);
static_assert(offsetof(IssActor_t, guided) == 0x2CC);
static_assert(sizeof(IssActor_t) == 0x570);

class IssEvent : public Task {
public:
  IssEvent() = default;
  explicit IssEvent(u32 address) : Task(address) {}

  // A pack event and a viewEvent can overlap.
  static size_t LiveCount();

  // The live events in slot order. Empty past LiveCount().
  static IssEvent LiveAt(size_t i);

  static bool AnyPlaying();

  // After the title unloaded. Clears the live events and the pending event
  // ids without touching game memory.
  static void ResetHostState();

  i32 EventId() const; // eventNumber * 100 + sceneNumber, -1 when empty
  i32 EventNumber() const;
  i32 SceneNumber() const;
  std::string Prefix() const; // "ev" or "sv", empty when unknown

  bool Playing() const;
};

} // namespace bd::engine
