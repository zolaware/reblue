/**
 * @file    engine/d2anime/anime_menu.h
 * @brief       The engine's AnimeMenu, the CSV template list widget behind
 *              every camp and config screen.
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 * @license     BSD 3-Clause - see LICENSE
 */
#pragma once

#include <array>
#include <cstddef>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <variant>
#include <vector>

#include <rex/types.h>

#include "engine/d2anime/anime_data.h"
#include "engine/task.h"

namespace bd::engine {

class D2AnimeTask;

// Bits AnimeMenu_BuildInputBitmask leaves in a menu's input bitmask, and the
// only input a menu's owner reads: it rebuilds them every frame with the
// repeat behavior the owner expects, and drops diagonals.
enum class MenuInput : u8 {
  Up = 0x01,
  Down = 0x02,
  Left = 0x04,
  Right = 0x08,
  LT = 0x10,
  RT = 0x20,
  LB = 0x40,
  RB = 0x80,
};

// Task flag bits, as AnimeMenu_CheckConfirmInput tests them.
enum class MenuFlag : u32 {
  Animating = 0x1,
  Active = 0x2,
  Locked = 0x4,
};

class AnimeMenu : public Task {
public:
  AnimeMenu() = default;
  explicit AnimeMenu(u32 address) : Task(address) {}

  struct Cell {
    int row;
    int col;
    int index;
  };

  struct Scrollbar {
    bool vertical;
    f32 x, y, w, h;
    f32 trackStart, trackLen;
    f32 thumbStart, thumbLen;
  };

  // The engine's own answer to which menu takes input, copied from
  // AnimeMenu_CheckConfirmInput at 0x8217F128. AnimeMenu_BuildInputBitmask at
  // 0x8217FBE0 leads with the same test and writes an empty bitmask without
  // it, so a failing menu cannot move its cursor however visible. Screens
  // raise the active flag on the list they hand the pad to and clear it on the
  // other menus on screen (Magic at 0x822EE710, Status at 0x822F46E8). Visible
  // cannot stand in, since the focused and unfocused lists both get 1 from
  // AnimeMenu__SetVisibleAndPlay and party strips carry 0 while drawn.
  bool HasFocus() const;

  // The CSV menu row's x,y,w,h,pri. PosX/PosY are where the engine actually
  // tiles the child templates, which AnimeMenu_CalcChildTemplatePos reads as
  // stride*index + pos, so they are the origin a hit test wants. OriginX and
  // OriginY below are not.
  f32 PosX() const;
  f32 PosY() const;
  f32 ExtentW() const;
  f32 ExtentH() const;
  // AnimeMenu_CalcItemPosition derives the row stride from the extent and the
  // row count, so growing a grid by a row means raising the extent too, or
  // every existing row shifts.
  void SetExtentH(f32 v);
  f32 Priority() const;

  // The CSV's StartCurX/StartCurY, the cursor sprite anchor.
  // CalcItemPosition returns positions in that space, which is offset from
  // where the templates draw, so hit testing uses PosX/PosY instead.
  f32 OriginX() const;
  f32 OriginY() const;
  f32 ItemW() const;
  f32 ItemH() const;

  // AnimeMenu_Update shows the cursor sprite only with both of these set, and
  // AnimeMenu_ctor starts them at 1. The first is the menu's own visible flag,
  // which AnimeMenu__SetVisibleAndPlay writes and UpdateTemplateVisuals reads
  // before it puts a row template back up, so a screen leaving a list on
  // screen unfocused has to reach for the second one: nothing in the game
  // writes it, leaving it the cursor's own switch.
  bool IsVisible() const;
  bool CursorShown() const;

  // The cursor arrow alone, for an active menu whose rows sit somewhere other
  // than where its grid says they do. SetActive(true) shows it again.
  void SetCursorShown(bool shown);

  // Each menu owns its own cursor sprite. This is not a link to a parent.
  Task CursorTask() const;

  // Geometry always reads the grid as rows and columns. Orientation only swaps
  // which one strides the scroll window in RebuildVisibleItems.
  u32 GridRows() const;
  void SetGridRows(u32 rows);
  u32 GridCols() const;

  u32 Orientation() const;

