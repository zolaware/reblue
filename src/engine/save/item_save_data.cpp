/**
 * @file    engine/save/item_save_data.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#include "engine/save/item_save_data.h"

#include <algorithm>
#include <cstddef>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <rex/ppc/hook.h>
#include <rex/ppc/midasm.h>

#include "core/logging.h"
#include "core/mem.h"
#include "engine/battle/battle_task.h"
#include "engine/battle/ene_task.h"
#include "engine/chara/chara.h"
#include "engine/events.h"
#include "engine/game/game.h"
#include "engine/gmk/gimmicks.h"
#include "engine/gmk/gmk_window.h"
#include "engine/gmk/react_gim.h"
#include "engine/lua/lua_events.h"
#include "engine/lua/lua_mods.h"
#include "engine/script/scene_file.h"
#include "engine/script/script_man_task.h"
#include "engine/script/script_vars.h"

namespace bd::engine {

namespace {

constexpr u32 kCountMax = 99;
constexpr u32 kGoldMax = 99999999u;

struct ItemSlot_t {
  /* 0x00 */ be_u32 itemId;
  /* 0x04 */ be_u32 count;
};
static_assert(offsetof(ItemSlot_t, itemId) == 0x00);
static_assert(offsetof(ItemSlot_t, count) == 0x04);
REX_STATIC_ASSERT_SIZE(ItemSlot_t, 0x08);

struct ItemSaveData_t {
  /* 0x0000 */ ItemSlot_t slots[ItemSaveData::kSlotCount];
  /* 0x1000 */ be_u32 gold;
  /* 0x1004 */ be_u32 medals;
  /* 0x1008 */ be_u32 unk_0x1008;
};
static_assert(offsetof(ItemSaveData_t, slots) == 0x0000);
static_assert(offsetof(ItemSaveData_t, gold) == 0x1000);
static_assert(offsetof(ItemSaveData_t, medals) == 0x1004);
REX_STATIC_ASSERT_SIZE(ItemSaveData_t, 0x100C);

struct CartReplacement {
  u32 entry = 0;
  ItemSaveData::Item added;
};

struct HeldPoint {
  u32 gimmick = 0;
  u32 kind = 0;
  u32 item = 0;
  i32 count = 0;
};

struct HostState {
  std::optional<ItemSource> itemSource;
  std::optional<ItemLocationKey> itemLocation;
  std::optional<u32> shopTable;
  bool addStopped = false;
  std::vector<CartReplacement> cartReplacements;
  std::optional<HeldPoint> heldPoint;
  u32 itemDrop = 0;
  std::optional<u32> addReplacement;
};

std::optional<HostState> g_host;

constexpr u32 kShopKindTableLimit = 3;

struct ShopOpen_t {
  /* 0x00 */ ScriptOpRecord_t header;
  /* 0x08 */ be_u32 mode;
  /* 0x0C */ be_u32 table;
};
static_assert(offsetof(ShopOpen_t, mode) == 0x08);
static_assert(offsetof(ShopOpen_t, table) == 0x0C);

struct ShopTask_t {
  /* 0x000 */ u8 _pad000[0xE4];
  /* 0x0E4 */ be_u32 cartBegin;
  /* 0x0E8 */ be_u32 cartEnd;
  /* 0x0EC */ u8 _pad0EC[0x138 - 0xEC];
  /* 0x138 */ be_i32 total;
  /* 0x13C */ u8 _pad13C[0x2D4 - 0x13C];
  /* 0x2D4 */ be_u32 negotiation;
};
static_assert(offsetof(ShopTask_t, cartBegin) == 0x0E4);
static_assert(offsetof(ShopTask_t, cartEnd) == 0x0E8);
static_assert(offsetof(ShopTask_t, total) == 0x138);
static_assert(offsetof(ShopTask_t, negotiation) == 0x2D4);

