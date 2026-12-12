/**
 * @file    engine/d2anime/anime_menu.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause - see LICENSE
 */
#include "engine/d2anime/anime_menu.h"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <unordered_set>

#include <rex/ppc/hook.h>
#include <rex/ppc/stack.h>
#include <rex/string/text.h>
#include <rex/types.h>

#include "core/guest_global.h"
#include "core/memory_helpers.h"
#include "engine/d2anime/anime_data.h"
#include "engine/d2anime/anime_mouse.h"
#include "engine/d2anime/anime_var.h"
#include "engine/d2anime/d2anime_task.h"

REX_IMPORT(__imp__AnimeMenu_attachToParent, MenuAttachToParent, void(u32));
REX_IMPORT(__imp__AnimeMenu_SetVisibleAndPlay, MenuSetVisibleAndPlay,
           void(u32, u32));
REX_IMPORT(__imp__AnimeMenu_AddEntryData, MenuAddEntryData, u32(u32, u32, u32));
REX_IMPORT(__imp__AnimeMenu_AnimateCursor, MenuAnimateCursor, void(u32, u32));
REX_IMPORT(__imp__AnimeMenu_ResetAndRebuild, MenuResetAndRebuild, void(u32));
REX_IMPORT(__imp__AnimeMenu_RebuildVisibleItems, MenuRebuildVisibleItems,
           void(u32));
// The last argument points at a pointer to the wide string, which the engine
// copies.
REX_IMPORT(__imp__AnimeMenu_SetItemWStringPtrVar, MenuSetItemWStringPtrVar,
           u32(u32, u32, u32, u32));
// The last argument points at the float. The engine copies it.
REX_IMPORT(__imp__AnimeMenu_SetItemFloatVar, MenuSetItemFloatVar,
           u32(u32, u32, u32, u32));
// The last argument points at an AnimeVar::Pos, whose x, y, w, h and depth
// follow its vtable. The engine copies them.
REX_IMPORT(__imp__AnimeMenu_SetItemPosVar, MenuSetItemPosVar,
           u32(u32, u32, u32, u32));
// The last argument points at an AnimeVar::Color. The engine copies it.
REX_IMPORT(__imp__AnimeMenu_SetItemColorVar, MenuSetItemColorVar,
           u32(u32, u32, u32, u32));
REX_IMPORT(__imp__bdTaskTreeIsInitialized, TaskTreeIsInitialized, u32(u32));

