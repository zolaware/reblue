/**
 * @file    engine/d2anime/host_main_task.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause - see LICENSE
 */
#include "engine/d2anime/host_main_task.h"

#include <rex/chrono.h>

namespace bd::engine {

bool HostMainTask::Load(const Task &parent,
                        std::initializer_list<const char *> csvPaths,
                        std::initializer_list<MenuSlot> menus, int frameLimit,
                        std::chrono::milliseconds timeLimit) {
  layouts_.clear();
  menuTable_.assign(menus);
  menus_.assign(menuTable_.size(), AnimeMenu());
  loadFrames_ = 0;
  loadFrameLimit_ = frameLimit;
  loadStartMs_ = rex::Clock::QueryHostUptimeMillis();
  loadTimeLimit_ = timeLimit;
  ready_ = false;
  cursor_.Reset();
  for (const char *csv : csvPaths)
    if (!AddLayout(parent, csv))
      return false;
  return true;
}

bool HostMainTask::AddLayout(const Task &parent, const char *csvPath,
                             Need need) {
  const D2AnimeTask layout =
      D2AnimeTask::Load(parent, csvPath, D2AnimeTask::Reveal::Held);
  if (!layout && need == Need::Required)
    return false;
  layouts_.push_back({layout, need});
  ready_ = false;
  return static_cast<bool>(layout);
}

bool HostMainTask::Resolve() {
  for (const LayoutSlot &slot : layouts_)
    if (slot.need == Need::Required && !slot.layout.IsReady())
      return false;
  bool resolved = true;
  for (size_t i = 0; i < menuTable_.size(); ++i) {
    const MenuSlot &slot = menuTable_[i];
    menus_[i] = Layout(slot.layout).FindMenu(slot.name);
    if (!menus_[i])
      resolved = false;
  }
  return resolved;
}

HostMainTask::InitStatus HostMainTask::Init() {
  if (ready_)
    return InitStatus::Ready;
  ++loadFrames_;
  bool loaded = false;
  for (const LayoutSlot &slot : layouts_) {
    if (slot.need != Need::Required)
      continue;
    if (!slot.layout)
      return InitStatus::Failed;
    loaded = true;
  }
  if (!loaded)
    return InitStatus::Failed;
  if (Resolve()) {
    ready_ = true;
    return InitStatus::Ready;
  }
  if (loadFrameLimit_ != kNoFrameLimit && loadFrames_ > loadFrameLimit_)
    return InitStatus::Failed;
  if (loadTimeLimit_.count() > 0) {
    const std::chrono::milliseconds elapsed(
        rex::Clock::QueryHostUptimeMillis() - loadStartMs_);
    if (elapsed >= loadTimeLimit_)
      return InitStatus::Failed;
  }
  return InitStatus::Waiting;
}

void HostMainTask::Update(const std::function<void()> &parentUpdate) {
  PreUpdate();
  if (parentUpdate)
    parentUpdate();
  Step();
}

D2AnimeTask HostMainTask::Layout(size_t i) const {
  return i < layouts_.size() ? layouts_[i].layout : D2AnimeTask();
}

AnimeMenu HostMainTask::Menu(size_t i) const {
  return i < menus_.size() ? menus_[i] : AnimeMenu();
}

void HostMainTask::Reveal() {
  for (LayoutSlot &slot : layouts_)
    slot.layout.SetVisibleAndPlay(true);
}

void HostMainTask::Focus(size_t menu) {
  AnimeMenu m = Menu(menu);
  m.SetVisibleAndPlay(true);
  m.SetActive(true);
  m.AttachCursor();
}

void HostMainTask::ReleaseHandles() {
  layouts_.clear();
  menus_.clear();
  menuTable_.clear();
  ready_ = false;
}

void HostMainTask::Close() {
  confirm_.Kill();
  notice_.Kill();
  for (LayoutSlot &slot : layouts_)
    slot.layout.Kill();
  ReleaseHandles();
}

void HostMainTask::Hide() {
  confirm_.Kill();
  notice_.Kill();
  for (LayoutSlot &slot : layouts_)
    slot.layout.SetVisibleAndPlay(false);
  for (AnimeMenu &menu : menus_)
    menu.SetVisibleAndPlay(false);
}

void HostMainTask::Reset() {
  confirm_.Reset();
  notice_.Reset();
  ReleaseHandles();
  cursor_.Reset();
  loadFrames_ = 0;
  SetState(0);
}

} // namespace bd::engine
