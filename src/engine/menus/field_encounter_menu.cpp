/**
 * @file    engine/menus/field_encounter_menu.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#include "engine/menus/field_encounter_menu.h"

#include <algorithm>
#include <cstddef>
#include <iterator>

#include "core/mem.h"
#include "engine/battle/ene_pty_task.h"
#include "engine/hud/design_canvas.h"

namespace bd::engine {

namespace {

struct FieldEncounterItem_t {
  /* 0x00 */ be_u32 id; // zero past the last item
  /* 0x04 */ u8 _pad004[0x08];
};
REX_STATIC_ASSERT_SIZE(FieldEncounterItem_t, 0x0C);

struct FieldEncounterMenu_t {
  /* 0x000 */ u8 _pad000[0x74];
  /* 0x074 */ be_u32 rows; // first row, nearest enemy first
  /* 0x078 */ u8 _pad078[0x64];
  /* 0x0DC */ be_u32 cursor;    // enemyRows on the fight row, itemRows on use
  /* 0x0E0 */ be_u32 holdAnchor; // 999 while no hold-to-jump is armed
  /* 0x0E4 */ be_u32 arrowTicks; // bobs the selection arrow, wraps at 36
  /* 0x0E8 */ be_u32 enemyRows;
  /* 0x0EC */ be_u32 selected;
  /* 0x0F0 */ be_u32 startDelay;
  /* 0x0F4 */ be_u32 state;
  /* 0x0F8 */ be_u32 skillSlot;
  /* 0x0FC */ be_u32 itemRows;
  /* 0x100 */ be_u32 scroll;
  /* 0x104 */ be_u32 scrollDir;
  /* 0x108 */ be_f32 scrollAnim;
  /* 0x10C */ be_u32 itemScroll;
  /* 0x110 */ be_u32 itemScrollDir;
  /* 0x114 */ be_f32 itemScrollAnim;
  /* 0x118 */ FieldEncounterItem_t items[25];
  /* 0x244 */ u8 _pad244[0x20];
  /* 0x264 */ be_f32 slide; // 0 on the enemy list, 1 with a submenu up
  /* 0x268 */ be_f32 slideStep;
  /* 0x26C */ be_f32 flash; // over the last confirmed row
};
static_assert(offsetof(FieldEncounterMenu_t, rows) == 0x074);
static_assert(offsetof(FieldEncounterMenu_t, cursor) == 0x0DC);
static_assert(offsetof(FieldEncounterMenu_t, arrowTicks) == 0x0E4);
static_assert(offsetof(FieldEncounterMenu_t, state) == 0x0F4);
static_assert(offsetof(FieldEncounterMenu_t, scrollAnim) == 0x108);
static_assert(offsetof(FieldEncounterMenu_t, itemScrollAnim) == 0x114);
static_assert(offsetof(FieldEncounterMenu_t, items) == 0x118);
static_assert(offsetof(FieldEncounterMenu_t, slide) == 0x264);
static_assert(offsetof(FieldEncounterMenu_t, flash) == 0x26C);

// bdFieldEncounterMenuCursorPos's layout: a row's highlight bar is 34 tall
// starting 6 above its text line, text lines run 36 apart, and the whole
// panel rises 380 into the skill and item states.
constexpr f32 kRowStride = 36.0f;
constexpr f32 kRowTextY = 50.0f; // + (row - scroll + 2) * stride
constexpr f32 kFightRowY = 480.0f;
constexpr f32 kSkillBaseY = 560.0f; // + (slot + 1) * stride
constexpr f32 kItemTextY = 710.0f;  // + (row - scroll + 2) * stride
constexpr f32 kItemUseRowY = 1032.0f;
constexpr f32 kSlideRange = 380.0f;
constexpr f32 kBarX = 936.0f;
constexpr f32 kBarW = 266.0f;
constexpr f32 kItemBarW = 228.0f;
constexpr f32 kBarAbove = 6.0f;
constexpr f32 kBarH = 34.0f;
constexpr int kVisibleRows = 9;
constexpr f32 kSlideStep = 0.5f;
constexpr u32 kNoHoldAnchor = 999;

} // namespace

void FieldEncounterRow::SetState(RowState state) {
  auto *self = Self<EnePtyTask_t>();
  if (!self)
    return;
  self->rowState = static_cast<i32>(state);
}

void FieldEncounterRow::SetSelected(bool selected) {
  auto *self = Self<EnePtyTask_t>();
  if (!self)
    return;
  self->rowSelected = selected ? 1 : 0;
}

List<FieldEncounterRow> FieldEncounterMenu::Rows() const {
  const auto *self = Self<FieldEncounterMenu_t>();
  return List<FieldEncounterRow>(self ? static_cast<u32>(self->rows) : 0,
                                 offsetof(EnePtyTask_t, rowNext));
}

FieldEncounterState FieldEncounterMenu::State() const {
  const auto *self = Self<FieldEncounterMenu_t>();
  return static_cast<FieldEncounterState>(self ? static_cast<u32>(self->state)
                                               : 0);
}

