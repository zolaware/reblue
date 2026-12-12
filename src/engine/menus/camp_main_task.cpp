/**
 * @file    engine/menus/camp_main_task.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#include "engine/menus/camp_main_task.h"

#include <cstddef>
#include <optional>

#include <rex/ppc/hook.h>
#include <rex/ppc/midasm.h>
#include <rex/types.h>

#include "core/mem.h"
#include "engine/chara/field_player_entity.h"
#include "engine/d2anime/anime_layout.h"
#include "engine/d2anime/anime_mouse.h"
#include "engine/d2anime/anime_var.h"
#include "engine/db/game_tables.h"
#include "engine/game/game.h"
#include "engine/input/action_state.h"
#include "engine/input/actions.h"
#include "engine/menus/config_layout.h"
#include "engine/save/play_record.h"
#include "engine/script/script_man_task.h"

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
REX_STATIC_ASSERT_SIZE(PartyPanelRow_t, 0x160);

struct PartyPanel_t {
  /* 0x000 */ be_u32 layoutBag;
  /* 0x004 */ PartyPanelRow_t rows[kPartyPanelRows];
  /* 0x6E4 */ u8 unk_0x6E4[0x748 - 0x6E4];
};
static_assert(offsetof(PartyPanel_t, rows) == 0x004);
REX_STATIC_ASSERT_SIZE(PartyPanel_t, 0x748);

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
  /* 0x16B0 */ u8 unk_0x16B0[0x16C8 - 0x16B0];
  /* 0x16C8 */ be_u32 dataTask;
};
static_assert(offsetof(CampMainTask_t, state) == 0x6C);
static_assert(offsetof(CampMainTask_t, layouts) == 0x78);
static_assert(offsetof(CampMainTask_t, party) == 0xC4);
static_assert(offsetof(CampMainTask_t, ftrTask) == 0x16AC);
static_assert(offsetof(CampMainTask_t, dataTask) == 0x16C8);

struct ItmConvEntry_t {
  /* 0x00 */ be_u32 itemId;
  /* 0x04 */ be_u32 number;
  /* 0x08 */ be_u32 category;
};
static_assert(offsetof(ItmConvEntry_t, itemId) == 0x00);
static_assert(offsetof(ItmConvEntry_t, number) == 0x04);
static_assert(offsetof(ItmConvEntry_t, category) == 0x08);
REX_STATIC_ASSERT_SIZE(ItmConvEntry_t, 0x0C);

// bdItmConvLoad fills a vector of ItmConvEntry_t pointers, first and last.
// The ene_dic parser fills a vector of entry pointers, each entry starting
// with the enemy id.
struct CampDataTask_t {
  /* 0x000 */ u8 unk_0x000[0x158];
  /* 0x158 */ be_u32 itmConvVector;
  /* 0x15C */ be_u32 itmConvFirst;
  /* 0x160 */ be_u32 itmConvLast;
  /* 0x164 */ u8 unk_0x164[0x168 - 0x164];
  /* 0x168 */ be_u32 enemyDicVector;
  /* 0x16C */ be_u32 enemyDicFirst;
  /* 0x170 */ be_u32 enemyDicLast;
};
static_assert(offsetof(CampDataTask_t, itmConvVector) == 0x158);
static_assert(offsetof(CampDataTask_t, itmConvFirst) == 0x15C);
static_assert(offsetof(CampDataTask_t, itmConvLast) == 0x160);
static_assert(offsetof(CampDataTask_t, enemyDicVector) == 0x168);
static_assert(offsetof(CampDataTask_t, enemyDicFirst) == 0x16C);
static_assert(offsetof(CampDataTask_t, enemyDicLast) == 0x170);

// bdItmConvLoad's stack frame, from its r1. It passes each entry pointer to
// the push through entry.
struct ItmConvLoadFrame_t {
  /* 0x00 */ u8 unk_0x00[0x50];
  /* 0x50 */ be_u32 entry;
};
static_assert(offsetof(ItmConvLoadFrame_t, entry) == 0x50);