  bool RowMajor() const;
  f32 RowStride() const;
  f32 ColStride() const;
  int RowLength() const;
  int WindowRows() const;

  int SlotOf(int index) const;
  int IndexOf(int slot) const;

  bool CellAt(f32 x, f32 y, Cell &out) const;

  bool ScrollbarAt(int pages, Scrollbar &out) const;

  int RowEdgeDirection() const;

  // Sixteen bits wide, not thirty-two: AnimeMenu_Update loads it with
  // lhz r30, 0xD0(r31) at 0x8217E32C.
  u16 ScrollOffset() const;
  void SetScrollOffset(u16 offset);

  u32 ActiveFlag() const;
  void SetActiveFlag(u32 flag);

  u8 InputBits() const;
  void SetInputBits(u8 bits);

  // Paged lists stop a full window short of the end rather than on the last
  // entry, keeping a partial final page from scrolling past itself.
  u32 PagedMaxIndex() const;
  bool ScrollbarEnabled() const;
  // The cursor past either end comes back around.
  bool WrapEnabled() const;

  // SelectAll paints every item EnableWndType, DeselectAll paints every item
  // DisableWndType, which hides the cursor frame. Both need HasWndType, set
  // when the templates carry a WndType string variable.
  u32 SelectAll() const;
  u32 DeselectAll() const;
  void SetDeselectAll(u32 v);
  bool HasWndType() const;

  size_t TemplateCount() const;
  D2AnimeTask TemplateAt(size_t i) const;

  // The tint the next rebuild writes into each row's Color, by the entry's
  // enabled flag. AnimeMenu_Init reads both off the row template once.
  u32 EnableColor() const;
  u32 DisableColor() const;
  void SetEnableColor(u32 argb);
  void SetDisableColor(u32 argb);

  // Set to 1 triggers RebuildVisibleItems.
  u32 NeedsRebuild() const;
  void SetNeedsRebuild(u32 v);

  // Runs the rebuild AnimeMenu_Update runs after the cursor move (0x8217E380),
  // which acts when needsRebuild is set and, as there (0x8217E348), only for
  // a menu with entries. An item variable set after the parent update reaches
  // the visible slots this frame.
  void RebuildVisibleItems();

  // Gates the LT/RT/LB/RB page inputs.
  u32 ShoulderPageJump() const;

  // The engine moves this menu's cursor up and down only, and every other
  // input is the host's. Held here and cleared when the engine destroys the
  // menu, so an address reused by a later menu starts clear.
  bool IsVerticalOnly() const;
  void SetVerticalOnly(bool on);

  // Before the title launches.
  static void AttachTitle();

  // After the title unloaded. Clears the vertical only menus.
  static void DetachTitle();

  void SetActive(bool active);

  // Adds/removes templates from the scene tree, and hides overlapping menus
  // that otherwise crash.
  void SetVisibleAndPlay(bool visible);

  void AttachCursor();

  int CursorIndex() const;

  void SetCursorIndex(int index);

  // The row under the pointer and where the pointer sits along it, in the row
  // template's own coordinates. False when the pointer is over no row, which
  // is also what a pad press reports.
  bool PointerRowX(int &index, f32 &x) const;

  // The same reading for a row already chosen, whatever the pointer's height.
  // A drag latches onto its row this way rather than losing it the moment the
  // pointer slips off a 34px band.
  bool RowPointerX(int index, f32 &x) const;

  void ForEachTemplate(std::function<void(int, AnimeData)> cb) const;

  // Absolute entry index shown in a visible slot. Template slots are a scroll
  // window over the entry list, so slot i displays entry ItemDataIndex(i).
  // Returns 'slot' when the item data vector is not populated.
  int ItemDataIndex(int slot) const;

  // Whether the slot's row draws in EnableColor rather than DisableColor.
  bool ItemDataEnabled(int slot) const;

  // ForEachTemplate with the entry index behind each slot resolved. The index
  // can be past the end of the list, as a screen writing blanks into the
  // trailing slots needs to see.
  using RowFn = std::function<void(int slot, int index, AnimeData varBag)>;
  void ForEachSlot(const RowFn &fn) const;

  // The entry's enabled flag, which picks EnableColor or DisableColor for its
  // row on the next rebuild (0x8217EDEC, 0x8217EE24).
  void SetEntryEnabled(int index, bool enabled);