struct ShopCartEntry_t {
  /* 0x00 */ be_i32 item;
  /* 0x04 */ u8 _pad04[0x1C - 0x04];
  /* 0x1C */ be_i32 count;
  /* 0x20 */ be_i32 price;
  /* 0x24 */ u8 _pad24[0x30 - 0x24];
};
static_assert(offsetof(ShopCartEntry_t, count) == 0x1C);
static_assert(offsetof(ShopCartEntry_t, price) == 0x20);
REX_STATIC_ASSERT_SIZE(ShopCartEntry_t, 0x30);

std::optional<ItemLocationKey> ShopLocation(u32 item) {
  if (!g_host->shopTable)
    return std::nullopt;
  ItemLocationKey out;
  out.key = std::format("shop/{}/{}", *g_host->shopTable, item);
  out.source = ItemSource::kShop;
  out.map = Game::Get().ScriptManTask().Script().Name();
  out.shop = g_host->shopTable;
  out.item = item;
  return out;
}

i32 OfferShopCart(u32 shop) {
  g_host->cartReplacements.clear();
  if (!LuaMods::Get().HasHandlers(kLuaPreItemAddedEvent))
    return 0;
  const auto *task = mem::try_at<const ShopTask_t>(shop);
  if (!task)
    return 0;
  const u32 begin = static_cast<u32>(task->cartBegin);
  const u32 end = static_cast<u32>(task->cartEnd);
  if (!begin || end < begin)
    return 0;
  i32 stopped = 0;
  for (u32 at = begin; at + sizeof(ShopCartEntry_t) <= end;
       at += sizeof(ShopCartEntry_t)) {
    auto *entry = mem::try_at<ShopCartEntry_t>(at);
    if (!entry)
      break;
    const i32 item = static_cast<i32>(entry->item);
    const i32 count = static_cast<i32>(entry->count);
    if (item <= 0 || count <= 0)
      continue;
    const std::optional<ItemSaveData::Item> added = RunPreItemAdded(
        {.itemId = static_cast<u32>(item),
         .count = static_cast<u32>(count),
         .origin = {.source = ItemSource::kShop,
                    .location = ShopLocation(static_cast<u32>(item))}});
    if (!added) {
      stopped += count * static_cast<i32>(entry->price);
      entry->count = 0;
    } else if (added->id != static_cast<u32>(item) ||
               added->count != static_cast<u32>(count)) {
      g_host->cartReplacements.push_back({at, *added});
    }
  }
  return stopped;
}

std::optional<ItemSaveData::Item> ExtractCartReplacement(u32 entry) {
  std::vector<CartReplacement> &replacements = g_host->cartReplacements;
  for (auto it = replacements.begin(); it != replacements.end(); ++it) {
    if (it->entry != entry)
      continue;
    const ItemSaveData::Item added = it->added;
    replacements.erase(it);
    return added;
  }
  return std::nullopt;
}

// The flag value at which a search point shows its lock message.
constexpr u32 kFlagLocked = 2;

struct GmkItemDrop_t {
  /* 0x000 */ u8 _pad000[0x7A4];
  /* 0x7A4 */ be_u32 mode;
  /* 0x7A8 */ be_u32 kind;
  /* 0x7AC */ be_i32 item;
  /* 0x7B0 */ be_i32 count;
  /* 0x7B4 */ u8 unk_0x7B4[0x8D4 - 0x7B4];
  /* 0x8D4 */ be_u32 window;
};
static_assert(offsetof(GmkItemDrop_t, mode) == 0x7A4);
static_assert(offsetof(GmkItemDrop_t, kind) == 0x7A8);
static_assert(offsetof(GmkItemDrop_t, item) == 0x7AC);
static_assert(offsetof(GmkItemDrop_t, count) == 0x7B0);
static_assert(offsetof(GmkItemDrop_t, window) == 0x8D4);


void SetDropItem(u32 drop, const ItemSaveData::Item &added) {
  auto *self = mem::try_at<GmkItemDrop_t>(drop);
  if (!self)
    return;
  if (const u32 window = static_cast<u32>(self->window)) {
    GmkWindow::SetAskedItem(window, added.id, added.count);
    return;
  }
  self->item = static_cast<i32>(added.id);
  self->count = static_cast<i32>(added.count);
}

