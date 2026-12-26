/**
 * @file    engine/hud/party_panel.h
 * @brief   The engine's PartyPanel, the party cards that the camp menu and
 *          other screens show.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <cstddef>

#include <rex/assert.h>
#include <rex/types.h>

namespace bd::engine {

inline constexpr size_t kPartyPanelRows = 5;

// One member's card and the layout variables it sets.
// PartyPanel_PopulateFromRoster keeps the rows in slot order, slotId / 10 - 1,
// and stacks the shown ones by moving their pos.
struct PartyPanelRow_t {
  /* 0x000 */ be_u32 posVar; // the row template's 'pos', x y w h pri
  /* 0x004 */ be_u32 toYVar; // the y the card rests at
  /* 0x008 */ u8 unk_0x008[0x34];
  /* 0x03C */ be_u32 hpBarVar;
  /* 0x040 */ u8 unk_0x040[0x28];
  /* 0x068 */ be_u32 mpBarVar;
  /* 0x06C */ u8 unk_0x06C[0x28];
  /* 0x094 */ be_u32 spBarVar;
  /* 0x098 */ u8 unk_0x098[0x10];
  /* 0x0A8 */ be_u32 spColorVar;
  /* 0x0AC */ be_u32 spAlphaVar;
  /* 0x0B0 */ u8 unk_0x0B0[0x0C];
  /* 0x0BC */ be_i32 spPulseTicks;
  /* 0x0C0 */ be_u32 winColorVar;
  /* 0x0C4 */ u8 unk_0x0C4[0x7C];
  /* 0x140 */ be_u32 varBag;
  /* 0x144 */ be_u32 member; // PlyTask
  /* 0x148 */ be_u32 shown;
  /* 0x14C */ be_i32 order;
  /* 0x150 */ be_i32 flashTicks;
  /* 0x154 */ be_u32 flashState;
  /* 0x158 */ be_u32 easing; // zero sets the values at once
  /* 0x15C */ u8 unk_0x15C[0x04];
};
static_assert(offsetof(PartyPanelRow_t, toYVar) == 0x004);
static_assert(offsetof(PartyPanelRow_t, hpBarVar) == 0x03C);
static_assert(offsetof(PartyPanelRow_t, mpBarVar) == 0x068);
static_assert(offsetof(PartyPanelRow_t, spBarVar) == 0x094);
static_assert(offsetof(PartyPanelRow_t, spColorVar) == 0x0A8);
static_assert(offsetof(PartyPanelRow_t, spAlphaVar) == 0x0AC);
static_assert(offsetof(PartyPanelRow_t, spPulseTicks) == 0x0BC);
static_assert(offsetof(PartyPanelRow_t, winColorVar) == 0x0C0);
static_assert(offsetof(PartyPanelRow_t, varBag) == 0x140);
static_assert(offsetof(PartyPanelRow_t, member) == 0x144);
static_assert(offsetof(PartyPanelRow_t, shown) == 0x148);
static_assert(offsetof(PartyPanelRow_t, order) == 0x14C);
static_assert(offsetof(PartyPanelRow_t, flashTicks) == 0x150);
static_assert(offsetof(PartyPanelRow_t, flashState) == 0x154);
static_assert(offsetof(PartyPanelRow_t, easing) == 0x158);
REX_STATIC_ASSERT_SIZE(PartyPanelRow_t, 0x160);

struct PartyPanel_t {
  /* 0x000 */ be_u32 layoutBag;
  /* 0x004 */ PartyPanelRow_t rows[kPartyPanelRows];
  /* 0x6E4 */ u8 unk_0x6E4[0x748 - 0x6E4];
};
static_assert(offsetof(PartyPanel_t, rows) == 0x004);
REX_STATIC_ASSERT_SIZE(PartyPanel_t, 0x748);

} // namespace bd::engine