  void AddEntryData(int index, bool enabled);

  // Removes every entry and puts the cursor and the scroll window back on the
  // first row, as Camp_TopMenu_BuildEntries does before it adds its entries.
  void ResetAndRebuild();

  // Stores a string on an entry under the name of a row template variable.
  // The engine copies it into whichever slot shows the entry each time the
  // scroll window moves, and puts the template's own value back when the
  // entry leaves the slot.
  void SetItemString(int index, const char *name, std::u16string_view text);

  // SetItemString for a float template variable.
  void SetItemFloat(int index, const char *name, f32 value);

  // SetItemString for a pos variable, its x, y, w and h, at depth 0.
  void SetItemPos(int index, const char *name, f32 x, f32 y, f32 w, f32 h);

  // SetItemString for a color variable. A variable named Color takes the
  // place of the enabled tint on every rebuild, so an entry given one keeps
  // it until the entries are rebuilt.
  void SetItemColor(int index, const char *name, u32 argb);

  // Whether the row templates have run their Init.
  // AnimeMenu_UpdateTemplateVisuals applies no item variable before then
  // (0x8217EBAC), and RebuildVisibleItems clears needsRebuild either way.
  bool RowsInitialized() const;

  // Puts the cursor and the scroll window back after ResetAndRebuild, clamped
  // to the entries, with the cursor inside the window.
  // AnimeMenu_UpdateScrollOffset (0x8217FEC8) moves the window only when the
  // cursor is outside it.
  void SetCursorAndScroll(int cursor, int scroll);

  // How many entries the widget has. The cursor's upper bound and the drawn
  // cell count both come off this, so it is what makes a row reachable.
  int EntryCount() const;

  // Rows the grid is laid out for, which the CSV fixes and a screen adding a
  // row of its own has to raise.
  int RowCount() const;

  // Appends a row to the grid. The engine derives the row stride from the
  // extent and the row count, so the extent grows by one stride to leave the
  // rows already there where they are.
  void GrowGridByOneRow();
};

// One menu's cursor, remembered across frames. A list screen rebuilds its
// detail panel and row description only when the cursor moves somewhere new.
class D2AnimeCursor {
public:
  // A list whose entry vector the engine may not have built reports a cursor
  // no count can be checked against, so it passes kUnbounded and takes it.
  static constexpr size_t kUnbounded = 0;

  void Poll(const AnimeMenu &menu, size_t count,
            const std::function<void(int index)> &fn);
  void Poll(const AnimeMenu &menu, const std::function<void(int index)> &fn) {
    Poll(menu, kUnbounded, fn);
  }

  // Makes the next Poll report wherever the cursor is, for a screen changing
  // state: the panels below it belong to the old list.
  void Reset() { last_ = -1; }

private:
  int last_ = -1;
};

// The host copy of a menu's entries and the item variables on each. A setter
// reaches the engine only when its value differs from the one held, so a
// screen can state every row each frame and the engine copies a value only
// when it changed. Each rebuild applies the item variables of the entries in
// the scroll window to their slots, and hides the slots past the last entry
// (0x8217EB80).
class MenuEntries {
public:
  // Gives the menu count entries, all enabled, keeping the cursor and the
  // scroll window. A menu that holds count entries keeps them.
  void Resize(AnimeMenu menu, int count);
  int Count() const { return static_cast<int>(entries_.size()); }

  void SetEnabled(int index, bool enabled);
  void SetString(int index, const char *name, std::string_view utf8);
  void SetFloat(int index, const char *name, f32 value);
  void SetColor(int index, const char *name, u32 argb);
  void SetPos(int index, const char *name, f32 x, f32 y, f32 w, f32 h);

  // After the menu is destroyed.
  void Reset();

private:
  using Value = std::variant<std::u16string, f32, u32, std::array<f32, 4>>;
  struct Entry {
    bool enabled = true;
    std::unordered_map<std::string, Value> vars;
  };

  // Stores the value and reports whether it differs from the one held.
  bool Update(int index, const char *name, Value value);

  AnimeMenu menu_;
  std::vector<Entry> entries_;
};

} // namespace bd::engine
