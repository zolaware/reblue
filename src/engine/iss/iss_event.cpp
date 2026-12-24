/**
 * @file    engine/iss/iss_event.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#include "engine/iss/iss_event.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstddef>
#include <optional>
#include <unordered_map>
#include <unordered_set>

#include <rex/kernel/memory_view.h>
#include <rex/kernel/title_runtime.h>
#include <rex/memory/mapped_ptr.h>
#include <rex/ppc/call.h>
#include <rex/ppc/context.h>
#include <rex/ppc/hook.h>
#include <rex/ppc/image.h>
#include <rex/ppc/midasm.h>
#include <rex/types.h>

#include "core/mem.h"
#include "engine/events.h"
#include "engine/game/game.h"
#include "engine/graphics/frame_clock.h"
#include "engine/graphics/interp_track.h"
#include "engine/map/map_task.h"
#include "reblue_addresses.h"

namespace bd::engine {

namespace addr {
REX_GUEST_GLOBAL((be_f32[3]), kCamPosGlobal, 0x82DDA8D4);
REX_GUEST_GLOBAL((be_f32[3]), kCamDirGlobal, 0x82DDA8E0);
} // namespace addr

namespace {

constexpr i32 kNoEvent = -1;
constexpr i32 kEventIdScale = 100;

// Slots rather than a counter because issGimmick shares the issEvent
// destructor, so an untracked teardown has to be a no op.
constexpr size_t kMaxLiveEvents = 8;

constexpr u32 kPrefixHighShift = 8;
constexpr u32 kPrefixByteMask = 0xFF;

constexpr int kMaxEventChildren = 256;
constexpr f32 kWindowClosingMargin = 1.5f;

constexpr const rex::ppc::NamedAddress *kEvtMovementUpdates[] = {
    &kIssObjectUpdate,
    &kIssCameraUpdate,
    &kIssMapUpdate,
    &kIssSpriteUpdate,
};

struct EvtDriveState {
  u32 frameBits = 0;
  bool framesSeen = false;
  bool advancing = false;
  float lastAlpha = 0.0f;
  float driven = 0.0f;
  bool drove = false;
};

constexpr int kCamOutputFloats = 64;

// The camera of an event scene as it was before its last update.
struct CamSave {
  f32 output[kCamOutputFloats];
  f32 dir[2];
  f32 current[kIssCameraKeyFloats];
  f32 posGlobal[3];
  f32 dirGlobal[3];
  bool valid = false;

  void Capture(const IssCamera_t &cam) {
    ReadFloats(cam.camera.output, output, kCamOutputFloats);
    ReadFloats(cam.camera.dir, dir, 2);
    ReadFloats(cam.current, current, kIssCameraKeyFloats);
    if (const auto view = mem::view()) {
      ReadFloats(*addr::kCamPosGlobal.GetHost(*view), posGlobal, 3);
      ReadFloats(*addr::kCamDirGlobal.GetHost(*view), dirGlobal, 3);
    }
    valid = true;
  }

  void Restore(IssCamera_t &cam) const {
    WriteFloats(cam.camera.output, output, kCamOutputFloats);
    WriteFloats(cam.camera.dir, dir, 2);
    WriteFloats(cam.current, current, kIssCameraKeyFloats);
    if (const auto view = mem::view()) {
      WriteFloats(*addr::kCamPosGlobal.GetHost(*view), posGlobal, 3);
      WriteFloats(*addr::kCamDirGlobal.GetHost(*view), dirGlobal, 3);
    }
  }
};

// The camera path stepper clears phase when it advances a segment and counts
// segmentIndex up.
struct CamPath_t {
  /* 0x00 */ be_u32 phase;
  /* 0x04 */ u8 unk_0x04[0x0C - 0x04];
  /* 0x0C */ be_u32 segmentIndex;
};
static_assert(offsetof(CamPath_t, phase) == 0x00);
static_assert(offsetof(CamPath_t, segmentIndex) == 0x0C);
REX_STATIC_ASSERT_SIZE(CamPath_t, 0x10);

} // namespace