std::optional<ItemOrigin> SearchPointOrigin() {
  if (g_host->itemSource != ItemSource::kSearchPoint)
    return std::nullopt;
  return ItemOrigin{.source = *g_host->itemSource,
                    .location = g_host->itemLocation};
}

i32 DropCount(u32 drop) {
  const auto *self = mem::try_at<const GmkItemDrop_t>(drop);
  return self ? static_cast<i32>(self->count) : 0;
}

void SetDropCount(u32 drop, u32 count) {
  if (auto *self = mem::try_at<GmkItemDrop_t>(drop))
    self->count = static_cast<i32>(count);
}

std::optional<ItemLocationKey> SearchPointLocation(u32 gimmick) {
  const auto *self = mem::try_at<const ReactGim_t>(gimmick);
  if (!self)
    return std::nullopt;
  const i32 flag = static_cast<i32>(self->point.flag);
  if (flag < 0 || static_cast<u32>(flag) > ScriptVars::kFlagMax)
    return std::nullopt;
  const std::string stem = Game::Get().ScriptManTask().Script().Name();
  for (ItemLocationKey &location : Gimmicks::Get().Locations(stem))
    if (location.source == ItemSource::kSearchPoint &&
        location.flag == static_cast<u32>(flag))
      return std::move(location);
  return std::nullopt;
}

void RestorePoint(u32 gimmick) {
  const std::optional<HeldPoint> held =
      std::exchange(g_host->heldPoint, std::nullopt);
  if (!held || held->gimmick != gimmick)
    return;
  if (auto *self = mem::try_at<ReactGim_t>(gimmick)) {
    self->point.kind = held->kind;
    self->point.param = held->item;
    self->point.paramNum = held->count;
  }
}

void OfferSearchPoint(u32 gimmick, u32 flagValue) {
  RestorePoint(gimmick);
  if (flagValue == kFlagLocked ||
      !LuaMods::Get().HasHandlers(kLuaPreSearchPointExaminedEvent))
    return;
  const std::optional<ItemLocationKey> location = SearchPointLocation(gimmick);
  if (!location)
    return;
  const std::optional<SearchPointFill> fill =
      RunPreSearchPointExamined(*location);
  auto *self = fill ? mem::try_at<ReactGim_t>(gimmick) : nullptr;
  if (!self)
    return;
  g_host->heldPoint = HeldPoint{.gimmick = gimmick,
                          .kind = static_cast<u32>(self->point.kind),
                          .item = static_cast<u32>(self->point.param),
                          .count = static_cast<i32>(self->point.paramNum)};
  self->point.kind = static_cast<u32>(fill->kind);
  self->point.param = fill->item;
  self->point.paramNum = static_cast<i32>(fill->count);
}

std::optional<ItemLocationKey> StealLocation(u32 enemy) {
  const EneTask task = EneTask::FromChara(Chara(enemy));
  if (!task)
    return std::nullopt;
  const u32 row = static_cast<u32>(task.TypeId());
  ItemLocationKey out;
  out.map = Game::Get().ScriptManTask().Script().Name();
  out.key = std::format("{}/steal/{}", out.map, row);
  out.source = ItemSource::kSteal;
  out.enemy = row;
  return out;
}

void SetItemSource(ItemSource source) {
  if (!g_host->itemSource)
    g_host->itemSource = source;
}

bool OffersPreItemAdded(ItemSource source) {
  switch (source) {
  case ItemSource::kSearchPoint:
  case ItemSource::kVictoryDrop:
  case ItemSource::kSteal:
  case ItemSource::kMinigame:
  case ItemSource::kDownload:
    return true;
  default:
    return false;
  }
}

