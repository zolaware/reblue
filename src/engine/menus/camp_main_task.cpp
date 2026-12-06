/**
 * @file    engine/menus/camp_main_task.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#include "engine/menus/camp_main_task.h"

#include <cstddef>

#include <rex/ppc/hook.h>
#include <rex/ppc/midasm.h>
#include <rex/types.h>

#include "core/guest_global.h"
#include "core/memory_helpers.h"
#include "engine/d2anime/anime_mouse.h"
#include "engine/d2anime/anime_var.h"
#include "engine/game.h"
#include "engine/input/action_state.h"
#include "engine/input/actions.h"
#include "engine/menus/config_layout.h"

namespace bd::engine {

namespace addr {
REX_GUEST_GLOBAL(be_u32, kCampMainTask, 0x82DC9A34);
} // namespace addr

namespace {

constexpr size_t kTopMenuSlot = 2;
constexpr size_t kPartyPanelRows = 5;

// One member's window. PartyPanel_PopulateFromRoster keeps the rows in slot
// order, slotId / 10 - 1, and stacks the shown ones by moving their pos.
struct PartyPanelRow_t {
  /* 0x000 */ be_u32 posVar; // the row template's 'pos', x y w h pri
  /* 0x004 */ u8 unk_0x004[0x13C];
  /* 0x140 */ be_u32 varBag;
  /* 0x144 */ be_u32 member; // PlyTask
  /* 0x148 */ be_u32 shown;
  /* 0x14C */ be_i32 order;
  /* 0x150 */ u8 unk_0x150[0x10];
};
static_assert(offsetof(PartyPanelRow_t, varBag) == 0x140);
static_assert(offsetof(PartyPanelRow_t, member) == 0x144);
static_assert(offsetof(PartyPanelRow_t, shown) == 0x148);
static_assert(offsetof(PartyPanelRow_t, order) == 0x14C);
static_assert(sizeof(PartyPanelRow_t) == 0x160);

struct PartyPanel_t {
  /* 0x000 */ be_u32 layoutBag;
  /* 0x004 */ PartyPanelRow_t rows[kPartyPanelRows];
  /* 0x6E4 */ u8 unk_0x6E4[0x748 - 0x6E4];
};
static_assert(offsetof(PartyPanel_t, rows) == 0x004);
static_assert(sizeof(PartyPanel_t) == 0x748);

struct CampMainTask_t {
  /* 0x0000 */ u8 unk_0x0000[0x6C];
  /* 0x006C */ be_u32 state;
  /* 0x0070 */ u8 unk_0x0070[0x08];
  /* 0x0078 */ be_u32 layouts[CampMainTask::kLayoutCount];
  /* 0x00B8 */ u8 unk_0x00B8[0x0C];
  // L_top.csv's pc01 to pc05, the list Camp_MainTask_CycleLeaderLBRB
  // repopulates.
  /* 0x00C4 */ PartyPanel_t party;
  /* 0x080C */ u8 unk_0x080C[0x16AC - 0x080C];
  /* 0x16AC */ be_u32 ftrTask;
};
static_assert(offsetof(CampMainTask_t, state) == 0x6C);
static_assert(offsetof(CampMainTask_t, layouts) == 0x78);
static_assert(offsetof(CampMainTask_t, party) == 0xC4);
static_assert(offsetof(CampMainTask_t, ftrTask) == 0x16AC);

struct CampFtrTask_t {
  /* 0x0000 */ u8 _pad0000[0x78];
  /* 0x0078 */ be_u32 layout;
};
static_assert(offsetof(CampFtrTask_t, layout) == 0x78);

// Camp_MainTask_CycleLeaderLBRB steps to the next slot id that can lead and
// rotates the marching party until that member heads it. A click forces one
// NextLeader press and the hook below swaps the step's pick for the clicked
// member, so the rotation, the leader global, the voice stop, the sound and
// the panel rebuild all stay the stock ones. Rotation keeps the cyclic order,
// so the result is the same as pressing until the member leads.
struct LeaderClick {
  u32 slotId = 0;
  int ticks = 0;
};

// The press lands on the poll after the click.
constexpr int kLeaderClickTicks = 2;

LeaderClick g_leaderClick;

// On the top menu only. The camp Config page draws its own.
VersionFootnote g_footnote;

