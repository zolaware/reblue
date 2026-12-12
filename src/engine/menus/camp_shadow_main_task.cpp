/**
 * @file    engine/menus/camp_shadow_main_task.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#include "engine/menus/camp_shadow_main_task.h"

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

constexpr size_t kLayoutCount = 13;
constexpr size_t kMenuSlotCount = 7;

struct CampShadowMainTask_t {
  /* 0x0000 */ u8 unk_0x0000[0x6C];
  /* 0x006C */ be_u32 state;
  /* 0x0070 */ u8 unk_0x0070[0x148C - 0x0070];
  /* 0x148C */ be_u32 skillEntry;
  /* 0x1490 */ u8 unk_0x1490[0x15F0 - 0x1490];
  /* 0x15F0 */ be_u32 layouts[kLayoutCount];
  // Indexed by state.
  /* 0x1624 */ be_u32 menus[kMenuSlotCount];
};
static_assert(offsetof(CampShadowMainTask_t, state) == 0x6C);
static_assert(offsetof(CampShadowMainTask_t, skillEntry) == 0x148C);
static_assert(offsetof(CampShadowMainTask_t, layouts) == 0x15F0);
static_assert(offsetof(CampShadowMainTask_t, menus) == 0x1624);

// A click on another portrait while the class list holds the pad, replayed as
// the stock Cancel, move, Confirm. The class list's Cancel drops back to the
// portraits, and the portraits' Confirm rebinds the character and reopens the
// class list on that character's own class, which
// Camp__Shadow__MainTask__SetState does on the way out of the portrait state.
// Writing the state directly would skip both transitions.
enum class SwitchStep : u8 {
  None,
  BackOut,
  Confirm,
};

struct CharacterSwitch {
  Task task;
  int index = -1;
  SwitchStep step = SwitchStep::None;
  int ticks = 0;
};

// Each step takes effect a tick after Force queues its press, and the
// portraits' open animation keeps them from taking focus for a few ticks more.
constexpr int kCharacterSwitchTicks = 30;

struct HostState {
  CharacterSwitch characterSwitch;
};

std::optional<HostState> g_host;

void ClickPortrait(const CampShadowMainTask &task) {
  MenuMouse &mouse = MenuMouse::Get();
  if (!mouse.Clicked() || g_host->characterSwitch.step != SwitchStep::None)
    return;
  if (task.State() != CampShadowState::Class || task.SkillEntry())
    return;

  const AnimeMenu portraits = task.Menu(CampShadowState::Character);
  if (!portraits || !portraits.IsVisible())
    return;

  f32 x = 0.0f;
  f32 y = 0.0f;
  if (!MenuMouse::CursorInMenuSpace(x, y))
    return;
  AnimeMenu::Cell cell{};
  if (!portraits.CellAt(x, y, cell))
    return;

  mouse.SpendClick();
  if (cell.index == portraits.CursorIndex())
    return;
  InputActions::Get().Force(Action::Cancel);
  g_host->characterSwitch = CharacterSwitch{
      task, cell.index, SwitchStep::BackOut, kCharacterSwitchTicks};
}

void AdvanceCharacterSwitch(const CampShadowMainTask &task) {
  if (g_host->characterSwitch.step == SwitchStep::None)
    return;
  if (!g_host->characterSwitch.task.Is(task.Address())) {
    g_host->characterSwitch = CharacterSwitch{};
    return;
  }

  const CampShadowState state = task.State();
  if (state != CampShadowState::Character && state != CampShadowState::Class) {
    g_host->characterSwitch = CharacterSwitch{};
    return;
  }

  if (g_host->characterSwitch.step == SwitchStep::BackOut &&
      state == CampShadowState::Character) {
    const AnimeMenu portraits = task.Menu(CampShadowState::Character);
    if (portraits.HasFocus()) {
      MenuMouse::Get().Select(portraits, g_host->characterSwitch.index);
      InputActions::Get().Force(Action::Confirm);
      g_host->characterSwitch.step = SwitchStep::Confirm;
    }
  } else if (g_host->characterSwitch.step == SwitchStep::Confirm &&
             state == CampShadowState::Class) {
    g_host->characterSwitch = CharacterSwitch{};
    return;
  }

  if (--g_host->characterSwitch.ticks <= 0)
    g_host->characterSwitch = CharacterSwitch{};
}

} // namespace

void CampShadowMainTask::AttachTitle() { g_host.emplace(); }

void CampShadowMainTask::DetachTitle() { g_host.reset(); }

CampShadowState CampShadowMainTask::State() const {
  const auto *self = Self<CampShadowMainTask_t>();
  return static_cast<CampShadowState>(self ? static_cast<u32>(self->state)
                                           : 0);
}

bool CampShadowMainTask::SkillEntry() const {
  const auto *self = Self<CampShadowMainTask_t>();
  return self && static_cast<u32>(self->skillEntry) != 0;
}

AnimeMenu CampShadowMainTask::Menu(CampShadowState state) const {
  const auto *self = Self<CampShadowMainTask_t>();
  const auto slot = static_cast<size_t>(state);
  if (!self || slot >= kMenuSlotCount)
    return AnimeMenu();
  return AnimeMenu(static_cast<u32>(self->menus[slot]));
}

} // namespace bd::engine

REX_DETOUR(Camp__Shadow__MainTask__Update, void, (u32 taskVA)) {
  const bd::engine::CampShadowMainTask task(taskVA);
  bd::engine::ClickPortrait(task);
  original(taskVA);
  bd::engine::AdvanceCharacterSwitch(task);
}
