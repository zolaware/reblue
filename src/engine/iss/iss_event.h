/**
 * @file    engine/iss/iss_event.h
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

#include "engine/graphics/field_camera.h"
#include "engine/task.h"

namespace bd::engine {

struct IssEvent_t;

struct IssCommonTask_t {
  /* 0x00 */ Task_t base;
  /* 0x68 */ be_f32 frame;
  /* 0x6C */ u8 unk_0x6C[0x70 - 0x6C];
  /* 0x70 */ be_u32 type;
  /* 0x74 */ u8 unk_0x74[0x7C - 0x74];
  /* 0x7C */ be_u32 loaded;
  /* 0x80 */ rex::kernel::be_ptr<IssEvent_t> event;
  /* 0x84 */ rex::kernel::be_ptr<IssCommonTask_t> next;
};
static_assert(offsetof(IssCommonTask_t, frame) == 0x68);
static_assert(offsetof(IssCommonTask_t, type) == 0x70);
static_assert(offsetof(IssCommonTask_t, loaded) == 0x7C);
static_assert(offsetof(IssCommonTask_t, event) == 0x80);
static_assert(offsetof(IssCommonTask_t, next) == 0x84);
REX_STATIC_ASSERT_SIZE(IssCommonTask_t, 0x88);

enum class IssEventState : u32 {
  None = 0,
  Loaded = 1,
  Playing = 2,
};

struct IssFrame_t;

struct IssEvent_t {
  /* 0x000 */ IssCommonTask_t base;
  /* 0x088 */ rex::BE<IssEventState> state;
  /* 0x08C */ u8 unk_0x08C[0x3AC - 0x8C];
  /* 0x3AC */ be_i32 eventId;
  /* 0x3B0 */ u8 unk_0x3B0[0x3EC - 0x3B0];
  /* 0x3EC */ be_f32 speed;
  /* 0x3F0 */ rex::kernel::be_ptr<IssCommonTask_t> childList;
  /* 0x3F4 */ rex::kernel::be_ptr<IssFrame_t> issFrame;
  /* 0x3F8 */ u8 unk_0x3F8[0x468 - 0x3F8];
};
static_assert(offsetof(IssEvent_t, state) == 0x88);
static_assert(offsetof(IssEvent_t, eventId) == 0x3AC);
static_assert(offsetof(IssEvent_t, speed) == 0x3EC);
static_assert(offsetof(IssEvent_t, childList) == 0x3F0);
static_assert(offsetof(IssEvent_t, issFrame) == 0x3F4);
REX_STATIC_ASSERT_SIZE(IssEvent_t, 0x468);

struct EvtChara_t {
  /* 0x00 */ be_u32 vtable;
  /* 0x04 */ be_u32 chara;
  /* 0x08 */ be_u32 owns;
  /* 0x0C */ u8 _pad0C[0x04];
};
static_assert(offsetof(EvtChara_t, vtable) == 0x00);
static_assert(offsetof(EvtChara_t, chara) == 0x04);
static_assert(offsetof(EvtChara_t, owns) == 0x08);
REX_STATIC_ASSERT_SIZE(EvtChara_t, 0x10);

struct IssActor_t {
  /* 0x000 */ IssCommonTask_t base;
  /* 0x088 */ be_u32 borrowedTask;
  /* 0x08C */ be_u32 fieldTask;
  /* 0x090 */ be_u32 evtChara;
  /* 0x094 */ be_u32 visualObject;
  /* 0x098 */ be_u32 invalidatePending;
  /* 0x09C */ char modelName[0x10];
  /* 0x0AC */ u8 unk_0x0AC[0x14C - 0xAC];
  /* 0x14C */ be_u32 visible;
  /* 0x150 */ be_u32 hidePending;
  /* 0x154 */ u8 unk_0x154[0x238 - 0x154];
  /* 0x238 */ be_f32 motionCursor;
  /* 0x23C */ be_f32 motionEnd;
  /* 0x240 */ u8 unk_0x240[0x2CC - 0x240];
  /* 0x2CC */ be_u32 guided;
  /* 0x2D0 */ u8 unk_0x2D0[0x570 - 0x2D0];
};
static_assert(offsetof(IssActor_t, borrowedTask) == 0x88);
static_assert(offsetof(IssActor_t, fieldTask) == 0x8C);
static_assert(offsetof(IssActor_t, evtChara) == 0x90);
static_assert(offsetof(IssActor_t, visualObject) == 0x94);
static_assert(offsetof(IssActor_t, invalidatePending) == 0x98);
static_assert(offsetof(IssActor_t, modelName) == 0x9C);
static_assert(offsetof(IssActor_t, visible) == 0x14C);
static_assert(offsetof(IssActor_t, hidePending) == 0x150);
static_assert(offsetof(IssActor_t, motionCursor) == 0x238);
static_assert(offsetof(IssActor_t, motionEnd) == 0x23C);
static_assert(offsetof(IssActor_t, guided) == 0x2CC);
REX_STATIC_ASSERT_SIZE(IssActor_t, 0x570);