u32 FieldEncounterMenu::Cursor() const {
  const auto *self = Self<FieldEncounterMenu_t>();
  return self ? static_cast<u32>(self->cursor) : 0;
}

u32 FieldEncounterMenu::EnemyRows() const {
  const auto *self = Self<FieldEncounterMenu_t>();
  return self ? static_cast<u32>(self->enemyRows) : 0;
}

void FieldEncounterMenu::SetSelectedCount(u32 count) {
  auto *self = Self<FieldEncounterMenu_t>();
  if (!self)
    return;
  self->selected = count;
}

bool FieldEncounterMenu::StateSettled() const {
  const auto *self = Self<FieldEncounterMenu_t>();
  if (!self)
    return false;
  const f32 rest =
      static_cast<FieldEncounterState>(u32(self->state)) ==
              FieldEncounterState::EnemyList
          ? 0.0f
          : 1.0f;
  return f32(self->slide) == rest;
}

void FieldEncounterMenu::SetState(FieldEncounterState state) {
  auto *self = Self<FieldEncounterMenu_t>();
  if (!self)
    return;
  self->state = static_cast<u32>(state);
  self->slideStep = kSlideStep;
  self->holdAnchor = kNoHoldAnchor;
}

int FieldEncounterMenu::CursorAt(f32 x, f32 y,
                                 FieldEncounterState &state) const {
  const auto *self = Self<FieldEncounterMenu_t>();
  if (!self)
    return -1;

  x -= DesignCanvas::OverscanX();
  if (x < kBarX || x > kBarX + kBarW)
    return -1;
  const bool inItemBar = x <= kBarX + kItemBarW;
  y += f32(self->slide) * kSlideRange;

  const auto onRow = [y](f32 textY) {
    return y >= textY - kBarAbove && y < textY - kBarAbove + kBarH;
  };
  const auto scrolled = [y](f32 textY, int scroll, int rows) {
    const f32 local = y - (textY - kBarAbove);
    if (local < 0.0f)
      return -1;
    const int band = int(local / kRowStride);
    if (band < 2 || band > 1 + kVisibleRows)
      return -1;
    if (local - f32(band) * kRowStride >= kBarH)
      return -1;
    const int row = scroll + band - 2;
    return row >= 0 && row < rows ? row : -1;
  };

  state = FieldEncounterState::EnemyList;
  if (onRow(kFightRowY))
    return int(u32(self->enemyRows));
  if (const int row = scrolled(kRowTextY, int(u32(self->scroll)),
                               int(u32(self->enemyRows)));
      row >= 0)
    return row;

  state = FieldEncounterState::FieldSkills;
  for (int slot = 0; slot < kSkillSlots; ++slot)
    if (onRow(kSkillBaseY + f32(slot + 1) * kRowStride))
      return slot;

  state = FieldEncounterState::ItemList;
  if (!inItemBar)
    return -1;
  if (onRow(kItemUseRowY))
    return int(u32(self->itemRows));
  const int rows =
      std::min(int(u32(self->itemRows)), int(std::size(self->items)));
  const int row = scrolled(kItemTextY, int(u32(self->itemScroll)), rows);
  if (row < 0 || u32(self->items[row].id) == 0)
    return -1;
  return row;
}

int FieldEncounterMenu::LastCursor() const {
  const auto *self = Self<FieldEncounterMenu_t>();
  if (!self)
    return -1;
  switch (static_cast<FieldEncounterState>(u32(self->state))) {
  case FieldEncounterState::EnemyList:
    return int(u32(self->enemyRows));
  case FieldEncounterState::FieldSkills:
    return kSkillSlots - 1;
  case FieldEncounterState::ItemList:
    return int(u32(self->itemRows));
  default:
    return -1;
  }
}

void FieldEncounterMenu::SetCursor(u32 cursor) {
  auto *self = Self<FieldEncounterMenu_t>();
  if (!self)
    return;
  self->cursor = cursor;
}

u32 FieldEncounterMenu::ArrowTicks() const {
  const auto *self = Self<FieldEncounterMenu_t>();
  return self ? static_cast<u32>(self->arrowTicks) : 0;
}

void FieldEncounterMenu::SetArrowTicks(u32 ticks) {
  auto *self = Self<FieldEncounterMenu_t>();
  if (!self)
    return;
  self->arrowTicks = ticks;
}

FieldEncounterMotion FieldEncounterMenu::Motion() const {
  const auto *self = Self<FieldEncounterMenu_t>();
  if (!self)
    return {};
  return {.slide = self->slide,
          .scroll = self->scrollAnim,
          .itemScroll = self->itemScrollAnim,
          .flash = self->flash};
}

void FieldEncounterMenu::SetMotion(const FieldEncounterMotion &motion) {
  auto *self = Self<FieldEncounterMenu_t>();
  if (!self)
    return;
  self->slide = motion.slide;
  self->scrollAnim = motion.scroll;
  self->itemScrollAnim = motion.itemScroll;
  self->flash = motion.flash;
}

} // namespace bd::engine
