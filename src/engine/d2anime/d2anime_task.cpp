/**
 * @file    engine/d2anime/d2anime_task.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause - see LICENSE
 */
#include "engine/d2anime/d2anime_task.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <optional>
#include <unordered_map>
#include <vector>

#include <rex/ppc/hook.h>
#include <rex/ppc/stack.h>
#include <rex/types.h>

#include "core/logging.h"
#include "core/mem.h"
#include "engine/d2anime/anime_data.h"
#include "engine/d2anime/anime_var_step.h"
#include "engine/graphics/frame_clock.h"
#include "engine/graphics/interp_track.h"

REX_IMPORT(__imp__LH_Binary__LoadAsync, LoadAsync_Task, u32(u32, u32, u32));
REX_IMPORT(__imp__D2AnimeTask__SetVisibleAndPlay, SetVisibleAndPlay_Task,
           void(u32, u32));
REX_IMPORT(__imp__AnimeMenu_FindChildByName, FindChildByName_Task,
           u32(u32, u32));
// The engine takes the frame in f1, where single-precision values ride as
// doubles, matching the stock caller after its own frsp.
REX_IMPORT(__imp__AnimeData__SetAnimTime, SetAnimTime_Data, void(u32, f64));

namespace bd::engine {

namespace {

// D2AnimeTask_t::loadState. reblue tests these two.
constexpr u32 kLoadStateReady = 4;
constexpr u32 kLoadStateFinished = 5;

struct D2AnimeTask_t {
  /* 0x000 */ Task_t base;
  /* 0x068 */ be_u32 visible;
  /* 0x06C */ be_u32 autoPlay;  // init=1, propagated to child menu +0xD8
  /* 0x070 */ be_u32 loadState; // kLoadState*, 1..3 while still loading
  /* 0x074 */ AnimeData_t animeData;
  /* 0x238 */ be_u32 loopFlag; // zero = one-shot, then finished
  /* 0x23C */ u8 _pad23C[0x04];
  /* 0x240 */ rex::kernel::GuestStdVector<u32, rex::kernel::GuestStdVectorLayout::kWithAllocator> menus; // vector<AnimeMenu*>
  /* 0x250 */ u8 _pad250[0x10];
  /* 0x260 */ be_u32 drawDirty; // ping-pong between Draw and PostUpdate
  /* 0x264 */ u8 _pad264[0x04];
};
static_assert(offsetof(D2AnimeTask_t, visible) == 0x068);
static_assert(offsetof(D2AnimeTask_t, autoPlay) == 0x06C);
static_assert(offsetof(D2AnimeTask_t, loadState) == 0x070);
static_assert(offsetof(D2AnimeTask_t, loopFlag) == 0x238);
static_assert(offsetof(D2AnimeTask_t, animeData) == 0x074);
static_assert(offsetof(D2AnimeTask_t, menus) == 0x240);
static_assert(offsetof(D2AnimeTask_t, drawDirty) == 0x260);
REX_STATIC_ASSERT_SIZE(D2AnimeTask_t, 0x268);

struct AnimeClock {
  float prev = 0.0f;
  float curr = 0.0f;
  double lastChange = 0.0;
  RewriteTick rewrite;
  u64 lastSeen = 0;
  bool valid = false;