struct IssObject_t {
  /* 0x000 */ IssCommonTask_t base;
  /* 0x088 */ be_u32 visualObject;
  /* 0x08C */ u8 modelLoad[0x7C8 - 0x8C];
  /* 0x7C8 */ u8 unk_0x7C8[0x7D0 - 0x7C8];
  /* 0x7D0 */ u8 isItem;
  /* 0x7D1 */ u8 itemPacked;
  /* 0x7D2 */ char eventDir[0x8D6 - 0x7D2];
  /* 0x8D6 */ char modelPath[0x9DC - 0x8D6];
  /* 0x9DC */ be_u32 track;
  /* 0x9E0 */ be_u32 visible;
  /* 0x9E4 */ be_u32 hidePending;
  /* 0x9E8 */ be_f32 pos[3];
  /* 0x9F4 */ be_f32 rot[3];
  /* 0xA00 */ be_f32 scale[3];
  /* 0xA0C */ be_f32 color[4];
  /* 0xA1C */ u8 unk_0xA1C[0xA5C - 0xA1C];
  /* 0xA5C */ be_f32 motionCursor;
  /* 0xA60 */ be_f32 motionEnd;
  /* 0xA64 */ be_f32 posCursor;
  /* 0xA68 */ be_f32 posDuration;
  /* 0xA6C */ be_f32 posFrom[3];
  /* 0xA78 */ be_f32 posTo[3];
  /* 0xA84 */ be_f32 rotCursor;
  /* 0xA88 */ be_f32 rotDuration;
  /* 0xA8C */ be_f32 rotFrom[3];
  /* 0xA98 */ be_f32 rotTo[3];
  /* 0xAA4 */ be_f32 scaleCursor;
  /* 0xAA8 */ be_f32 scaleDuration;
  /* 0xAAC */ be_f32 scaleFrom[3];
  /* 0xAB8 */ be_f32 scaleTo[3];
  /* 0xAC4 */ be_f32 colorCursor;
  /* 0xAC8 */ be_f32 colorDuration;
  /* 0xACC */ be_f32 colorFrom[4];
  /* 0xADC */ be_f32 colorTo[4];
  /* 0xAEC */ be_u32 guideActive;
  /* 0xAF0 */ be_u32 guide;
  /* 0xAF4 */ be_u32 moveActive;
  /* 0xAF8 */ be_u32 move;
  /* 0xAFC */ be_f32 attachCursor;
  /* 0xB00 */ be_f32 attachDuration;
  /* 0xB04 */ be_u32 attachActorName;
  /* 0xB08 */ be_u32 attachBoneName;
  /* 0xB0C */ be_u32 attachFlags;
  /* 0xB10 */ be_u32 attachRotateOffset;
  /* 0xB14 */ be_f32 attachPosOffset[3];
  /* 0xB20 */ be_f32 attachRotOffset[3];
  /* 0xB2C */ u8 unk_0xB2C[0xB38 - 0xB2C];
  /* 0xB38 */ be_f32 materialCursor;
  /* 0xB3C */ be_f32 materialDuration;
  /* 0xB40 */ be_f32 materialFrom[16];
  /* 0xB80 */ be_f32 materialTo[16];
  /* 0xBC0 */ be_f32 baseColor[4];
  /* 0xBD0 */ u8 unk_0xBD0[0xBD4 - 0xBD0];
  /* 0xBD4 */ be_f32 initPos[3];
  /* 0xBE0 */ be_f32 initPosTarget[3];
  /* 0xBEC */ be_f32 initRot[3];
  /* 0xBF8 */ be_f32 initRotTarget[3];
  /* 0xC04 */ be_f32 initDuration;
  /* 0xC08 */ be_f32 initCursor;
  /* 0xC0C */ be_u32 initVisible;
  /* 0xC10 */ be_f32 initPosCursor;
  /* 0xC14 */ be_f32 initPosDuration;
  /* 0xC18 */ be_f32 initPosFrom[3];
  /* 0xC24 */ be_f32 initPosTo[3];
  /* 0xC30 */ be_f32 initRotCursor;
  /* 0xC34 */ be_f32 initRotDuration;
  /* 0xC38 */ be_f32 initRotFrom[3];
  /* 0xC44 */ be_f32 initRotTo[3];
  /* 0xC50 */ be_u32 itemPackRequest;
  /* 0xC54 */ be_i32 itemPackSlot;
  /* 0xC58 */ be_u32 itemPackHandle;
  /* 0xC5C */ u8 unk_0xC5C[0xC60 - 0xC5C];
};
static_assert(offsetof(IssObject_t, visualObject) == 0x88);
static_assert(offsetof(IssObject_t, isItem) == 0x7D0);
static_assert(offsetof(IssObject_t, eventDir) == 0x7D2);
static_assert(offsetof(IssObject_t, modelPath) == 0x8D6);
static_assert(offsetof(IssObject_t, track) == 0x9DC);
static_assert(offsetof(IssObject_t, visible) == 0x9E0);
static_assert(offsetof(IssObject_t, hidePending) == 0x9E4);
static_assert(offsetof(IssObject_t, pos) == 0x9E8);
static_assert(offsetof(IssObject_t, color) == 0xA0C);
static_assert(offsetof(IssObject_t, motionCursor) == 0xA5C);
static_assert(offsetof(IssObject_t, motionEnd) == 0xA60);
static_assert(offsetof(IssObject_t, posCursor) == 0xA64);
static_assert(offsetof(IssObject_t, rotCursor) == 0xA84);
static_assert(offsetof(IssObject_t, scaleCursor) == 0xAA4);
static_assert(offsetof(IssObject_t, colorCursor) == 0xAC4);
static_assert(offsetof(IssObject_t, guideActive) == 0xAEC);
static_assert(offsetof(IssObject_t, move) == 0xAF8);
static_assert(offsetof(IssObject_t, attachCursor) == 0xAFC);
static_assert(offsetof(IssObject_t, attachActorName) == 0xB04);
static_assert(offsetof(IssObject_t, attachBoneName) == 0xB08);
static_assert(offsetof(IssObject_t, attachPosOffset) == 0xB14);
static_assert(offsetof(IssObject_t, attachRotOffset) == 0xB20);
static_assert(offsetof(IssObject_t, materialCursor) == 0xB38);
static_assert(offsetof(IssObject_t, materialFrom) == 0xB40);
static_assert(offsetof(IssObject_t, materialTo) == 0xB80);
static_assert(offsetof(IssObject_t, baseColor) == 0xBC0);
static_assert(offsetof(IssObject_t, initPos) == 0xBD4);
static_assert(offsetof(IssObject_t, initDuration) == 0xC04);
static_assert(offsetof(IssObject_t, initPosCursor) == 0xC10);
static_assert(offsetof(IssObject_t, initRotCursor) == 0xC30);
static_assert(offsetof(IssObject_t, itemPackRequest) == 0xC50);
REX_STATIC_ASSERT_SIZE(IssObject_t, 0xC60);