// 0x821D56B8 pushes the pointer at r4 onto the vector at r3.
REX_IMPORT(__imp__bdScriptParseToken, PushItmConvEntry, void(u32, u32));

void AppendModItems(u32 task, u32 frame) {
  const u32 slot = frame + offsetof(ItmConvLoadFrame_t, entry);
  for (const ItemListEntry &item : GameTables::Get().ItemListEntries()) {
    const u32 block = mem::TitleAlloc(sizeof(ItmConvEntry_t));
    auto *entry = mem::at<ItmConvEntry_t>(block);
    if (!entry || !mem::store<u32>(slot, block)) {
      mem::TitleFree(block);
      return;
    }
    entry->itemId = item.id;
    entry->number = item.number;
    entry->category = item.category;
    PushItmConvEntry(task + offsetof(CampDataTask_t, itmConvVector), slot);
  }
}

struct CampFtrTask_t {
  /* 0x0000 */ u8 _pad0000[0x78];
  /* 0x0078 */ be_u32 layout;
};
static_assert(offsetof(CampFtrTask_t, layout) == 0x78);

struct CampFtrDefaults {
  // Copied from d2anime\L_ftr.csv lines 5 and 6.
  BD_ANIME_VAR(vFloat, alpha_A, 255.0);
  BD_ANIME_VAR(vFloat, alpha_B, 255.0);
  // reblue's own.
  double hiddenAlpha = 0.0;
};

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

// The press arrives on the poll after the click.
constexpr int kLeaderClickTicks = 2;

struct HostState {
  LeaderClick leaderClick;
  // On the top menu only. The camp Config page draws its own.
  VersionFootnote footnote;
};

std::optional<HostState> g_host;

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
  g_host->leaderClick =
      LeaderClick{member.Chara().SlotId(), kLeaderClickTicks};
}

void ExpireLeaderClick() {
  if (g_host->leaderClick.ticks > 0 && --g_host->leaderClick.ticks == 0)
    g_host->leaderClick = LeaderClick{};
}

// Zero when nothing is waiting, or when the member left the marching party,
// which would leave the rotation looking for them forever.
u32 TakeLeaderClick() {
  const u32 slotId = g_host->leaderClick.slotId;
  g_host->leaderClick = LeaderClick{};
  if (!slotId)
    return 0;
  const Player chara = Game::Get().FieldPlayerEntity().PartyMember(slotId);
  return chara && chara.CanLead() ? slotId : 0;
}

} // namespace

void CampMainTask::AttachTitle() { g_host.emplace(); }

void CampMainTask::DetachTitle() { g_host.reset(); }

D2AnimeTask CampFtrTask::Layout() const {
  const auto *self = Self<CampFtrTask_t>();
  return D2AnimeTask(self ? static_cast<u32>(self->layout) : 0);
}

void CampFtrTask::SetConfirmCancelShown(bool on) const {
  D2AnimeTask band = Layout();
  if (!band)
    return;
  const CampFtrDefaults d;
  band.SetFloat(d.alpha_A.name(), on ? d.alpha_A.value() : d.hiddenAlpha);
  band.SetFloat(d.alpha_B.name(), on ? d.alpha_B.value() : d.hiddenAlpha);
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

CampDataTask CampMainTask::Data() const {
  const auto *self = Self<CampMainTask_t>();
  return CampDataTask(self ? static_cast<u32>(self->dataTask) : 0);
}

std::optional<u32> CampDataTask::CategoryOf(u32 itemId) const {
  const auto *self = Self<CampDataTask_t>();
  if (!self || !(Flags() & kTaskFlagInitialized))
    return std::nullopt;
  const u32 first = self->itmConvFirst;
  const u32 last = self->itmConvLast;
  if (!first || last < first)
    return std::nullopt;
  for (u32 at = first; at < last; at += sizeof(be_u32)) {
    const auto *slot = mem::try_at<const be_u32>(at);
    if (!slot)
      return std::nullopt;
    const auto *entry =
        mem::try_at<const ItmConvEntry_t>(static_cast<u32>(*slot));
    if (entry && static_cast<u32>(entry->itemId) == itemId)
      return static_cast<u32>(entry->category);
  }
  return std::nullopt;
}

std::optional<std::vector<u32>> CampDataTask::EnemyDictionaryIds() const {
  const auto *self = Self<CampDataTask_t>();
  if (!self)
    return std::nullopt;
  const u32 first = self->enemyDicFirst;
  const u32 last = self->enemyDicLast;
  std::vector<u32> ids;
  if (!first || last < first)
    return ids;
  for (u32 at = first; at < last; at += sizeof(be_u32)) {
    const auto *slot = mem::try_at<const be_u32>(at);
    const auto *id =
        slot ? mem::try_at<const be_u32>(static_cast<u32>(*slot)) : nullptr;
    if (!id)
      return std::nullopt;
    ids.push_back(static_cast<u32>(*id));
  }
  return ids;
}

} // namespace bd::engine

