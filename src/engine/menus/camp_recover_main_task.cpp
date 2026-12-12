/**
 * @file    engine/menus/camp_recover_main_task.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#include "engine/menus/camp_recover_main_task.h"

#include <cstddef>
#include <optional>

#include <rex/ppc/hook.h>
#include <rex/types.h>

#include "core/memory_helpers.h"
#include "engine/d2anime/anime_mouse.h"
#include "engine/input/action_state.h"
#include "engine/input/actions.h"

namespace bd::engine {

namespace {

constexpr size_t kLayoutCount = 7;
constexpr size_t kMenuSlotCount = 8;

struct CampRecoverMainTask_t {
  /* 0x00 */ u8 unk_0x00[0x70];
  /* 0x70 */ be_u32 state;
  // Entered once the wait state that precedes it ends.
  /* 0x74 */ be_u32 nextState;
  /* 0x78 */ u8 unk_0x78[0x04];
  /* 0x7C */ be_u32 layouts[kLayoutCount];
  // Indexed by state.
  /* 0x98 */ be_u32 menus[kMenuSlotCount];
};
static_assert(offsetof(CampRecoverMainTask_t, state) == 0x70);
static_assert(offsetof(CampRecoverMainTask_t, nextState) == 0x74);
static_assert(offsetof(CampRecoverMainTask_t, layouts) == 0x7C);
static_assert(offsetof(CampRecoverMainTask_t, menus) == 0x98);

struct HeaderRect {
  f32 x, y, w, h;

  bool Contains(f32 px, f32 py) const {
    return px >= x && px < x + w && py >= y && py < y + h;
  }
};

// The ItmBtn and MgcBtn headers L_rvr_top.csv draws above the two lists.
struct CampRecoverDefaults {
  // Copied from d2anime\camp\rvr\L_rvr_itm_btn.csv, pos line 2 and window
  // line 9.
  HeaderRect useItemHeader = {240.0f, 101.0f, 180.0f, 32.0f};
  // Copied from d2anime\camp\rvr\L_rvr_mgc_btn.csv, pos line 2 and window
  // line 8.
  HeaderRect castSpellHeader = {763.0f, 101.0f, 175.0f, 32.0f};
};

constexpr CampRecoverDefaults kDefaults{};

// The stock switch is a Right press while the item list holds the pad and a
// Left press while the caster list does. Camp__Recover__MainTask__Update
// reads it off the focused list's input bits, so the press Force queues for
// the next poll reaches the screen a tick or two later, whichever tick the
// list rebuilds its bits on. Pressing it rather than writing the state keeps
// both stock gates, among them the item list rebuilding on the way back and
// refusing the switch with the error sound when it comes back empty.
struct SideSwitch {
  Task task;
  CampRecoverState to = CampRecoverState::UseItem;
  int index = -1;
  int ticks = 0;
  bool landed = false;
};

// Long enough for the switch to finish and for the new list's open animation,
// through which the list does not take focus.
constexpr int kSideSwitchTicks = 30;

struct HostState {
  SideSwitch sideSwitch;
};

std::optional<HostState> g_host;

void ClickInactiveSide(const CampRecoverMainTask &task) {
  MenuMouse &mouse = MenuMouse::Get();
  if (!mouse.Clicked())
    return;

  CampRecoverState to;
  Action press;
  const HeaderRect *header;
  switch (task.State()) {
  case CampRecoverState::UseItem:
    to = CampRecoverState::CastSpell;
    press = Action::NavRight;
    header = &kDefaults.castSpellHeader;
    break;
  case CampRecoverState::CastSpell:
    to = CampRecoverState::UseItem;
    press = Action::NavLeft;
    header = &kDefaults.useItemHeader;
    break;
  default:
    return;
  }

  const AnimeMenu other = task.Menu(to);
  if (!other || !other.IsVisible())
    return;

  f32 x = 0.0f;
  f32 y = 0.0f;
  if (!MenuMouse::CursorInMenuSpace(x, y))
    return;
  AnimeMenu::Cell cell{};
  const bool onRow = other.CellAt(x, y, cell);
  if (!onRow && !header->Contains(x, y))
    return;

  mouse.SpendClick();
  InputActions::Get().Force(press);
  g_host->sideSwitch = SideSwitch{task, to, onRow ? cell.index : -1,
                                  kSideSwitchTicks, false};
}

void FinishSideSwitch(const CampRecoverMainTask &task) {
  if (!g_host->sideSwitch.task.Is(task.Address()))
    return;
  const bool there = task.State() == g_host->sideSwitch.to;
  if (g_host->sideSwitch.landed && !there) {
    g_host->sideSwitch = SideSwitch{};
    return;
  }
  if (there) {
    g_host->sideSwitch.landed = true;
    const AnimeMenu menu = task.Menu(g_host->sideSwitch.to);
    if (g_host->sideSwitch.index < 0 || menu.HasFocus()) {
      if (g_host->sideSwitch.index >= 0)
        MenuMouse::Get().Select(menu, g_host->sideSwitch.index);
      g_host->sideSwitch = SideSwitch{};
      return;
    }
  }
  if (--g_host->sideSwitch.ticks <= 0)
    g_host->sideSwitch = SideSwitch{};
}

} // namespace

void CampRecoverMainTask::AttachTitle() { g_host.emplace(); }

void CampRecoverMainTask::DetachTitle() { g_host.reset(); }

CampRecoverState CampRecoverMainTask::State() const {
  const auto *self = Self<CampRecoverMainTask_t>();
  return static_cast<CampRecoverState>(self ? static_cast<u32>(self->state)
                                            : 0);
}

AnimeMenu CampRecoverMainTask::Menu(CampRecoverState state) const {
  const auto *self = Self<CampRecoverMainTask_t>();
  const auto slot = static_cast<size_t>(state);
  if (!self || slot >= kMenuSlotCount)
    return AnimeMenu();
  return AnimeMenu(static_cast<u32>(self->menus[slot]));
}

} // namespace bd::engine

REX_DETOUR(Camp__Recover__MainTask__Update, void, (u32 taskVA)) {
  const bd::engine::CampRecoverMainTask task(taskVA);
  bd::engine::ClickInactiveSide(task);
  original(taskVA);
  bd::engine::FinishSideSwitch(task);
}