struct IssMap_t {
  /* 0x000 */ IssCommonTask_t base;
  /* 0x088 */ u8 unk_0x088[0x90 - 0x88];
  /* 0x090 */ be_u32 map;
  /* 0x094 */ u8 unk_0x094[0x2F8 - 0x94];
};
static_assert(offsetof(IssMap_t, map) == 0x90);
REX_STATIC_ASSERT_SIZE(IssMap_t, 0x2F8);

inline constexpr int kIssCameraKeyFloats = 16;

// current holds the leading floats of the issCameraKey the path sampled last.
struct IssCamera_t {
  /* 0x0000 */ IssCommonTask_t base;
  /* 0x0088 */ be_f32 aspect;
  /* 0x008C */ be_f32 screenWidth;
  /* 0x0090 */ be_f32 screenHeight;
  /* 0x0094 */ be_u32 unk_0x094;
  /* 0x0098 */ GameCamera_t camera;
  /* 0x0534 */ u8 unk_0x534[0x11B8 - 0x534];
  /* 0x11B8 */ be_f32 current[kIssCameraKeyFloats];
  /* 0x11F8 */ u8 unk_0x11F8[0x24F0 - 0x11F8];

  // NaN in the output or the sampled key marks a frame the camera stepper
  // could not solve.
  bool OutputFinite() const;
};
static_assert(offsetof(IssCamera_t, camera) == 0x98);
static_assert(offsetof(IssCamera_t, current) == 0x11B8);
REX_STATIC_ASSERT_SIZE(IssCamera_t, 0x24F0);

class IssEvent : public Task {
public:
  IssEvent() = default;
  explicit IssEvent(u32 address) : Task(address) {}

  // A pack event and a viewEvent can overlap.
  static size_t LiveCount();

  // The live events in slot order. Empty past LiveCount().
  static IssEvent LiveAt(size_t i);

  static bool AnyPlaying();

  // Before the title launches.
  static void AttachTitle();

  // After the title unloaded. Clears the live events and the pending event
  // ids without touching game memory.
  static void DetachTitle();

  // The host state of the event scene interpolation, defined in
  // iss_event.cpp.
  struct HostState;

  // Once per game step before the tick clock advances. A scene stays engaged
  // for two ticks after its last update outside a battle.
  static void UpdateEngagement();
  static bool SceneEngaged();

  // Applies the hides deferred during the last tick, once per tick.
  static void FlushHidePending();

  // Runs the movement updates of every playing scene for the fraction of a
  // tick that passed since the last frame.
  static void StepScenes();

  // Set while an object or actor update runs inside its last tick of motion.
  static bool WindowClosing();

  // The animation of this visual object restarted on this frame.
  static void MarkClipRestarted(u32 visualObject);

  i32 EventId() const; // eventNumber * 100 + sceneNumber, -1 when empty
  i32 EventNumber() const;
  i32 SceneNumber() const;
  std::string Prefix() const; // "ev" or "sv", empty when unknown

  bool Playing() const;

private:
  // Every child of the event in list order, through the layout even while the
  // task carries the dead sentinel.
  template <typename F> void ForEachChild(F &&visit) const;

  // Runs the movement update of every child at frac of the event speed.
  // Returns the share of a tick it advanced.
  f32 AdvanceChildren(f32 frac);
};

} // namespace bd::engine