// Whether a handler reads the location latched for an add from source.
bool LocationWatched(ItemSource source) {
  const LuaMods &mods = LuaMods::Get();
  if (mods.HasHandlers(PostItemAdded::kName) ||
      (OffersPreItemAdded(source) && mods.HasHandlers(kLuaPreItemAddedEvent)))
    return true;
  return source == ItemSource::kSearchPoint &&
         (mods.HasHandlers(kLuaPreGoldAddedEvent) ||
          mods.HasHandlers(kLuaPreMedalsAddedEvent));
}

bool CountsWatched() {
  const LuaMods &mods = LuaMods::Get();
  return mods.HasHandlers(PostItemAdded::kName) ||
         mods.HasHandlers(ItemRemoved::kName);
}

std::string_view SourceName(std::optional<ItemSource> source) {
  const EnumEntry *entry =
      source ? kItemSourceSet.Holding(static_cast<u32>(*source)) : nullptr;
  return entry ? entry->name : std::string_view("none");
}

} // namespace

u32 ItemSaveData::Gold() const {
  const auto *self = Self<ItemSaveData_t>();
  return self ? static_cast<u32>(self->gold) : 0;
}

bool ItemSaveData::SetGold(u32 v) {
  auto *self = Self<ItemSaveData_t>();
  if (!self)
    return false;
  self->gold = std::min(v, kGoldMax);
  return true;
}

u32 ItemSaveData::Medals() const {
  const auto *self = Self<ItemSaveData_t>();
  return self ? static_cast<u32>(self->medals) : 0;
}

bool ItemSaveData::SetMedals(u32 v) {
  auto *self = Self<ItemSaveData_t>();
  if (!self)
    return false;
  self->medals = std::min(v, kMedalsMax);
  return true;
}

size_t ItemSaveData::SlotCount() const { return kSlotCount; }

ItemSaveData::Item ItemSaveData::At(size_t slot) const {
  const auto *self = Self<ItemSaveData_t>();
  if (!self || slot >= kSlotCount)
    return {};
  const ItemSlot_t &entry = self->slots[slot];
  return Item{static_cast<u32>(entry.itemId), static_cast<u32>(entry.count)};
}

bool ItemSaveData::SetAt(size_t slot, u32 itemId, u32 count) {
  auto *self = Self<ItemSaveData_t>();
  if (!self || slot >= kSlotCount)
    return false;
  ItemSlot_t &entry = self->slots[slot];
  entry.itemId = itemId;
  entry.count = std::min(count, kCountMax);
  return true;
}

u32 ItemSaveData::Count(u32 itemId) const {
  const auto *self = Self<ItemSaveData_t>();
  if (!self || itemId == 0)
    return 0;
  u32 total = 0;
  for (const ItemSlot_t &entry : self->slots)
    if (static_cast<u32>(entry.itemId) == itemId)
      total += static_cast<u32>(entry.count);
  return total;
}

void ItemSaveData::SetOrigin(const ItemOrigin &origin) {
  g_host->itemSource = origin.source;
  g_host->itemLocation = origin.location;
}

void ItemSaveData::ClearOrigin() {
  g_host->itemSource.reset();
  g_host->itemLocation.reset();
  g_host->itemDrop = 0;
}

void ItemSaveData::SetShopTable(std::optional<u32> table) {
  g_host->shopTable = table;
}

void ItemSaveData::PublishChange(u32 itemId, u32 before, u32 after,
                                 std::optional<ItemSource> source,
                                 std::optional<ItemLocationKey> location) {
  if (after != before)
    REXBD_DEBUG("item_hooks: {} item {} x{} source {}",
                after > before ? "added" : "removed", itemId,
                after > before ? after - before : before - after,
                SourceName(source));
  if (after > before)
    Events::Publish(
        PostItemAdded{itemId, after - before, source, std::move(location)});
  else if (after < before)
    Events::Publish(ItemRemoved{itemId, before - after, source});
}

void ItemSaveData::AttachTitle() {
  g_host.emplace();
}

void ItemSaveData::DetachTitle() {
  g_host.reset();
}

