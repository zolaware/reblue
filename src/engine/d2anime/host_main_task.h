/**
 * @file    engine/d2anime/host_main_task.h
 * @brief   The host side of a screen shaped like the engine's camp screens.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause - see LICENSE
 */
#pragma once

#include <atomic>
#include <chrono>
#include <cstddef>
#include <functional>
#include <initializer_list>
#include <type_traits>
#include <vector>

#include <rex/types.h>

#include "engine/d2anime/anime_menu.h"
#include "engine/d2anime/d2anime_task.h"
#include "engine/d2anime/sysmes.h"
#include "engine/task.h"

namespace bd::engine {

// A screen laid out the way Camp::Recover::MainTask lays out its own. It holds
// a state, D2AnimeTask layouts loaded hidden under a parent, and AnimeMenu
// handles resolved from a table of layout slot and menu name once the layouts
// parse (Camp__Recover__MainTask__Init).
class HostMainTask {
public:
  struct MenuSlot {
    size_t layout;
    const char *name;
  };

  enum class InitStatus { Waiting, Ready, Failed };

  // An optional layout that does not load leaves its slot empty, and Init
  // does not wait on it.
  enum class Need { Required, Optional };

  HostMainTask(const HostMainTask &) = delete;
  HostMainTask &operator=(const HostMainTask &) = delete;

  // Safe from any thread.
  u32 CurrentState() const { return state_.load(); }

protected:
  HostMainTask() = default;
  ~HostMainTask() = default;

  // Takes effect immediately, inside Update or out, so the rest of a Step
  // sees the new state.
  void SetState(u32 next) { state_.store(next); }
  template <class E>
    requires std::is_enum_v<E>
  void SetState(E next) {
    SetState(static_cast<u32>(next));
  }

  static constexpr int kNoFrameLimit = 0;

  // Releases what was loaded and loads each CSV hidden under parent, the
  // reveal left to the screen. False when one does not load. Init gives up
  // after frameLimit polls or once timeLimit has passed since the load,
  // whichever is set and comes first.
  bool Load(const Task &parent, std::initializer_list<const char *> csvPaths,
            std::initializer_list<MenuSlot> menus,
            int frameLimit = kNoFrameLimit,
            std::chrono::milliseconds timeLimit = {});

  // Loads one more CSV hidden under parent into the next layout slot, for a
  // screen that loads its layouts over several ticks. Init waits on it unless
  // it is optional. False when it does not load.
  bool AddLayout(const Task &parent, const char *csvPath,
                 Need need = Need::Required);

  // Polls the load once per tick until it reports Ready. It reports Waiting
  // until every required layout has parsed and every menu in the table
  // resolves. It reports Failed when no required layout is loaded, when one
  // is gone, or when still waiting past a limit. A menu not found is looked
  // up again on the next poll.
  InitStatus Init();

  bool IsReady() const { return ready_; }

  // Runs PreUpdate, the parent update when there is one, and Step.
  void Update(const std::function<void()> &parentUpdate = {});

  // Flags the parent update reads, such as a menu's active flag, which have
  // to be set before it drives the AnimeMenu updates.
  virtual void PreUpdate() {}

  // One tick of the screen's state switch. It runs after the parent update,
  // so it sees each menu's cursor where the engine moved it this tick.
  virtual void Step() = 0;

  D2AnimeTask Layout(size_t i) const;
  AnimeMenu Menu(size_t i) const;
  size_t LayoutCount() const { return layouts_.size(); }

  // Every layout shown and its timeline restarted.
  void Reveal();

  // The menu shown, given the pad and the cursor sprite.
  void Focus(size_t menu);

  D2AnimeCursor &Cursor() { return cursor_; }
  SelMesWinTask &ConfirmPopup() { return confirm_; }
  NormMesWinTask &NoticePopup() { return notice_; }

  // Kills the popups and the layouts, which takes their menus with them.
  void Close();

  // Kills the popups and hides every layout and menu, keeping them loaded for
  // a screen reused across visits. The next Init reports Ready immediately.
  void Hide();

  // After the title unloaded. Releases every handle without touching engine
  // memory and returns to state zero.
  void Reset();

private:
  struct LayoutSlot {
    D2AnimeTask layout;
    Need need;
  };

  // Every required layout parsed and every menu in the table found.
  bool Resolve();
  void ReleaseHandles();

  std::atomic<u32> state_{0};
  std::vector<LayoutSlot> layouts_;
  std::vector<MenuSlot> menuTable_;
  std::vector<AnimeMenu> menus_;
  int loadFrames_ = 0;
  int loadFrameLimit_ = kNoFrameLimit;
  u64 loadStartMs_ = 0;
  std::chrono::milliseconds loadTimeLimit_{};
  bool ready_ = false;
  D2AnimeCursor cursor_;
  SelMesWinTask confirm_;
  NormMesWinTask notice_;
};

} // namespace bd::engine