  static bool Discontinuous(float delta, float speed) {
    if (speed == 0.0f)
      return true;
    return delta * speed < 0.0f || std::fabs(delta) > std::fabs(speed) * 1.5f;
  }
};

} // namespace

struct D2AnimeTask::HostState {
  // WhenReady tasks still waiting on their parse.
  std::vector<D2AnimeTask> pendingReveals;
  std::unordered_map<u32, AnimeClock> animeClocks;
};

namespace {

std::optional<D2AnimeTask::HostState> g_host;

} // namespace

D2AnimeTask D2AnimeTask::Load(const Task &parent, const char *csvPath,
                              Reveal reveal) {
  rex::ppc::StackFrame frame;
  u32 csvAddr = frame.PushString(csvPath).GetGuestAddress();
  u32 taskAddr = LoadAsync_Task(parent.Address(), csvAddr, 0);
  if (!taskAddr) {
    REXBD_ERROR("d2anime D2AnimeTask::Load failed for '{}'", csvPath);
    return D2AnimeTask();
  }

  D2AnimeTask task(taskAddr);
  if (auto *self = task.Self<D2AnimeTask_t>())
    self->loopFlag = 0u;
  // Hidden until parsed, so a screen never draws its half-loaded widgets.
  SetVisibleAndPlay_Task(taskAddr, 0);
  if (reveal == Reveal::WhenReady)
    g_host->pendingReveals.push_back(task);

  REXBD_DEBUG("d2anime D2AnimeTask::Load '{}' at 0x{:08X}", csvPath, taskAddr);
  return task;
}

void D2AnimeTask::AttachTitle() {
  FrameInterp::Lock lock;
  g_host.emplace();
}

void D2AnimeTask::DetachTitle() {
  FrameInterp::Lock lock;
  g_host.reset();
}

f32 D2AnimeTask::LerpedFrame(const engine::AnimeData &data) {
  const f32 live = data.Frame();
  FrameInterp::Lock lock;
  AnimeClock &c = g_host->animeClocks[address_];
  c.lastSeen = FrameInterp::Get().Frame(lock);
  const double now = FrameTime();
  if (!c.valid) {
    c.prev = c.curr = live;
    c.valid = true;
    c.lastChange = now;
    c.rewrite.Mark();
  } else if (c.curr != live) {
    const bool cut = c.rewrite.Repeated() ||
                     AnimeClock::Discontinuous(live - c.curr, data.Speed());
    c.prev = cut ? live : c.curr;
    c.curr = live;
    c.lastChange = now;
  }
  const float alpha = EntityAlpha(c.lastChange);
  if (c.prev == c.curr || alpha >= 1.0f)
    c.prev = c.curr;
  if (c.prev == c.curr)
    return live;
  return std::max(c.prev + (c.curr - c.prev) * alpha,
                  engine::AnimeData::kFirstFrame);
}

void D2AnimeTask::PruneClocks(const FrameInterp::Lock &lock) {
  PruneStale(g_host->animeClocks, FrameInterp::Get().Frame(lock));
}

void D2AnimeTask::Tick() {
  for (size_t i = 0; i < g_host->pendingReveals.size();) {
    const u32 addr = g_host->pendingReveals[i].Address();
    const auto drop = [&] {
      g_host->pendingReveals[i] = g_host->pendingReveals.back();
      g_host->pendingReveals.pop_back();
    };
    // A task whose parent died mid-load goes with it.
    if (!addr) {
      drop();
      continue;
    }
    const u32 state = g_host->pendingReveals[i].LoadState();
    if (state == kLoadStateReady || state == kLoadStateFinished) {
      SetVisibleAndPlay_Task(addr, 1);
      drop();
      continue;
    }
    ++i;
  }
}

void D2AnimeTask::SetVisibleAndPlay(bool visible) {
  const u32 addr = Address();
  if (!addr)
    return;
  SetVisibleAndPlay_Task(addr, visible ? 1 : 0);
}

bool D2AnimeTask::IsVisible() const {
  const auto *self = Self<D2AnimeTask_t>();
  return self && static_cast<u32>(self->visible) != 0;
}

void D2AnimeTask::SetVisible(bool visible) {
  if (auto *self = Self<D2AnimeTask_t>())
    self->visible = visible ? 1u : 0u;
}

u32 D2AnimeTask::AutoPlay() const {
  const auto *self = Self<D2AnimeTask_t>();
  return self ? static_cast<u32>(self->autoPlay) : 0;
}

u32 D2AnimeTask::LoadState() const {
  const auto *self = Self<D2AnimeTask_t>();
  return self ? static_cast<u32>(self->loadState) : 0;
}

u32 D2AnimeTask::LoopFlag() const {
  const auto *self = Self<D2AnimeTask_t>();
  return self ? static_cast<u32>(self->loopFlag) : 0;
}

u32 D2AnimeTask::DrawDirty() const {
  const auto *self = Self<D2AnimeTask_t>();
  return self ? static_cast<u32>(self->drawDirty) : 0;
}

f32 D2AnimeTask::AnimSpeed() const { return AnimeData().Speed(); }

f32 D2AnimeTask::AnimLength() const { return AnimeData().Length(); }

bool D2AnimeTask::IsAnimFinished() const {
  return *this && LoadState() == kLoadStateFinished;
}

engine::AnimeData D2AnimeTask::AnimeData() const {
  const u32 addr = Address();
  return engine::AnimeData(addr ? addr + offsetof(D2AnimeTask_t, animeData)
                                : 0);
}

void D2AnimeTask::SetAnimTime(f32 frame) {
  if (!*this)
    return;
  SetAnimTime_Data(AnimeData().Address(), static_cast<f64>(frame));
}

void D2AnimeTask::SetAnimSpeed(f32 speed) { AnimeData().SetSpeed(speed); }

f32 D2AnimeTask::AnimTime() const { return AnimeData().Frame(); }

void D2AnimeTask::Kill() {
  if (!*this)
    return;
  const u32 addr = Address();
  std::erase_if(g_host->pendingReveals,
                [addr](const D2AnimeTask &r) { return r.Address() == addr; });
  Task::Kill();
  REXBD_DEBUG("d2anime task 0x{:08X} killed", addr);
  Reset();
}

// Ready is parsed and playing. Finished is parsed with its one-shot timeline
// spent. A screen preloaded hidden reaches finished on its own, so both count.
bool D2AnimeTask::IsReady() const {
  if (!*this)
    return false;
  const u32 state = LoadState();
  return state == kLoadStateReady || state == kLoadStateFinished;
}

void D2AnimeTask::SetFloat(const char *name, double value) {
  AnimeData().SetFloat(name, value);
}

void D2AnimeTask::SetString(const char *name, const char *value) {
  AnimeData().SetString(name, value);
}

void D2AnimeTask::SetText(const char *name, std::string_view utf8) {
  AnimeData().SetText(name, utf8);
}

size_t D2AnimeTask::MenuCount() const {
  const auto *self = Self<D2AnimeTask_t>();
  return self ? self->menus.size() : 0;
}

AnimeMenu D2AnimeTask::MenuAt(size_t i) const {
  const auto *self = Self<D2AnimeTask_t>();
  return AnimeMenu(self ? mem::vec_at(self->menus, i) : 0);
}

AnimeMenu D2AnimeTask::FindMenu(const char *name) const {
  const u32 addr = Address();
  if (!addr)
    return AnimeMenu();
  rex::ppc::StackFrame frame;
  u32 nameAddr = frame.PushString(name).GetGuestAddress();
  return AnimeMenu(FindChildByName_Task(addr, nameAddr));
}

} // namespace bd::engine

REX_DETOUR(D2AnimeTask__Draw, void, (u32 task)) {
  bd::engine::D2AnimeTask anime(bd::engine::InterpolationActive() ? task : 0);
  bd::engine::AnimeData data = anime.AnimeData();
  const f32 live = data ? data.Frame() : 0.0f;
  const f32 lerped = data ? anime.LerpedFrame(data) : 0.0f;
  if (!data || lerped == live) {
    original(task);
    return;
  }
  data.SetFrame(lerped);
  data.ApplyVarTracks(lerped);
  original(task);
  data.SetFrame(live);
}

// Draws one AnimeData, the task's own or a child's. The children's tracks have
// run by now, so they can't overwrite what is lent here.
REX_DETOUR(AnimeElement__Draw, void, (u32 task, u32 anime)) {
  const bd::engine::VarStepScope steps(anime);
  original(task, anime);
}