size_t ItemSaveData::UsedCount() const {
  const auto *self = Self<ItemSaveData_t>();
  if (!self)
    return 0;
  size_t used = 0;
  for (const ItemSlot_t &entry : self->slots)
    if (static_cast<u32>(entry.itemId) != 0)
      ++used;
  return used;
}

} // namespace bd::engine

REX_DETOUR(bdScriptOpGiveGold, u32, (u32 script, u32 operands)) {
  const u32 before = bd::engine::Game::Get().ItemSaveData().Gold();
  const u32 result = original(script, operands);
  const u32 after = bd::engine::Game::Get().ItemSaveData().Gold();
  if (after != before)
    bd::engine::Events::Publish(bd::engine::GoldChanged{before, after});
  return result;
}

REX_DETOUR(bdInventoryAddItem, i32, (u32 data, i32 itemId, i32 count)) {
  const std::optional<bd::engine::ItemSource> source =
      std::exchange(bd::engine::g_host->itemSource, std::nullopt);
  std::optional<bd::engine::ItemLocationKey> location =
      std::exchange(bd::engine::g_host->itemLocation, std::nullopt);
  const u32 drop = std::exchange(bd::engine::g_host->itemDrop, 0);
  bd::engine::g_host->addStopped = false;
  bd::engine::g_host->addReplacement.reset();
  if (itemId <= 0)
    return original(data, itemId, count);
  const bd::engine::ItemSaveData items(data);
  u32 id = static_cast<u32>(itemId);
  if (source && count > 0 && bd::engine::OffersPreItemAdded(*source)) {
    const std::optional<bd::engine::ItemSaveData::Item> added =
        bd::engine::RunPreItemAdded(bd::engine::PreItemAdded{
            .itemId = id,
            .count = static_cast<u32>(count),
            .origin = {.source = *source, .location = location}});
    if (!added) {
      bd::engine::g_host->addStopped = true;
      return static_cast<i32>(items.Count(id));
    }
    if (added->id != id || added->count != static_cast<u32>(count)) {
      id = added->id;
      count = static_cast<i32>(added->count);
      bd::engine::g_host->addReplacement = id;
      bd::engine::SetDropItem(drop, *added);
    }
  }
  if (!bd::engine::CountsWatched())
    return original(data, static_cast<i32>(id), count);
  const u32 before = items.Count(id);
  const i32 result = original(data, static_cast<i32>(id), count);
  bd::engine::ItemSaveData::PublishChange(id, before, items.Count(id), source,
                                          std::move(location));
  return result;
}

REX_DETOUR(bdInventoryRemoveItem, i32, (u32 data, i32 itemId, i32 count)) {
  const std::optional<bd::engine::ItemSource> source =
      std::exchange(bd::engine::g_host->itemSource, std::nullopt);
  bd::engine::g_host->itemLocation.reset();
  if (itemId <= 0 || !bd::engine::CountsWatched())
    return original(data, itemId, count);
  const bd::engine::ItemSaveData items(data);
  const u32 id = static_cast<u32>(itemId);
  const u32 before = items.Count(id);
  const i32 result = original(data, itemId, count);
  bd::engine::ItemSaveData::PublishChange(id, before, items.Count(id), source);
  return result;
}

// bdScriptOpGiveItem and bdScriptOpEquipItem
REX_MIDASM_HOOK(bdItemSourceScriptHook, ()) {
  bd::engine::SetItemSource(bd::engine::ItemSource::kScript);
}
REX_MIDASM_AT(bdItemSourceScriptHook, kbdItemSourceScriptHook_1, before);
REX_MIDASM_AT(bdItemSourceScriptHook, kbdItemSourceScriptHook_2, before);
REX_MIDASM_AT(bdItemSourceScriptHook, kbdItemSourceScriptHook_3, before);
REX_MIDASM_AT(bdItemSourceScriptHook, kbdItemSourceScriptHook_4, before);
REX_MIDASM_AT(bdItemSourceScriptHook, kbdItemSourceScriptHook_5, before);
REX_MIDASM_AT(bdItemSourceScriptHook, kbdItemSourceScriptHook_6, before);