// Whether every bestiary entry has a defeat count, which unlocks trophy 41.
// The zako variants db.enemy_zako:Add added do not count.
u32 bdPlayRecordBestiaryComplete_hook(u32 record) {
  const bd::engine::CampMainTask camp = bd::engine::CampMainTask::Get();
  if (!camp)
    return 0;
  const std::optional<std::vector<u32>> ids =
      camp.Data().EnemyDictionaryIds();
  if (!ids)
    return 0;
  const bd::engine::GameTables &tables = bd::engine::GameTables::Get();
  for (const u32 id : *ids) {
    if (tables.EnemyRow(id))
      continue;
    const u32 word = id >= bd::engine::kEnemyBossIdBase
                         ? id - bd::engine::kEnemyBossIdBase +
                               bd::engine::kPlayRecordBossDefeatWord
                         : id + bd::engine::kPlayRecordZakoDefeatWord - 1;
    if (bd::mem::try_load<u32>(record +
                               word * static_cast<u32>(sizeof(u32))) == 0)
      return 0;
  }
  return 1;
}
REX_HOOK(bdPlayRecordBestiaryComplete, bdPlayRecordBestiaryComplete_hook);

REX_DETOUR(bdCampMainTaskConstruct, u32, (u32 taskVA, u32 parent)) {
  const u32 result = original(taskVA, parent);
  bd::engine::g_host->footnote.Load(bd::engine::CampMainTask(taskVA));
  return result;
}

REX_DETOUR(Camp__MainTask__Update, void, (u32 taskVA)) {
  const bd::engine::CampMainTask camp(taskVA);
  bd::engine::ClickPartyMember(camp);
  original(taskVA);
  bd::engine::ExpireLeaderClick();
  bd::engine::g_host->footnote.Show(camp.State() ==
                                    bd::engine::CampMainState::TopMenu);
}

// The cycle's pick, in r31, before it is compared with the current leader's
// slot id in r10.
REX_MIDASM_HOOK(bdCampLeaderPickHook, (PPCRegister & r31)) {
  const u32 slotId = bd::engine::TakeLeaderClick();
  if (slotId)
    r31.u64 = slotId;
}
REX_MIDASM_AT(bdCampLeaderPickHook, kbdCampLeaderPickHook, before, r31);

// bdItmConvLoad after it appends the 51 ids of its code, with its task in r25.
REX_MIDASM_HOOK(bdItmConvModItemsHook, (u32 task, PPCContext & ctx)) {
  bd::engine::AppendModItems(task, ctx.r1.u32 + rex::ppc::kRedZone);
}
REX_MIDASM_AT(bdItmConvModItemsHook, kbdItmConvModItemsHook, before, r25, ctx);

// The Warp screen's blocked state reads Confirm and Cancel through
// bdInputCheckButton after Camp_Warp_SetState cleared the warp menu's
// activeFlag, so no focused AnimeMenu marks the menu owner there.
REX_MIDASM_HOOK(bdCampWarpBlockedInputHook, ()) {
  bd::engine::MenuMouse::Get().MarkInputOwned(bd::engine::InputOwner::Menu);
}
REX_MIDASM_AT(bdCampWarpBlockedInputHook, kbdCampWarpBlockedInputHook, before);