void ClickPartyMember(const CampMainTask &camp) {
  MenuMouse &mouse = MenuMouse::Get();
  if (camp.State() != CampMainState::TopMenu || !camp.TopMenu().IsVisible() ||
      !mouse.Clicked())
    return;

  f32 x = 0.0f;
  f32 y = 0.0f;
  if (!MenuMouse::CursorInMenuSpace(x, y))
    return;
  const PlyTask member = camp.PartyMemberAt(x, y);
  if (!member)
    return;

  mouse.SpendClick();
  if (Game::Get().FieldPlayerEntity().Leader().Is(member.Address()) ||
      !member.Chara().CanLead())
    return;
  InputActions::Get().Force(Action::NextLeader);
  g_leaderClick = LeaderClick{member.Chara().SlotId(), kLeaderClickTicks};
}

void ExpireLeaderClick() {
  if (g_leaderClick.ticks > 0 && --g_leaderClick.ticks == 0)
    g_leaderClick = LeaderClick{};
}

// Zero when nothing is waiting, or when the member left the marching party,
// which would leave the rotation looking for them forever.
u32 TakeLeaderClick() {
  const u32 slotId = g_leaderClick.slotId;
  g_leaderClick = LeaderClick{};
  if (!slotId)
    return 0;
  for (const PlyTask &member : Game::Get().FieldPlayerEntity().Party()) {
    const Player chara = member.Chara();
    if (chara.SlotId() == slotId)
      return chara.CanLead() ? slotId : 0;
  }
  return 0;
}

} // namespace

D2AnimeTask CampFtrTask::Layout() const {
  const auto *self = Self<CampFtrTask_t>();
  return D2AnimeTask(self ? static_cast<u32>(self->layout) : 0);
}

CampMainTask CampMainTask::Get() {
  return CampMainTask(mem::global_load(addr::kCampMainTask));
}

CampMainState CampMainTask::State() const {
  const auto *self = Self<CampMainTask_t>();
  return static_cast<CampMainState>(self ? static_cast<u32>(self->state) : 0);
}

PlyTask CampMainTask::PartyMemberAt(f32 x, f32 y) const {
  const auto *self = Self<CampMainTask_t>();
  if (!self)
    return PlyTask();
  for (const PartyPanelRow_t &row : self->party.rows) {
    if (static_cast<u32>(row.shown) == 0)
      continue;
    const auto *pos = mem::try_at<AnimeVar_t>(static_cast<u32>(row.posVar));
    if (!pos)
      continue;
    const f32 left = pos->element[0];
    const f32 top = pos->element[1];
    const f32 width = pos->element[2];
    const f32 height = pos->element[3];
    if (x >= left && x < left + width && y >= top && y < top + height)
      return PlyTask(static_cast<u32>(row.member));
  }
  return PlyTask();
}

D2AnimeTask CampMainTask::Layout(size_t i) const {
  const auto *self = Self<CampMainTask_t>();
  if (!self || i >= kLayoutCount)
    return D2AnimeTask();
  return D2AnimeTask(static_cast<u32>(self->layouts[i]));
}

D2AnimeTask CampMainTask::TopMenu() const { return Layout(kTopMenuSlot); }

CampFtrTask CampMainTask::Ftr() const {
  const auto *self = Self<CampMainTask_t>();
  return CampFtrTask(self ? static_cast<u32>(self->ftrTask) : 0);
}

} // namespace bd::engine

REX_DETOUR(bdCampMainTaskConstruct, u32, (u32 taskVA, u32 parent)) {
  const u32 result = original(taskVA, parent);
  bd::engine::g_footnote.Load(bd::engine::CampMainTask(taskVA));
  return result;
}

REX_DETOUR(Camp__MainTask__Update, void, (u32 taskVA)) {
  const bd::engine::CampMainTask camp(taskVA);
  bd::engine::ClickPartyMember(camp);
  original(taskVA);
  bd::engine::ExpireLeaderClick();
  bd::engine::g_footnote.Show(camp.State() ==
                              bd::engine::CampMainState::TopMenu);
}

// The cycle's pick, in r31, before it is compared with the current leader's
// slot id in r10.
REX_MIDASM_HOOK(bdCampLeaderPickHook, (PPCRegister & r31)) {
  const u32 slotId = bd::engine::TakeLeaderClick();
  if (slotId)
    r31.u64 = slotId;
}
REX_MIDASM_AT(bdCampLeaderPickHook, 0x822D8180, before, r31);

// The Warp screen's blocked state reads Confirm and Cancel through
// bdInputCheckButton after Camp_Warp_SetState cleared the warp menu's
// activeFlag, so no focused AnimeMenu marks the menu owner there.
REX_MIDASM_HOOK(bdCampWarpBlockedInputHook, ()) {
  bd::engine::MenuMouse::Get().MarkInputOwned(bd::engine::InputOwner::Menu);
}
REX_MIDASM_AT(bdCampWarpBlockedInputHook, 0x822EC094, before);