// Gmk__ReactGim__Update
REX_MIDASM_HOOK(bdItemSourceSearchPointHook, (u32 gimmick, u32 drop)) {
  if (bd::engine::g_host->itemSource)
    return;
  bd::engine::g_host->itemSource = bd::engine::ItemSource::kSearchPoint;
  if (bd::engine::LocationWatched(bd::engine::ItemSource::kSearchPoint))
    bd::engine::g_host->itemLocation = bd::engine::SearchPointLocation(gimmick);
  bd::engine::g_host->itemDrop = drop;
}
REX_MIDASM_AT(bdItemSourceSearchPointHook, kbdItemSourceSearchPointHook, before,
              r31, r3);

// Gmk__ReactGim__Update starts an examination, r22 the flag value.
REX_MIDASM_HOOK(bdSearchPointExaminedHook, (u32 gimmick, u32 flagValue)) {
  bd::engine::OfferSearchPoint(gimmick, flagValue);
}
REX_MIDASM_AT(bdSearchPointExaminedHook, kbdSearchPointExaminedHook, before,
              r31, r22);

// Gmk__ReactGim__Update ends every examination here.
REX_MIDASM_HOOK(bdSearchPointExaminedEndHook, (u32 gimmick)) {
  bd::engine::RestorePoint(gimmick);
}
REX_MIDASM_AT(bdSearchPointExaminedEndHook, kbdSearchPointExaminedEndHook,
              before, r31);

// Gmk__ItemDrop__Update
REX_MIDASM_HOOK(bdItemSourceVictoryDropHook, (u32 drop)) {
  if (bd::engine::g_host->itemSource)
    return;
  bd::engine::g_host->itemSource = bd::engine::ItemSource::kVictoryDrop;
  bd::engine::g_host->itemDrop = drop;
}
REX_MIDASM_AT(bdItemSourceVictoryDropHook, kbdItemSourceVictoryDropHook_1,
              before, r31);
REX_MIDASM_AT(bdItemSourceVictoryDropHook, kbdItemSourceVictoryDropHook_2,
              before, r31);
REX_MIDASM_AT(bdItemSourceVictoryDropHook, kbdItemSourceVictoryDropHook_3,
              before, r31);

// After Gmk__ItemDrop__Collect, which pays gold and medals with no add
REX_MIDASM_HOOK(bdItemSourceClearHook, ()) {
  bd::engine::ItemSaveData::ClearOrigin();
}
REX_MIDASM_AT(bdItemSourceClearHook, kbdItemSourceClearHook_1, before);
REX_MIDASM_AT(bdItemSourceClearHook, kbdItemSourceClearHook_2, before);
REX_MIDASM_AT(bdItemSourceClearHook, kbdItemSourceClearHook_3, before);

// Gmk__ItemDrop__Collect
REX_MIDASM_BRANCH(bdSearchPointGoldHook, (u32 drop)) {
  if (!bd::engine::LuaMods::Get().HasHandlers(
          bd::engine::kLuaPreGoldAddedEvent))
    return false;
  const std::optional<bd::engine::ItemOrigin> origin =
      bd::engine::SearchPointOrigin();
  const i32 amount = bd::engine::DropCount(drop);
  if (!origin || amount <= 0)
    return false;
  const std::optional<u32> added = bd::engine::RunPreGoldAdded(
      {.amount = static_cast<u32>(amount), .origin = *origin});
  if (!added)
    return true;
  if (*added != static_cast<u32>(amount))
    bd::engine::SetDropCount(drop, *added);
  return false;
}
REX_MIDASM_AT(bdSearchPointGoldHook, kbdSearchPointGoldHook, before,
              kbdSearchPointGoldHook_Target, r31);