namespace bd::engine {

namespace {

struct AnimeItemData_t {
  /* 0x00 */ be_i32 index;
  /* 0x04 */ be_i32 enabled; // non-zero = EnableColor, 0 = DisableColor
  /* 0x08 */ u8 _pad08[0x04];
  /* 0x0C */ be_u32 customColor; // pointer to a custom color, 0 = defaults
  /* 0x10 */ u8 _pad10[0x10];
};
static_assert(offsetof(AnimeItemData_t, index) == 0x00);
static_assert(offsetof(AnimeItemData_t, enabled) == 0x04);
static_assert(offsetof(AnimeItemData_t, customColor) == 0x0C);
REX_STATIC_ASSERT_SIZE(AnimeItemData_t, 0x20);

struct AnimeMenu_t {
  /* 0x000 */ be_u32 vtable;
  /* 0x004 */ u8 _pad004[0x54];
  /* 0x058 */ be_u32 flags;
  /* 0x05C */ u8 _pad05C[0x10];
  /* 0x06C */ be_f32 posX;
  /* 0x070 */ be_f32 posY;
  /* 0x074 */ be_f32 extentW;
  /* 0x078 */ be_f32 extentH;
  /* 0x07C */ be_f32 priority;
  /* 0x080 */ be_f32 originX;
  /* 0x084 */ be_f32 originY;
  /* 0x088 */ be_f32 itemW;
  /* 0x08C */ be_f32 itemH;
  /* 0x090 */ u8 _pad090[0x04];
  /* 0x094 */ be_u32 visible;
  /* 0x098 */ be_u32 cursorShown;
  /* 0x09C */ u8 _pad09C[0x04];
  /* 0x0A0 */ be_u32 cursorTask;
  /* 0x0A4 */ be_u32 gridDimX; // rows
  /* 0x0A8 */ be_u32 gridDimY; // cols
  // Entry data. CheckConfirmInput is gated on it.
  /* 0x0AC */ rex::kernel::GuestStdVector<u32, rex::kernel::GuestStdVectorLayout::kWithAllocator> entryData;
  // The scroll window over the entry list, one element per drawn slot.
  /* 0x0BC */ rex::kernel::GuestStdVector<u32, rex::kernel::GuestStdVectorLayout::kWithAllocator> itemData;
  /* 0x0CC */ be_u32 cursorIndex;
  // Sixteen bits wide, not thirty-two. Reading a word here picks the halfword
  // at 0x0D2 up in the low bits, so the offset comes back as garbage whenever
  // that halfword is not zero.
  /* 0x0D0 */ be_u16 scrollOffset;
  /* 0x0D2 */ u8 _pad0D2[0x02];
  /* 0x0D4 */ be_u32 orientation;
  /* 0x0D8 */ be_u32 activeFlag;
  /* 0x0DC */ u8 _pad0DC[0x04];
  /* 0x0E0 */ u8 inputBits; // MenuInput, rebuilt each frame while active
  /* 0x0E1 */ u8 _pad0E1[0x03];
  /* 0x0E4 */ be_u32 pagedMaxIndex;
  /* 0x0E8 */ be_u32 scrollbarEnabled;
  /* 0x0EC */ be_u32 wrapEnabled;
  /* 0x0F0 */ u8 _pad0F0[0x0C];
  /* 0x0FC */ be_u32 selectAll;
  /* 0x100 */ be_u32 deselectAll;
  /* 0x104 */ be_u32 hasWndType;
  /* 0x108 */ u8 _pad108[0x4C];
  /* 0x154 */ rex::kernel::GuestStdVector<u32, rex::kernel::GuestStdVectorLayout::kWithAllocator> templates; // vector<D2AnimeTask*>
  /* 0x164 */ be_u32 enableColor;  // packed ARGB (A<<24|R<<16|G<<8|B)
  /* 0x168 */ be_u32 disableColor; // packed ARGB
  /* 0x16C */ be_u32 needsRebuild;
  /* 0x170 */ be_u32 shoulderPageJump;
};
static_assert(offsetof(AnimeMenu_t, flags) == 0x058);
static_assert(offsetof(AnimeMenu_t, posX) == 0x06C);
static_assert(offsetof(AnimeMenu_t, posY) == 0x070);
static_assert(offsetof(AnimeMenu_t, extentW) == 0x074);
static_assert(offsetof(AnimeMenu_t, extentH) == 0x078);
static_assert(offsetof(AnimeMenu_t, priority) == 0x07C);
static_assert(offsetof(AnimeMenu_t, originX) == 0x080);
static_assert(offsetof(AnimeMenu_t, originY) == 0x084);
static_assert(offsetof(AnimeMenu_t, itemW) == 0x088);
static_assert(offsetof(AnimeMenu_t, itemH) == 0x08C);
static_assert(offsetof(AnimeMenu_t, visible) == 0x094);
static_assert(offsetof(AnimeMenu_t, cursorShown) == 0x098);
static_assert(offsetof(AnimeMenu_t, cursorTask) == 0x0A0);
static_assert(offsetof(AnimeMenu_t, gridDimX) == 0x0A4);
static_assert(offsetof(AnimeMenu_t, gridDimY) == 0x0A8);
static_assert(offsetof(AnimeMenu_t, entryData) == 0x0AC);
static_assert(offsetof(AnimeMenu_t, itemData) == 0x0BC);
static_assert(offsetof(AnimeMenu_t, cursorIndex) == 0x0CC);
static_assert(offsetof(AnimeMenu_t, scrollOffset) == 0x0D0);
static_assert(offsetof(AnimeMenu_t, orientation) == 0x0D4);
static_assert(offsetof(AnimeMenu_t, activeFlag) == 0x0D8);
static_assert(offsetof(AnimeMenu_t, inputBits) == 0x0E0);
static_assert(offsetof(AnimeMenu_t, pagedMaxIndex) == 0x0E4);
static_assert(offsetof(AnimeMenu_t, scrollbarEnabled) == 0x0E8);
static_assert(offsetof(AnimeMenu_t, wrapEnabled) == 0x0EC);
static_assert(offsetof(AnimeMenu_t, selectAll) == 0x0FC);
static_assert(offsetof(AnimeMenu_t, deselectAll) == 0x100);
static_assert(offsetof(AnimeMenu_t, hasWndType) == 0x104);
static_assert(offsetof(AnimeMenu_t, templates) == 0x154);
static_assert(offsetof(AnimeMenu_t, enableColor) == 0x164);
static_assert(offsetof(AnimeMenu_t, disableColor) == 0x168);
static_assert(offsetof(AnimeMenu_t, needsRebuild) == 0x16C);
static_assert(offsetof(AnimeMenu_t, shoulderPageJump) == 0x170);

struct HostState {
  std::unordered_set<u32> verticalOnlyMenus;
};

std::optional<HostState> g_host;

// AnimeMenu_DrawScrollbar's own numbers: the track sits fifteen pixels clear of
// the list, is ten wide, and never draws a thumb shorter than that.
constexpr f32 kScrollbarGap = 15.0f;
constexpr f32 kScrollbarWidth = 10.0f;

// AnimeMenu_CalcItemPosition spreads the extent over the cell count rather than
// packing cells at their own size, so a grid's stride is wider than its item.
f32 Stride(f32 extent, f32 item, int count) {
  if (count <= 1)
    return item;
  return item + (extent - item * f32(count)) / f32(count - 1);
}

} // namespace

bool AnimeMenu::HasFocus() const {
  const u32 f = Flags();
  if ((f & u32(MenuFlag::Active)) == 0)
    return false;
  if ((f & (u32(MenuFlag::Locked) | u32(MenuFlag::Animating))) != 0)
    return false;
  return ActiveFlag() != 0;
}

f32 AnimeMenu::PosX() const {
  const auto *self = Self<AnimeMenu_t>();
  return self ? static_cast<f32>(self->posX) : 0.0f;
}

f32 AnimeMenu::PosY() const {
  const auto *self = Self<AnimeMenu_t>();
  return self ? static_cast<f32>(self->posY) : 0.0f;
}

f32 AnimeMenu::ExtentW() const {
  const auto *self = Self<AnimeMenu_t>();
  return self ? static_cast<f32>(self->extentW) : 0.0f;
}

f32 AnimeMenu::ExtentH() const {
  const auto *self = Self<AnimeMenu_t>();
  return self ? static_cast<f32>(self->extentH) : 0.0f;
}

void AnimeMenu::SetExtentH(f32 v) {
  if (auto *self = Self<AnimeMenu_t>())
    self->extentH = v;
}

f32 AnimeMenu::Priority() const {
  const auto *self = Self<AnimeMenu_t>();
  return self ? static_cast<f32>(self->priority) : 0.0f;
}

f32 AnimeMenu::OriginX() const {
  const auto *self = Self<AnimeMenu_t>();
  return self ? static_cast<f32>(self->originX) : 0.0f;
}

f32 AnimeMenu::OriginY() const {
  const auto *self = Self<AnimeMenu_t>();
  return self ? static_cast<f32>(self->originY) : 0.0f;
}

f32 AnimeMenu::ItemW() const {
  const auto *self = Self<AnimeMenu_t>();
  return self ? static_cast<f32>(self->itemW) : 0.0f;
}

f32 AnimeMenu::ItemH() const {
  const auto *self = Self<AnimeMenu_t>();
  return self ? static_cast<f32>(self->itemH) : 0.0f;
}

bool AnimeMenu::IsVisible() const {
  const auto *self = Self<AnimeMenu_t>();
  return self && static_cast<u32>(self->visible) != 0;
}

bool AnimeMenu::CursorShown() const {
  const auto *self = Self<AnimeMenu_t>();
  return self && static_cast<u32>(self->cursorShown) != 0;
}

void AnimeMenu::SetCursorShown(bool shown) {
  if (auto *self = Self<AnimeMenu_t>())
    self->cursorShown = shown ? 1u : 0u;
}

Task AnimeMenu::CursorTask() const {
  const auto *self = Self<AnimeMenu_t>();
  return Task(self ? static_cast<u32>(self->cursorTask) : 0);
}

u32 AnimeMenu::GridRows() const {
  const auto *self = Self<AnimeMenu_t>();
  return self ? static_cast<u32>(self->gridDimX) : 0;
}

void AnimeMenu::SetGridRows(u32 rows) {
  if (auto *self = Self<AnimeMenu_t>())
    self->gridDimX = rows;
}

u32 AnimeMenu::GridCols() const {
  const auto *self = Self<AnimeMenu_t>();
  return self ? static_cast<u32>(self->gridDimY) : 0;
}

u32 AnimeMenu::Orientation() const {
  const auto *self = Self<AnimeMenu_t>();
  return self ? static_cast<u32>(self->orientation) : 0;
}

u16 AnimeMenu::ScrollOffset() const {
  const auto *self = Self<AnimeMenu_t>();
  return self ? static_cast<u16>(self->scrollOffset) : 0;
}

void AnimeMenu::SetScrollOffset(u16 offset) {
  if (auto *self = Self<AnimeMenu_t>())
    self->scrollOffset = offset;
}

u32 AnimeMenu::ActiveFlag() const {
  const auto *self = Self<AnimeMenu_t>();
  return self ? static_cast<u32>(self->activeFlag) : 0;
}

void AnimeMenu::SetActiveFlag(u32 flag) {
  if (auto *self = Self<AnimeMenu_t>())
    self->activeFlag = flag;
}

u8 AnimeMenu::InputBits() const {
  const auto *self = Self<AnimeMenu_t>();
  return self ? self->inputBits : 0;
}

void AnimeMenu::SetInputBits(u8 bits) {
  if (auto *self = Self<AnimeMenu_t>())
    self->inputBits = bits;
}

u32 AnimeMenu::PagedMaxIndex() const {
  const auto *self = Self<AnimeMenu_t>();
  return self ? static_cast<u32>(self->pagedMaxIndex) : 0;
}

bool AnimeMenu::ScrollbarEnabled() const {
  const auto *self = Self<AnimeMenu_t>();
  return self && static_cast<u32>(self->scrollbarEnabled) != 0;
}

bool AnimeMenu::WrapEnabled() const {
  const auto *self = Self<AnimeMenu_t>();
  return self && static_cast<u32>(self->wrapEnabled) != 0;
}

u32 AnimeMenu::SelectAll() const {
  const auto *self = Self<AnimeMenu_t>();
  return self ? static_cast<u32>(self->selectAll) : 0;
}

u32 AnimeMenu::DeselectAll() const {
  const auto *self = Self<AnimeMenu_t>();
  return self ? static_cast<u32>(self->deselectAll) : 0;
}

void AnimeMenu::SetDeselectAll(u32 v) {
  if (auto *self = Self<AnimeMenu_t>())
    self->deselectAll = v;
}

bool AnimeMenu::HasWndType() const {
  const auto *self = Self<AnimeMenu_t>();
  return self && static_cast<u32>(self->hasWndType) != 0;
}

size_t AnimeMenu::TemplateCount() const {
  const auto *self = Self<AnimeMenu_t>();
  return self ? self->templates.size() : 0;
}

D2AnimeTask AnimeMenu::TemplateAt(size_t i) const {
  const auto *self = Self<AnimeMenu_t>();
  return D2AnimeTask(self ? mem::vec_at(self->templates, i) : 0);
}

u32 AnimeMenu::EnableColor() const {
  const auto *self = Self<AnimeMenu_t>();
  return self ? static_cast<u32>(self->enableColor) : 0;
}

u32 AnimeMenu::DisableColor() const {
  const auto *self = Self<AnimeMenu_t>();
  return self ? static_cast<u32>(self->disableColor) : 0;
}

void AnimeMenu::SetEnableColor(u32 argb) {
  auto *self = Self<AnimeMenu_t>();
  if (!self)
    return;
  self->enableColor = argb;
  self->needsRebuild = 1u;
}

void AnimeMenu::SetDisableColor(u32 argb) {
  auto *self = Self<AnimeMenu_t>();
  if (!self)
    return;
  self->disableColor = argb;
  self->needsRebuild = 1u;
}

u32 AnimeMenu::NeedsRebuild() const {
  const auto *self = Self<AnimeMenu_t>();
  return self ? static_cast<u32>(self->needsRebuild) : 0;
}

void AnimeMenu::SetNeedsRebuild(u32 v) {
  if (auto *self = Self<AnimeMenu_t>())
    self->needsRebuild = v;
}

u32 AnimeMenu::ShoulderPageJump() const {
  const auto *self = Self<AnimeMenu_t>();
  return self ? static_cast<u32>(self->shoulderPageJump) : 0;
}

bool AnimeMenu::IsVerticalOnly() const {
  return Address() && g_host->verticalOnlyMenus.contains(Address());
}

void AnimeMenu::SetVerticalOnly(bool on) {
  const u32 addr = Address();
  if (!g_host || !addr)
    return;
  if (on)
    g_host->verticalOnlyMenus.insert(addr);
  else
    g_host->verticalOnlyMenus.erase(addr);
}

void AnimeMenu::AttachTitle() { g_host.emplace(); }

void AnimeMenu::DetachTitle() { g_host.reset(); }

void AnimeMenu::SetActive(bool active) {
  auto *self = Self<AnimeMenu_t>();
  if (!self)
    return;
  self->activeFlag = active ? 1u : 0u;
  self->deselectAll = active ? 0u : 1u;
  self->cursorShown = active ? 1u : 0u;
  self->needsRebuild = 1u;
}

void AnimeMenu::SetVisibleAndPlay(bool visible) {
  const u32 addr = Address();
  if (!addr)
    return;
  MenuSetVisibleAndPlay(addr, visible ? 1 : 0);
}

void AnimeMenu::AttachCursor() {
  const u32 addr = Address();
  if (!addr)
    return;
  MenuAttachToParent(addr);
}

int AnimeMenu::CursorIndex() const {
  const auto *self = Self<AnimeMenu_t>();
  return self ? static_cast<int>(static_cast<u32>(self->cursorIndex)) : 0;
}

void AnimeMenu::SetCursorIndex(int index) {
  auto *self = Self<AnimeMenu_t>();
  if (!self)
    return;
  self->cursorIndex = static_cast<u32>(index);
  self->needsRebuild = 1u;
  MenuAnimateCursor(Address(), 0);
}

bool AnimeMenu::RowMajor() const { return Orientation() == 0; }

f32 AnimeMenu::RowStride() const {
  return Stride(ExtentH(), ItemH(), int(GridRows()));
}

f32 AnimeMenu::ColStride() const {
  return Stride(ExtentW(), ItemW(), int(GridCols()));
}

int AnimeMenu::RowLength() const {
  return RowMajor() ? int(GridCols()) : int(GridRows());
}

int AnimeMenu::WindowRows() const {
  return RowMajor() ? int(GridRows()) : int(GridCols());
}

int AnimeMenu::SlotOf(int index) const {
  return index - int(ScrollOffset()) * RowLength();
}

int AnimeMenu::IndexOf(int slot) const {
  return slot + int(ScrollOffset()) * RowLength();
}

bool AnimeMenu::CellAt(f32 x, f32 y, Cell &out) const {
  const int rows = int(GridRows());
  const int cols = int(GridCols());
  if (rows <= 0 || cols <= 0)
    return false;

  // PosX/PosY, not OriginX/OriginY. AnimeMenu_CalcChildTemplatePos places each
  // drawn template at stride*index plus pos, while CalcItemPosition reports the
  // cursor anchor, which sits a fixed offset away. The boxes on screen are the
  // ones a pointer has to hit.
  const f32 boxX = PosX();
  const f32 boxY = PosY();
  const f32 itemW = ItemW();
  const f32 itemH = ItemH();
  const f32 rowStride = RowStride();
  const f32 colStride = ColStride();

  const f32 localX = x - boxX;
  const f32 localY = y - boxY;
  if (localX < 0.0f || localY < 0.0f)
    return false;

  const int col = colStride > 0.0f ? int(localX / colStride) : 0;
  const int row = rowStride > 0.0f ? int(localY / rowStride) : 0;
  if (row >= rows || col >= cols)
    return false;

  if (localX - f32(col) * colStride > itemW)
    return false;
  if (localY - f32(row) * rowStride > itemH)
    return false;

  const int slot = RowMajor() ? row * cols + col : col * rows + row;
  const int index = IndexOf(slot);
  if (index < 0 || index >= EntryCount())
    return false;

  out.row = row;
  out.col = col;
  out.index = index;
  return true;
}

bool AnimeMenu::PointerRowX(int &index, f32 &x) const {
  if (!*this)
    return false;
  f32 pointerX = 0.0f;
  f32 pointerY = 0.0f;
  if (!MenuMouse::CursorInMenuSpace(pointerX, pointerY))
    return false;

  Cell cell{};
  if (!CellAt(pointerX, pointerY, cell))
    return false;

  if (ItemW() <= 0.0f)
    return false;

  index = cell.index;
  x = pointerX - PosX() - f32(cell.col) * ColStride();
  return true;
}

bool AnimeMenu::RowPointerX(int index, f32 &x) const {
  if (!*this)
    return false;
  f32 pointerX = 0.0f;
  f32 pointerY = 0.0f;
  if (!MenuMouse::CursorInMenuSpace(pointerX, pointerY))
    return false;

  const int cols = int(GridCols());
  const int rows = int(GridRows());
  if (ItemW() <= 0.0f || cols <= 0 || rows <= 0 || index < 0)
    return false;

  const int slot = SlotOf(index);
  if (slot < 0)
    return false;
  const int col = RowMajor() ? slot % cols : slot / rows;
  if (col >= cols)
    return false;
  x = pointerX - PosX() - f32(col) * ColStride();
  return true;
}

bool AnimeMenu::ScrollbarAt(int pages, Scrollbar &out) const {
  const int rows = int(GridRows());
  const int cols = int(GridCols());
  if (rows <= 0 || cols <= 0 || pages <= 1)
    return false;

  if (EntryCount() <= rows * cols)
    return false;

  const bool vertical = RowMajor();
  const int visible = WindowRows();
  out.vertical = vertical;
  if (vertical) {
    out.x = PosX() + ExtentW() + kScrollbarGap;
    out.y = PosY();
    out.w = kScrollbarWidth;
    out.h = ExtentH();
    out.trackStart = out.y;
    out.trackLen = out.h;
  } else {
    out.x = PosX();
    out.y = PosY() + ExtentH() + kScrollbarGap;
    out.w = ExtentW();
    out.h = kScrollbarWidth;
    out.trackStart = out.x;
    out.trackLen = out.w;
  }

  out.thumbLen = out.trackLen / (f32(pages) / f32(visible) + 1.0f);
  if (out.thumbLen < kScrollbarWidth)
    out.thumbLen = kScrollbarWidth;
  out.thumbStart = out.trackStart + f32(ScrollOffset()) / f32(pages - 1) *
                                        (out.trackLen - out.thumbLen);
  return true;
}

// A list whose every entry fits its window has nothing to scroll to, and an
// edge band on it would walk the cursor under a pointer that is not moving.
int AnimeMenu::RowEdgeDirection() const {
  if (EntryCount() <= int(GridRows()) * int(GridCols()))
    return 0;

  f32 x = 0.0f;
  f32 y = 0.0f;
  if (!MenuMouse::CursorInMenuSpace(x, y))
    return 0;

  const f32 left = PosX();
  const f32 top = PosY();
  if (x < left || x > left + ExtentW())
    return 0;
  if (y < top)
    return -1;
  if (y > top + ExtentH())
    return 1;
  return 0;
}

void AnimeMenu::ForEachTemplate(std::function<void(int, AnimeData)> cb) const {
  const size_t count = TemplateCount();
  for (size_t i = 0; i < count; ++i) {
    D2AnimeTask tpl = TemplateAt(i);
    if (!tpl)
      continue;
    cb(static_cast<int>(i), tpl.AnimeData());
  }
}

int AnimeMenu::ItemDataIndex(int slot) const {
  const auto *self = Self<AnimeMenu_t>();
  if (!self)
    return slot;
  const auto *item =
      mem::at<const AnimeItemData_t>(mem::vec_at(self->itemData, size_t(slot)));
  return item ? static_cast<int>(item->index) : slot;
}

bool AnimeMenu::ItemDataEnabled(int slot) const {
  const auto *self = Self<AnimeMenu_t>();
  if (!self)
    return false;
  const auto *item =
      mem::at<const AnimeItemData_t>(mem::vec_at(self->itemData, size_t(slot)));
  return item && static_cast<i32>(item->enabled) != 0;
}

void AnimeMenu::ForEachSlot(const RowFn &fn) const {
  ForEachTemplate(
      [&](int slot, AnimeData vb) { fn(slot, ItemDataIndex(slot), vb); });
}

void AnimeMenu::SetEntryEnabled(int index, bool enabled) {
  auto *self = Self<AnimeMenu_t>();
  if (!self)
    return;
  auto *item =
      mem::at<AnimeItemData_t>(mem::vec_at(self->entryData, size_t(index)));
  if (!item)
    return;
  item->enabled = enabled ? 1 : 0;
  self->needsRebuild = 1u;
}

void AnimeMenu::AddEntryData(int index, bool enabled) {
  const u32 addr = Address();
  if (!addr)
    return;
  MenuAddEntryData(addr, static_cast<u32>(index), enabled ? 1 : 0);
}

void AnimeMenu::RebuildVisibleItems() {
  const u32 addr = Address();
  if (!addr || EntryCount() == 0)
    return;
  MenuRebuildVisibleItems(addr);
}

void AnimeMenu::ResetAndRebuild() {
  const u32 addr = Address();
  if (!addr)
    return;
  MenuResetAndRebuild(addr);
}

void AnimeMenu::SetItemString(int index, const char *name,
                              std::u16string_view text) {
  const u32 addr = Address();
  if (!addr || index < 0)
    return;
  rex::ppc::StackFrame frame;
  const u32 nameAddr = frame.PushString(name).GetGuestAddress();
  const u32 textAddr = frame.PushWideString(text).GetGuestAddress();
  const u32 textPtr = frame.Push<u32>(textAddr).GetGuestAddress();
  MenuSetItemWStringPtrVar(addr, static_cast<u32>(index), nameAddr, textPtr);
}

void AnimeMenu::SetItemFloat(int index, const char *name, f32 value) {
  const u32 addr = Address();
  if (!addr || index < 0)
    return;
  rex::ppc::StackFrame frame;
  const u32 nameAddr = frame.PushString(name).GetGuestAddress();
  const u32 valueAddr = frame.Push<f32>(value).GetGuestAddress();
  MenuSetItemFloatVar(addr, static_cast<u32>(index), nameAddr, valueAddr);
}

void AnimeMenu::SetItemPos(int index, const char *name, f32 x, f32 y, f32 w,
                           f32 h) {
  const u32 addr = Address();
  if (!addr || index < 0)
    return;
  AnimeVarPos_t pos{};
  pos.x = x;
  pos.y = y;
  pos.w = w;
  pos.h = h;
  pos.pri = 0.0f;
  rex::ppc::StackFrame frame;
  const u32 nameAddr = frame.PushString(name).GetGuestAddress();
  const u32 posAddr = frame.Push(pos).GetGuestAddress();
  MenuSetItemPosVar(addr, static_cast<u32>(index), nameAddr, posAddr);
}

void AnimeMenu::SetItemColor(int index, const char *name, u32 argb) {
  const u32 addr = Address();
  if (!addr || index < 0)
    return;
  AnimeVarColor_t color{};
  color.a = static_cast<f32>((argb >> 24) & 0xFF);
  color.r = static_cast<f32>((argb >> 16) & 0xFF);
  color.g = static_cast<f32>((argb >> 8) & 0xFF);
  color.b = static_cast<f32>(argb & 0xFF);
  rex::ppc::StackFrame frame;
  const u32 nameAddr = frame.PushString(name).GetGuestAddress();
  const u32 colorAddr = frame.Push(color).GetGuestAddress();
  MenuSetItemColorVar(addr, static_cast<u32>(index), nameAddr, colorAddr);
}

bool AnimeMenu::RowsInitialized() const {
  const Task rows = FirstChild();
  return !rows || TaskTreeIsInitialized(rows.Address()) != 0;
}

void AnimeMenu::SetCursorAndScroll(int cursor, int scroll) {
  const int count = EntryCount();
  const int perLine = RowLength();
  const int window = WindowRows();
  if (count <= 0 || perLine <= 0 || window <= 0)
    return;

  cursor = std::clamp(cursor, 0, count - 1);
  const int lines = (count + perLine - 1) / perLine;
  const int line = cursor / perLine;
  scroll = std::clamp(scroll, 0, std::max(0, lines - window));
  scroll = std::clamp(scroll, line - window + 1, line);

  SetScrollOffset(static_cast<u16>(scroll));
  SetCursorIndex(cursor);
}

int AnimeMenu::EntryCount() const {
  const auto *self = Self<AnimeMenu_t>();
  return self ? static_cast<int>(self->entryData.size()) : 0;
}

int AnimeMenu::RowCount() const { return static_cast<int>(GridRows()); }

void AnimeMenu::GrowGridByOneRow() {
  if (!*this)
    return;
  const int rows = RowCount();
  const f32 itemH = ItemH();
  const f32 gap = RowStride() - itemH;

  const int newRows = rows + 1;
  SetGridRows(static_cast<u32>(newRows));
  SetExtentH(itemH * static_cast<f32>(newRows) +
             gap * static_cast<f32>(newRows - 1));
}

void D2AnimeCursor::Poll(const AnimeMenu &menu, size_t count,
                         const std::function<void(int index)> &fn) {
  const int cursor = menu.CursorIndex();
  if (cursor == last_)
    return;
  if (count != kUnbounded && (cursor < 0 || cursor >= static_cast<int>(count)))
    return;
  last_ = cursor;
  fn(cursor);
}

void MenuEntries::Resize(AnimeMenu menu, int count) {
  if (!menu) {
    Reset();
    return;
  }
  count = std::max(count, 0);
  if (menu.Address() == menu_.Address() && menu.EntryCount() == count &&
      Count() == count)
    return;

  const int cursor = menu.CursorIndex();
  const int scroll = int(menu.ScrollOffset());
  menu_ = menu;
  entries_.assign(static_cast<size_t>(count), Entry{});
  menu.ResetAndRebuild();
  for (int i = 0; i < count; ++i)
    menu.AddEntryData(i, true);
  menu.SetCursorAndScroll(cursor, scroll);
}

bool MenuEntries::Update(int index, const char *name, Value value) {
  if (index < 0 || index >= Count())
    return false;
  auto &vars = entries_[static_cast<size_t>(index)].vars;
  const auto it = vars.find(name);
  if (it != vars.end() && it->second == value)
    return false;
  vars.insert_or_assign(name, std::move(value));
  return true;
}

void MenuEntries::SetEnabled(int index, bool enabled) {
  if (index < 0 || index >= Count())
    return;
  Entry &entry = entries_[static_cast<size_t>(index)];
  if (entry.enabled == enabled)
    return;
  entry.enabled = enabled;
  menu_.SetEntryEnabled(index, enabled);
}

void MenuEntries::SetString(int index, const char *name,
                            std::string_view utf8) {
  std::u16string text = rex::string::ToUTF16(utf8);
  if (Update(index, name, text))
    menu_.SetItemString(index, name, text);
}

void MenuEntries::SetFloat(int index, const char *name, f32 value) {
  if (Update(index, name, value))
    menu_.SetItemFloat(index, name, value);
}

void MenuEntries::SetColor(int index, const char *name, u32 argb) {
  if (Update(index, name, argb))
    menu_.SetItemColor(index, name, argb);
}

void MenuEntries::SetPos(int index, const char *name, f32 x, f32 y, f32 w,
                         f32 h) {
  if (Update(index, name, std::array<f32, 4>{x, y, w, h}))
    menu_.SetItemPos(index, name, x, y, w, h);
}

void MenuEntries::Reset() {
  menu_ = AnimeMenu();
  entries_.clear();
}

} // namespace bd::engine

REX_DETOUR(AnimeMenu_Dtor, u32, (u32 menu, u32 flags)) {
  bd::engine::AnimeMenu(menu).SetVerticalOnly(false);
  return original(menu, flags);
}