struct IssEvent::HostState {
  // The prefix is parsed from the .evt basename at creation and lives nowhere
  // on the task, so it rides beside the address.
  std::atomic<u32> liveEvents[kMaxLiveEvents]{};
  std::atomic<u32> eventPrefix[kMaxLiveEvents]{};

  // Neither hook body publishes. A subscriber runs engine code on the same
  // context the mid-asm site interrupted, and both sites sit mid function
  // with volatile registers the engine needs, one of them not even declared
  // to the hook. The body leaves the id here and the wrapper around the
  // containing engine function publishes it once that function has returned.
  std::atomic<i32> pendingStarted{kNoEvent};
  std::atomic<i32> pendingEnded{kNoEvent};

  std::unordered_map<u32, EvtDriveState> drive;
  std::unordered_map<u32, f32> tickAdvanced;
  std::unordered_set<u32> tickScaled;
  std::unordered_set<u32> restartedVO;
  std::atomic<double> engagedUntil{0.0};
  std::atomic<bool> engaged{false};
  bool hostDrive = false;
  bool windowClosing = false;
  std::unordered_map<u32, CamSave> camSaves;
  std::unordered_set<u32> cameras;
  std::unordered_set<u32> objectHides;
  std::unordered_set<u32> actorHides;
};

namespace {

std::optional<IssEvent::HostState> g_host;

// One writer: event tasks are created and torn down from BD's logic step, so
// the scan needs no CAS. The release store on the address publishes the prefix.
void OnEventSceneCreated(u32 address, i32 eventId, u32 prefix) {
  if (!address)
    return;
  for (auto &slot : g_host->liveEvents) {
    if (slot.load(std::memory_order_relaxed))
      continue;
    g_host->eventPrefix[&slot - g_host->liveEvents].store(
        prefix, std::memory_order_relaxed);
    slot.store(address, std::memory_order_release);
    g_host->pendingStarted.store(eventId, std::memory_order_relaxed);
    return;
  }
}

void OnEventSceneDestroyed(u32 address) {
  if (!address)
    return;
  for (auto &slot : g_host->liveEvents) {
    if (slot.load(std::memory_order_relaxed) != address)
      continue;
    // The task is inside its destructor, so the id is read off the layout
    // rather than through a handle the DEAD flag would refuse.
    const auto *event = mem::try_at<const IssEvent_t>(address);
    g_host->pendingEnded.store(
        event ? static_cast<i32>(event->eventId) : kNoEvent,
        std::memory_order_relaxed);
    slot.store(0u, std::memory_order_release);
    return;
  }
}

void PublishStarted() {
  const i32 eventId =
      g_host->pendingStarted.exchange(kNoEvent, std::memory_order_relaxed);
  if (eventId != kNoEvent)
    Events::Publish(EventStarted{eventId});
}

void PublishEnded() {
  const i32 eventId =
      g_host->pendingEnded.exchange(kNoEvent, std::memory_order_relaxed);
  if (eventId != kNoEvent)
    Events::Publish(EventEnded{eventId});
}

bool IsMovementUpdate(u32 fn) {
  for (const rex::ppc::NamedAddress *v : kEvtMovementUpdates)
    if (rex::ppc::AddressOf(*v) == fn)
      return true;
  return false;
}

IssEvent_t *DrivenEvent(u32 childEA) {
  auto *child = mem::at<IssCommonTask_t>(childEA);
  if (!child)
    return nullptr;
  if (!g_host->hostDrive &&
      g_host->tickAdvanced.find(child->event.GetAddress()) ==
          g_host->tickAdvanced.end())
    return nullptr;
  return child->event.GetHost();
}

bool MotionWindowClosing(f32 cursor, f32 end, f32 speed) {
  return end > 0.0f && cursor < end &&
         end - cursor <= speed * kWindowClosingMargin;
}

bool EvtClipRestarted(u32 childEA) {
  auto *object = mem::at<IssObject_t>(childEA);
  return object && g_host->restartedVO.count(u32(object->visualObject)) != 0;
}

size_t LiveEventAddresses(u32 *out) {
  size_t n = 0;
  const size_t count = IssEvent::LiveCount();
  for (size_t i = 0; i < count; ++i) {
    const u32 ea = IssEvent::LiveAt(i).Address();
    if (ea)
      out[n++] = ea;
  }
  return n;
}

// Takes the share of the event speed that the frames since the last tick
// advanced off the tick update of one child.
struct EvtSpeedRemainder {
  IssEvent_t *evt = nullptr;
  f32 speed = 0.0f;