REX_MIDASM_BRANCH(bdSearchPointMedalsHook, (u32 drop)) {
  if (!bd::engine::LuaMods::Get().HasHandlers(
          bd::engine::kLuaPreMedalsAddedEvent))
    return false;
  const std::optional<bd::engine::ItemOrigin> origin =
      bd::engine::SearchPointOrigin();
  const i32 count = bd::engine::DropCount(drop);
  if (!origin || count <= 0)
    return false;
  const std::optional<u32> added = bd::engine::RunPreMedalsAdded(
      {.count = static_cast<u32>(count), .origin = *origin});
  if (!added)
    return true;
  if (*added != static_cast<u32>(count))
    bd::engine::SetDropCount(drop, *added);
  return false;
}
REX_MIDASM_AT(bdSearchPointMedalsHook, kbdSearchPointMedalsHook, before,
              kbdSearchPointMedalsHook_Target, r31);

// bdShopDataLoad loads a table for kind (mode >> 16) & 0xFF < 3.
REX_MIDASM_HOOK(bdShopOpenHook, (u32 record, u32 kind)) {
  const auto *open = bd::mem::try_at<const bd::engine::ShopOpen_t>(record);
  std::optional<u32> table;
  if (open && kind < bd::engine::kShopKindTableLimit)
    table = static_cast<u32>(open->table);
  bd::engine::ItemSaveData::SetShopTable(table);
}
REX_MIDASM_AT(bdShopOpenHook, kbdShopOpenHook, before, r29, r30);

// Shop__MainTask__BuyItem pays the cart here, then adds each entry.
REX_MIDASM_HOOK(bdShopPayHook, (u32 shop, PPCRegister &price)) {
  const i32 stopped = bd::engine::OfferShopCart(shop);
  if (stopped <= 0)
    return;
  auto *task = bd::mem::try_at<bd::engine::ShopTask_t>(shop);
  if (!task)
    return;
  const i32 total =
      std::max(static_cast<i32>(task->total) - stopped, i32{0});
  task->total = total;
  price.u32 = static_cast<u32>(task->negotiation ? total / 2 : total);
}
REX_MIDASM_AT(bdShopPayHook, kbdShopPayHook, before, r3, r4);

// Shop__MainTask__BuyItem adds entry r9 after its +0x2C purchase variable.
REX_MIDASM_HOOK(bdItemSourceShopBuyHook,
                (u32 entry, PPCRegister &item, PPCRegister &count)) {
  if (!bd::engine::g_host->itemSource) {
    bd::engine::g_host->itemSource = bd::engine::ItemSource::kShop;
    if (bd::engine::LocationWatched(bd::engine::ItemSource::kShop))
      bd::engine::g_host->itemLocation = bd::engine::ShopLocation(item.u32);
  }
  if (const std::optional<bd::engine::ItemSaveData::Item> added =
          bd::engine::ExtractCartReplacement(entry)) {
    item.u32 = added->id;
    count.u32 = added->count;
  }
}
REX_MIDASM_AT(bdItemSourceShopBuyHook, kbdItemSourceShopBuyHook, before, r9, r4,
              r5);

// Shop__MainTask__SellItem
REX_MIDASM_HOOK(bdItemSourceShopHook, ()) {
  bd::engine::SetItemSource(bd::engine::ItemSource::kShop);
}
REX_MIDASM_AT(bdItemSourceShopHook, kbdItemSourceShopHook, before);

// BattleCharaTask__ApplyActionToTarget
REX_MIDASM_HOOK(bdItemSourceStealHook, (u32 enemy)) {
  if (bd::engine::g_host->itemSource)
    return;
  bd::engine::g_host->itemSource = bd::engine::ItemSource::kSteal;
  if (bd::engine::LocationWatched(bd::engine::ItemSource::kSteal))
    bd::engine::g_host->itemLocation = bd::engine::StealLocation(enemy);
}
REX_MIDASM_AT(bdItemSourceStealHook, kbdItemSourceStealHook_1, before, r31);
REX_MIDASM_AT(bdItemSourceStealHook, kbdItemSourceStealHook_2, before, r26);
REX_MIDASM_AT(bdItemSourceStealHook, kbdItemSourceStealHook_3, before, r26);
REX_MIDASM_AT(bdItemSourceStealHook, kbdItemSourceStealHook_4, before, r26);

