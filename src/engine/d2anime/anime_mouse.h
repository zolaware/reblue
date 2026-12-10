/**
 * @file    engine/d2anime/anime_mouse.h
 * @brief       Hover-to-move the menu cursor, for both of the engine's lists.
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 * @license     BSD 3-Clause - see LICENSE
 */
#pragma once

#include <atomic>
#include <functional>

#include <rex/types.h>

#include "engine/d2anime/anime_menu.h"
#include "engine/d2anime/command_select_task.h"
#include "engine/input/actions.h"
#include "engine/task.h"

namespace bd::engine {

// Drives both of the engine's list widgets: AnimeMenu, the CSV template one
// behind every camp and config screen, and CommandSelectTask, the battle
// command menus, the yes/no popup and the gimmick and event selects. They share
// only their arbitration, one pointer and one pad over one cursor.
//
// Observe and act are split across a frame boundary. Acting from inside the
// tick would put a cursor write in the middle of the engine's own cursor
// bookkeeping.
class MenuMouse {
public:
  static MenuMouse &Get();

  // From the AnimeMenu_Update hook, once per live menu per frame. No engine
  // calls, no mutation.
  void Observe(u32 menuVA);
  void ObserveCommandSelect(u32 taskVA);

  // Once per engine frame from bdInputSystemUpdate. Publishes the input
  // owner, then applies whatever the previous frame observed.
  void BeginFrame();

  InputOwner Owner() const;

  // True while a d2anime menu has input focus. Published by the AnimeMenu_Update
  // hook.
  bool MenuOwnsInput() const;

  // True while mouse look holds the pointer. That needs the mouse on, and no
  // menu or host window that wants the cursor.
  bool LookActive() const;
  void UpdateMouseLook();

  // Whether the pointer, rather than the pad, currently owns the cursor. The
  // pad takes it back through the setter.
  bool MouseHasCursor() const;
  void SetMouseHasCursor(bool has) { mouseHasCursor_ = has; }

  // Pointer menus are on and the pointer holds the cursor. Every screen that
  // acts on a click opens with this.
  bool PointerActive() const;

  // For a surface that is neither list, naming the owner its input belongs
  // to. The battle's target step is the case.
  void MarkInputOwned(InputOwner owner) { owned_ |= OwnerBit(owner); }

  bool Claim(InputOwner owner, bool padMoved);

  void PlayCursorMove() const;

  bool Moved(u32 menuVA) const { return movedMenu_.Is(menuVA); }

  static bool CursorInMenuSpace(f32 &x, f32 &y);

  // A list whose entries are not all selectable installs this and the pointer
  // refuses to park on one it rejects. The settings pages are the case: their
  // section titles are entries so they scroll with the rows they title.
  using RowFilter = std::function<bool(u32 listVA, int index)>;
  void SetRowFilter(RowFilter filter) { rowFilter_ = std::move(filter); }
  bool RowSelectable(u32 listVA, int index) const {
    return !rowFilter_ || rowFilter_(listVA, index);
  }

  // Detents seen this engine frame, drained by the read. BeginFrame overwrites
  // rather than accumulates, so a spin nobody reads is discarded instead of
  // banking for whichever screen opens next.
  int TakeWheelDetents();

  // True while the pointer holds the engine's scrollbar. The confirm button is
  // the grab, so the button layer swallows it for as long as this stands.
  bool DraggingScrollbar() const { return static_cast<bool>(dragList_); }

  // The pointer's left button going down this tick, which is also a confirm.
  // A screen with a surface beside its focused list reads it before the
  // engine does. False once spent, for a press the scrollbar holds, and for a
  // tick carrying a forced press.
  bool Clicked() const;

  // The click went to the caller's own surface. The engine reads the confirm
  // as unpressed for the rest of the tick, and the action stays released
  // until the button is let go.
  void SpendClick();
  bool ClickSpent() const { return clickSpent_; }

  // Moves a focused list's cursor the way hover does. A list without focus is
  // left alone.
  void Select(const AnimeMenu &menu, int index);

  // Takes the cursor from hover the way a pad press does and anchors the
  // reclaim guard where the pointer sits: a spin jiggles the mouse a pixel or
  // two, which must not count as the deliberate move that hands hover it back.
  void ArmWheelGuard();

  // After the title unloaded. Releases every menu handle and the row filter
  // and returns the pointer state to its startup values.
  void Reset();

private:
  // Walks the focused list a row at a time while the pointer is held above or
  // below its rows, which reaches entries outside the scroll window.
  void EdgeScroll(u32 va, bool commandSelect);
  void WheelScroll(u32 va, int detents, bool commandSelect);

  // Grabs the scrollbar the engine draws beside a list too long for its window,
  // and follows the pointer with it. The one motion neither hover nor the wheel
  // can make: they walk the cursor a row at a time, while the bar names a
  // scroll position outright.
  void ScrollbarDrag(u32 va);
  void ApplyScroll(u32 va, int offset);

  // The entry nearest index the list will let the cursor park on, searched
  // outward without leaving the window [lo, hi). Negative when the whole
  // window is unselectable.
  int SelectableNear(u32 va, int index, int lo, int hi) const;

  // Revalidates the recorded VA first: the list may have been torn down since
  // it was observed.
  void Apply(u32 va, int index, bool commandSelect);

  // Ticks of bdInputSystemUpdate, so thirtieths of a second. One step fires
  // as the pointer enters the band, then the hold repeats.
  static constexpr int kEdgeScrollDelay = 10;
  static constexpr int kEdgeScrollInterval = 3;

  void PublishOwner(OwnerMask marked);

  MenuMouse() = default;
  MenuMouse(const MenuMouse &) = delete;
  MenuMouse &operator=(const MenuMouse &) = delete;

  RowFilter rowFilter_;
  OwnerMask owned_ = 0;
  std::atomic<InputOwner> owner_{InputOwner::Field};
  std::atomic<bool> menuOwnsInput_{false};
  bool mouseHasCursor_ = false;
  int wheel_ = 0;

  // One slot per widget so a popup over a list cannot lose its candidate to
  // whichever hook ran second. A command select wins the frame, being modal.
  AnimeMenu focusedMenu_;
  CommandSelectTask focusedSelect_;
  AnimeMenu pendingMenu_;
  AnimeMenu movedMenu_;
  int pendingIndex_ = -1;
  CommandSelectTask pendingSelect_;
  int pendingSelectIndex_ = -1;

  Task edgeList_;
  bool edgeSelect_ = false;
  int edgeDir_ = 0;
  int edgeFrames_ = 0;

  // The menu whose bar is held, and where inside the thumb it was grabbed, so
  // the thumb keeps its grip on the pointer rather than jumping to center on
  // it. Empty when nothing is held.
  Task dragList_;
  f32 dragGrab_ = 0.0f;
  bool buttonWasDown_ = false;
  bool clickSpent_ = false;

  // Where the pointer sat when the wheel last scrolled, in window pixels.
  bool wheelGuard_ = false;
  f32 wheelGuardX_ = 0.0f;
  f32 wheelGuardY_ = 0.0f;
};

} // namespace bd::engine