  explicit EvtSpeedRemainder(u32 childEA) {
    if (g_host->tickAdvanced.empty() || g_host->hostDrive)
      return;
    auto *child = mem::at<IssCommonTask_t>(childEA);
    if (!child)
      return;
    const auto it = g_host->tickAdvanced.find(child->event.GetAddress());
    if (it == g_host->tickAdvanced.end() || EvtClipRestarted(childEA))
      return;
    evt = child->event.GetHost();
    if (!evt)
      return;
    if (!g_host->tickScaled.insert(childEA).second) {
      evt = nullptr;
      return;
    }
    speed = evt->speed;
    evt->speed = std::max(speed - it->second, 0.0f);
  }

  ~EvtSpeedRemainder() {
    if (evt)
      evt->speed = speed;
  }
};

} // namespace

bool IssCamera_t::OutputFinite() const {
  for (int i = 0; i < kCamOutputFloats; ++i)
    if (std::isnan(f32(camera.output[i])))
      return false;
  for (int i = 0; i < kIssCameraKeyFloats; ++i)
    if (std::isnan(f32(current[i])))
      return false;
  return true;
}

size_t IssEvent::LiveCount() {
  if (!g_host)
    return 0;
  size_t n = 0;
  for (const auto &slot : g_host->liveEvents)
    if (slot.load(std::memory_order_acquire))
      ++n;
  return n;
}

IssEvent IssEvent::LiveAt(size_t i) {
  if (!g_host)
    return IssEvent();
  for (const auto &slot : g_host->liveEvents) {
    const u32 address = slot.load(std::memory_order_acquire);
    if (!address)
      continue;
    if (i-- == 0)
      return IssEvent(address);
  }
  return IssEvent();
}

bool IssEvent::AnyPlaying() {
  for (size_t i = 0; i < LiveCount(); ++i)
    if (LiveAt(i).Playing())
      return true;
  return false;
}

void IssEvent::AttachTitle() { g_host.emplace(); }

void IssEvent::DetachTitle() { g_host.reset(); }

void IssEvent::UpdateEngagement() {
  g_host->engaged.store(
      LiveCount() > 0 &&
          FrameTime() < g_host->engagedUntil.load(std::memory_order_relaxed) &&
          !Game::Get().BattleCameraTask(),
      std::memory_order_relaxed);
}

bool IssEvent::SceneEngaged() {
  return g_host->engaged.load(std::memory_order_relaxed);
}

bool IssEvent::WindowClosing() { return g_host->windowClosing; }

void IssEvent::MarkClipRestarted(u32 visualObject) {
  g_host->restartedVO.insert(visualObject);
}

template <typename F> void IssEvent::ForEachChild(F &&visit) const {
  const auto *evt = mem::at<const IssEvent_t>(address_);
  if (!evt || u32(evt->issFrame) == 0)
    return;
  u32 childEA = evt->childList.GetAddress();
  auto *child = evt->childList.GetHost();
  for (int guard = 0; child && guard < kMaxEventChildren; ++guard) {
    visit(childEA, *child);
    childEA = child->next.GetAddress();
    child = child->next.GetHost();
  }
}