// BattleCharaTask__ApplyActionResult shows the steal message for the item at
// +0x558 above zero.
REX_MIDASM_HOOK(bdStealMessageHook, (u32 thief)) {
  const bool stopped = std::exchange(bd::engine::g_host->addStopped, false);
  const std::optional<u32> replacement =
      std::exchange(bd::engine::g_host->addReplacement, std::nullopt);
  if (!stopped && !replacement)
    return;
  if (auto *task = bd::mem::try_at<bd::engine::BattleCharaTask_t>(thief))
    task->stolenItem = stopped ? 0 : static_cast<i32>(*replacement);
}
REX_MIDASM_AT(bdStealMessageHook, kbdStealMessageHook_1, before, r19);
REX_MIDASM_AT(bdStealMessageHook, kbdStealMessageHook_2, before, r19);
REX_MIDASM_AT(bdStealMessageHook, kbdStealMessageHook_3, before, r19);

// bdBattleSceneActionStep and BattleCharaTask__ApplyActionResult
REX_MIDASM_HOOK(bdItemSourceBattleHook, ()) {
  bd::engine::SetItemSource(bd::engine::ItemSource::kBattle);
}
REX_MIDASM_AT(bdItemSourceBattleHook, kbdItemSourceBattleHook_1, before);
REX_MIDASM_AT(bdItemSourceBattleHook, kbdItemSourceBattleHook_2, before);

// Camp__Item__MainTask__UseSelected, Camp__Recover__MainTask__UseSelected
// and Camp__Item__MainTask__Update (0x822DFA18)
REX_MIDASM_HOOK(bdItemSourceCampHook, ()) {
  bd::engine::SetItemSource(bd::engine::ItemSource::kCamp);
}
REX_MIDASM_AT(bdItemSourceCampHook, kbdItemSourceCampHook_1, before);
REX_MIDASM_AT(bdItemSourceCampHook, kbdItemSourceCampHook_2, before);
REX_MIDASM_AT(bdItemSourceCampHook, kbdItemSourceCampHook_3, before);

// Camp__Equip__MainTask__EquipSelected, Camp__Shadow__MainTask__SetActiveClass,
// bdGameRequestApplyPartySetup (0x820C50E8) and bdUnequipSpecialAccessories
REX_MIDASM_HOOK(bdItemSourceEquipmentHook, ()) {
  bd::engine::SetItemSource(bd::engine::ItemSource::kEquipment);
}
REX_MIDASM_AT(bdItemSourceEquipmentHook, kbdItemSourceEquipmentHook_1, before);
REX_MIDASM_AT(bdItemSourceEquipmentHook, kbdItemSourceEquipmentHook_2, before);
REX_MIDASM_AT(bdItemSourceEquipmentHook, kbdItemSourceEquipmentHook_3, before);
REX_MIDASM_AT(bdItemSourceEquipmentHook, kbdItemSourceEquipmentHook_4, before);
REX_MIDASM_AT(bdItemSourceEquipmentHook, kbdItemSourceEquipmentHook_5, before);

// MoonLaser__ResultTask__Update (0x820DA018)
REX_MIDASM_HOOK(bdItemSourceMinigameHook, ()) {
  bd::engine::SetItemSource(bd::engine::ItemSource::kMinigame);
}
REX_MIDASM_AT(bdItemSourceMinigameHook, kbdItemSourceMinigameHook, before);

// GameDownloadAutoExec__ProcessCommand (0x82361B20)
REX_MIDASM_HOOK(bdItemSourceDownloadHook, ()) {
  bd::engine::SetItemSource(bd::engine::ItemSource::kDownload);
}
REX_MIDASM_AT(bdItemSourceDownloadHook, kbdItemSourceDownloadHook_1, before);
REX_MIDASM_AT(bdItemSourceDownloadHook, kbdItemSourceDownloadHook_2, before);
