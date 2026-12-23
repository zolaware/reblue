/**
 * @file    engine/graphics/frame_interp.cpp
 * @brief   Render interpolation between the 30Hz logic ticks of the fps unlock.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "engine/graphics/frame_interp.h"

#include <rex/platform/perf.h>
#include <rex/types.h>

#include "engine/chara/ply_task.h"
#include "engine/d2anime/d2anime_task.h"
#include "engine/graphics/camera_view.h"
#include "engine/graphics/frame_clock.h"
#include "engine/graphics/interp_track.h"
#include "engine/graphics/light_system.h"
#include "engine/graphics/scene_node.h"
#include "engine/graphics/visual_object.h"
#include "engine/graphics/visual_render.h"
#include "engine/iss/iss_event.h"

namespace bd::engine {

namespace {

constexpr u32 kSparseMinNodes = 8;

} // namespace

void FrameInterp::OnGameStep() {
  IssEvent::UpdateEngagement();
  Advance();
  {
    Lock lock;
    REX_PROFILE_SCOPE("interp frame prune");
    ++frame_;
    SceneNode::Prune(lock);
    CameraViewParams::Prune(lock);
    D2AnimeTask::PruneClocks(lock);
    PruneStale(tickCounters_, frame_);
    VisualRender::PruneAnchors(lock);
    VisualObject::PruneBones(lock);
  }
  if (TickDue())
    IssEvent::FlushHidePending();
  IssEvent::StepScenes();
  if (InterpolationActive() && TickDue()) {
    PlyTask::FlushBlinkWindow();
    LightSystem::ClearChangedList();
  }
}

void FrameInterp::MarkCameraSteered() {
  steerTick_.store(TickCount(), std::memory_order_relaxed);
}

bool FrameInterp::SparseFrame() {
  const u32 nodes = nodeDraws_.exchange(0, std::memory_order_relaxed);
  if (!InterpolationActive() || swapTickDue_) {
    tickNodeDraws_ = nodes;
    return false;
  }
  return IssEvent::SceneEngaged() && tickNodeDraws_ >= kSparseMinNodes &&
         nodes * 2 < tickNodeDraws_;
}

void FrameInterp::LerpTickCounter(u32 key, f64 &value, f64 maxDrop) {
  if (!InterpolationActive())
    return;
  const double live = value;
  const u64 tick = TickCount();
  Lock lock;
  auto [it, inserted] = tickCounters_.try_emplace(key);
  TickCounter &c = it->second;
  c.lastSeen = frame_;
  if (inserted) {
    c.prev = live;
    c.curr = live;
    c.tick = tick;
    return;
  }
  if (live != c.curr) {
    c.restarted = c.curr - live > maxDrop;
    c.prev = c.curr;
    c.curr = live;
    c.tick = tick;
  }
  if (c.tick == tick)
    value = c.restarted ? c.prev : c.prev + (c.curr - c.prev) * Alpha();
}

void FrameInterp::Reset() {
  Lock lock;
  frame_ = 0;
  cutTick_.store(~0ull, std::memory_order_relaxed);
  steerTick_.store(~0ull, std::memory_order_relaxed);
  tickCounters_.clear();
  nodeDraws_.store(0, std::memory_order_relaxed);
  tickNodeDraws_ = 0;
  drawTickDue_ = true;
  swapTickDue_ = true;
}

} // namespace bd::engine