f32 IssEvent::AdvanceChildren(f32 frac) {
  auto *evt = mem::at<IssEvent_t>(address_);
  const f32 speed = evt->speed;
  if (speed == 0.0f)
    return 0.0f;
  evt->speed = speed * frac;
  g_host->hostDrive = true;
  g_host->windowClosing = false;
  rex::kernel::TitleRuntime *title = REX_RUNTIME();
  ForEachChild([&](u32 childEA, const IssCommonTask_t &child) {
    const u32 vtableEA = child.base.vtable;
    const u32 fn = vtableEA ? u32(mem::at<TaskVtbl_t>(vtableEA)->update) : 0;
    if (!IsMovementUpdate(fn))
      return;
    if (fn == rex::ppc::AddressOf(kIssCameraUpdate))
      g_host->cameras.insert(childEA);
    else if (auto *host = title ? title->FindFunction(fn).value_or(nullptr)
                                : nullptr)
      rex::ppc::HostToGuestCall<void>(host, childEA);
  });
  g_host->hostDrive = false;
  evt->speed = speed;
  return speed * frac;
}

void IssEvent::StepScenes() {
  g_host->tickAdvanced.clear();
  g_host->restartedVO.clear();
  const bool tick = TickDue();
  if (tick)
    g_host->tickScaled.clear();
  if (!InterpolationActive() || LiveCount() == 0) {
    g_host->drive.clear();
    g_host->camSaves.clear();
    g_host->cameras.clear();
    return;
  }
  u32 live[kMaxLiveEvents];
  const size_t n = LiveEventAddresses(live);
  std::erase_if(g_host->drive, [&](const auto &kv) {
    return std::find(live, live + n, kv.first) == live + n;
  });
  for (size_t i = 0; i < n; ++i) {
    const u32 evtEA = live[i];
    auto *evt = mem::at<IssEvent_t>(evtEA);
    if (!evt || evt->state != IssEventState::Playing)
      continue;
    EvtDriveState &st = g_host->drive[evtEA];
    if (tick) {
      const u32 bits = std::bit_cast<u32>(evt->base.frame.value);
      st.advancing = st.framesSeen && bits != st.frameBits;
      st.frameBits = bits;
      st.framesSeen = true;
      if (st.drove)
        g_host->tickAdvanced[evtEA] = st.driven;
      st.lastAlpha = 0.0f;
      st.driven = 0.0f;
      st.drove = false;
    } else if (st.advancing) {
      const f32 a = Alpha();
      if (a > st.lastAlpha) {
        st.driven += IssEvent(evtEA).AdvanceChildren(a - st.lastAlpha);
        st.lastAlpha = a;
        st.drove = true;
      }
    }
  }
}

void IssEvent::FlushHidePending() {
  if (g_host->objectHides.empty() && g_host->actorHides.empty())
    return;
  std::unordered_set<u32> live;
  u32 evts[kMaxLiveEvents];
  const size_t n = LiveEventAddresses(evts);
  for (size_t i = 0; i < n; ++i)
    if (mem::at<IssEvent_t>(evts[i]))
      IssEvent(evts[i]).ForEachChild(
          [&](u32 childEA, const IssCommonTask_t &) { live.insert(childEA); });
  for (const u32 ea : g_host->objectHides) {
    auto *obj = live.count(ea) ? mem::try_at<IssObject_t>(ea) : nullptr;
    if (obj && u32(obj->hidePending) != 0)
      obj->visible = 0u;
  }
  rex::kernel::TitleRuntime *title = REX_RUNTIME();
  PPCFunc *apply = nullptr;
  if (title) {
    const u32 applyEA = rex::ppc::AddressOf(kIssActorApplySpecialModelFlags);
    apply = title->FindFunction(applyEA).value_or(nullptr);
  }
  for (const u32 ea : g_host->actorHides) {
    auto *actor = live.count(ea) ? mem::try_at<IssActor_t>(ea) : nullptr;
    if (apply && actor && u32(actor->hidePending) != 0)
      rex::ppc::HostToGuestCall<void>(apply, ea);
  }
  g_host->objectHides.clear();
  g_host->actorHides.clear();
}

i32 IssEvent::EventId() const {
  const auto *self = Self<IssEvent_t>();
  return self ? static_cast<i32>(self->eventId) : kNoEvent;
}

bool IssEvent::Playing() const {
  const auto *self = Self<IssEvent_t>();
  return self && self->state == IssEventState::Playing;
}

i32 IssEvent::EventNumber() const {
  const i32 id = EventId();
  return id < 0 ? kNoEvent : id / kEventIdScale;
}

i32 IssEvent::SceneNumber() const {
  const i32 id = EventId();
  return id < 0 ? kNoEvent : id % kEventIdScale;
}

std::string IssEvent::Prefix() const {
  const u32 address = Address();
  if (!g_host || !address)
    return {};
  for (size_t i = 0; i < kMaxLiveEvents; ++i) {
    if (g_host->liveEvents[i].load(std::memory_order_acquire) != address)
      continue;
    const u32 p = g_host->eventPrefix[i].load(std::memory_order_relaxed);
    const char chars[3] = {
        static_cast<char>((p >> kPrefixHighShift) & kPrefixByteMask),
        static_cast<char>(p & kPrefixByteMask), '\0'};
    return std::string(chars);
  }
  return {};
}

} // namespace bd::engine

// bdEventSceneCreate. r30 = the new issEvent, r11 = its id, r31 = the .evt
// basename both were parsed from. Two instructions later BD stores that id to
// its own current event global, gated on id % 100 == 0. reblue mirrors it here
// instead of polling that global.
REX_MIDASM_HOOK(bdEventSceneCreatedHook, (u32 scene, u32 eventId, u32 nameVA)) {
  const std::string name = bd::mem::cstr(nameVA, 2);
  u32 prefix = 0;
  if (name[0])
    prefix = static_cast<u32>(static_cast<u8>(name[0])) << 8 |
             static_cast<u8>(name[1]);
  bd::engine::OnEventSceneCreated(scene, static_cast<i32>(eventId), prefix);
}
REX_MIDASM_AT(bdEventSceneCreatedHook, kbdEventSceneCreatedHook, before, r30,
              r11, r31);

// Publishing from here rather than from the body above works because the
// publish is host-only, so the returned issEvent in r3 survives it untouched.
REX_DETOUR(bdEventSceneCreate, u32, (u32 parent, u32 name)) {
  const u32 event = original(parent, name);
  bd::engine::PublishStarted();
  return event;
}

// issEvent destructor, at BD's matching clear. r31 = the dying task.
REX_MIDASM_HOOK(bdEventSceneDestroyedHook, (u32 scene)) {
  bd::engine::OnEventSceneDestroyed(scene);
}
REX_MIDASM_AT(bdEventSceneDestroyedHook, kbdEventSceneDestroyedHook, before,
              r31);

// The issEvent destructor itself, which issGimmick shares.
REX_DETOUR(issEvent__dtor, void, (u32 event)) {
  original(event);
  bd::engine::PublishEnded();
}

// Built by bdEventPackLoad for event 371 and by the StaffRoll sequence.
REX_DETOUR(StaffRoll__ctor, u32, (u32 roll, u32 parent)) {
  const u32 result = original(roll, parent);
  bd::engine::Events::Publish(bd::engine::StaffRollStarted{});
  return result;
}

REX_MIDASM_BRANCH(bdEvtObjectHideDeferHook, (u32 object)) {
  if (!bd::engine::InterpolationActive())
    return false;
  bd::engine::g_host->objectHides.insert(object);
  return true;
}
REX_MIDASM_AT(bdEvtObjectHideDeferHook, kbdEvtObjectHideDeferHook, before,
              kbdEvtObjectHideDeferHook_Target, r31);

REX_MIDASM_BRANCH(bdEvtActorHideDeferHook, (u32 actor)) {
  if (!bd::engine::InterpolationActive())
    return false;
  bd::engine::g_host->actorHides.insert(actor);
  return true;
}
REX_MIDASM_AT(bdEvtActorHideDeferHook, kbdEvtActorHideDeferHook, before,
              kbdEvtActorHideDeferHook_Target, r31);

REX_MIDASM_BRANCH(bdEvtMapHideDeferHook, ()) {
  return bd::engine::g_host->hostDrive;
}
REX_MIDASM_AT(bdEvtMapHideDeferHook, kbdEvtMapHideDeferHook, before,
              kbdEvtMapHideDeferHook_Target);

REX_MIDASM_BRANCH(bdEvtCameraPathEndHook, (u32 pathVA)) {
  const auto *path = bd::mem::try_at<const bd::engine::CamPath_t>(pathVA);
  return path && u32(path->phase) == 0 && u32(path->segmentIndex) != 0;
}
REX_MIDASM_AT(bdEvtCameraPathEndHook, kbdEvtCameraPathEndHook, before,
              kbdEvtCameraPathEndHook_Target, r31);

REX_DETOUR(issEvent__Update, void, (bd::engine::IssEvent_t * event)) {
  original(event);
  if (event && event->state == bd::engine::IssEventState::Playing) {
    bd::engine::g_host->engagedUntil.store(
        bd::engine::FrameTime() + bd::engine::kTickSeconds * 2.0,
        std::memory_order_relaxed);
  }
}

REX_DETOUR(issObject__Update, void,
           (rex::memory::MappedPtr<bd::engine::IssObject_t> object)) {
  bd::engine::EvtSpeedRemainder z(object.GetGuestAddress());
  auto *evt = bd::engine::DrivenEvent(object.GetGuestAddress());
  bd::engine::IssObject_t *obj = evt ? object.GetHostPtr() : nullptr;
  if (obj) {
    bd::engine::g_host->windowClosing = bd::engine::MotionWindowClosing(
        obj->motionCursor, obj->motionEnd, evt->speed);
  }
  original(object);
  bd::engine::g_host->windowClosing = false;
}

REX_DETOUR(issCamera__Update, void,
           (rex::memory::MappedPtr<bd::engine::IssCamera_t> camera)) {
  auto &host = *bd::engine::g_host;
  const bool guard =
      bd::engine::InterpolationActive() &&
      host.cameras.find(camera.GetGuestAddress()) != host.cameras.end();
  if (guard && camera && camera->OutputFinite())
    host.camSaves[camera.GetGuestAddress()].Capture(*camera);
  original(camera);
  if (guard && camera && !camera->OutputFinite()) {
    const auto it = host.camSaves.find(camera.GetGuestAddress());
    if (it != host.camSaves.end() && it->second.valid)
      it->second.Restore(*camera);
  }
}

// Sets the scene's light. On a tick the map's blend to the light of another
// area runs later and replaces it, so between ticks the blended light stays.
REX_DETOUR(issMap__Update, void,
           (rex::memory::MappedPtr<bd::engine::IssMap_t> map)) {
  bd::engine::EvtSpeedRemainder z(map.GetGuestAddress());
  bd::engine::MapTask stage(
      bd::engine::g_host->hostDrive && map ? u32(map->map) : 0u);
  const auto light = stage.BlendingLight();
  original(map);
  if (light)
    stage.SetLight(*light);
}

REX_DETOUR(issSprite__Update, void, (u32 sprite)) {
  bd::engine::EvtSpeedRemainder z(sprite);
  original(sprite);
}

REX_DETOUR(issActor__Update, void,
           (rex::memory::MappedPtr<bd::engine::IssActor_t> actor)) {
  auto *evt = bd::engine::DrivenEvent(actor.GetGuestAddress());
  bd::engine::IssActor_t *act = evt ? actor.GetHostPtr() : nullptr;
  if (act) {
    bd::engine::g_host->windowClosing =
        u32(act->guided) == 0 &&
        bd::engine::MotionWindowClosing(act->motionCursor, act->motionEnd,
                                        evt->speed);
  }
  original(actor);
  bd::engine::g_host->windowClosing = false;
}
