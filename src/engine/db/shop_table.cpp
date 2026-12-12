/**
 * @file    engine/db/shop_table.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 * @license   BSD 3-Clause License
 */
#include "engine/db/game_tables.h"

#include <algorithm>
#include <cstddef>
#include <format>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/logging.h"
#include "engine/db/database_file.h"
#include "vfs/vfs.h"

namespace bd::engine {

namespace {

// The shop parser 0x8219AFD0 reads a row as id,price, with the trailing comma.
constexpr u32 kShopIdCell = 0;

// The shop parser 0x8219AFD0 skips the first row, the header of every file.
constexpr u32 kShopHeaderFile = 1;

std::string ShopFile(u32 shop) {
  return std::format("database\\shop\\shoptbl{:03}.u16", shop);
}

std::string ShopRow(u32 item, std::optional<u32> price) {
  return std::format("{},{},", item,
                     price && *price ? std::to_string(*price) : std::string());
}

} // namespace

std::optional<std::string> GameTables::EditShop(std::string_view owner,
                                                u32 shop, u32 item,
                                                std::optional<u32> price,
                                                bool remove) {
  if (std::optional<std::string> refused = ShopRefused(shop))
    return refused;
  const ModRowKey *row = ItemRow(item);
  const bool added = row && DefinedItemId(*row) == item;
  if (!ItemIsStock(item) && !added)
    return std::format("takes a stock item or one db.item:Add added, and {} "
                       "is neither",
                       item);
  std::erase_if(shopEdits_, [&](const ShopEdit &edit) {
    return edit.owner == owner && edit.shop == shop && edit.item == item;
  });
  shopEdits_.push_back({std::string(owner), shop, item, price, remove});
  MountShops();
  return std::nullopt;
}

std::optional<std::string> GameTables::ShopRefused(u32 shop) const {
  if (AddedShopOf(shop))
    return std::nullopt;
  const std::string file = ShopFile(shop);
  if (shop == 0 || shop > kShopMax ||
      !vfs::VFS::Get().Files().Base(vfs::Key::FromRelative(file)))
    return std::format("takes a stock shop or one shop.Add added, and {} "
                       "does not exist",
                       file);
  return std::nullopt;
}

const GameTables::AddedShop *GameTables::AddedShopOf(u32 number) const {
  for (const AddedShop &shop : addedShops_)
    if (shop.number == number)
      return &shop;
  return nullptr;
}

std::optional<std::string> GameTables::AddShop(std::string_view owner,
                                               const ModRowKey &row,
                                               std::vector<ShopGood> goods,
                                               u32 &number) {
  const std::string header = ShopFile(kShopHeaderFile);
  if (!vfs::VFS::Get().Files().Base(vfs::Key::FromRelative(header)))
    return std::format("cannot read {}, the file a new shop copies its "
                       "header row from",
                       header);
  for (size_t i = 0; i < goods.size(); ++i) {
    ShopGood &good = goods[i];
    if (const ModRowKey *added = ItemRow(good.item))
      good.added = *added;
    if (good.added ? DefinedItemId(*good.added) != good.item
                   : !ItemIsStock(good.item))
      return std::format("takes a stock item or one db.item:Add added, and "
                         "{} is neither",
                         good.item);
    for (size_t j = 0; j < i; ++j)
      if (goods[j].item == good.item)
        return std::format("lists item {} twice", good.item);
  }

  const auto kept = shopNumbers_.find(row);
  if (kept != shopNumbers_.end()) {
    number = kept->second;
  } else {
    std::set<u32> taken;
    for (const auto &[key, held] : shopNumbers_)
      taken.insert(held);
    number = 0;
    for (u32 n = kShopAddedFirst; n <= kShopAddedLast && !number; ++n)
      if (!taken.contains(n))
        number = n;
    if (!number)
      return std::format("has no free shop number, the {} numbers from {} to "
                         "{} are in use",
                         kShopAddedLast - kShopAddedFirst + 1, kShopAddedFirst,
                         kShopAddedLast);
    shopNumbers_[row] = number;
    REXBD_DEBUG("game_tables shop '{}' takes number {} this run", row.Text(),
                number);
  }
  std::erase_if(addedShops_,
                [&row](const AddedShop &shop) { return shop.row == row; });
  addedShops_.push_back({row, std::string(owner), number, std::move(goods)});
  MountShops();
  return std::nullopt;
}

void GameTables::MountShops() {
  vfs::FileSystem &files = vfs::VFS::Get().Files();
  const auto stale = [this](const ShopEdit &edit) {
    const ModRowKey *added = ItemRow(edit.item);
    return !edit.remove && added && DefinedItemId(*added) != edit.item;
  };
  vfs::DbEdits edits;
  for (const ShopEdit &edit : shopEdits_) {
    if (stale(edit) || edit.shop >= kShopAddedFirst)
      continue;
    const std::string match = std::to_string(edit.item);
    const std::string row =
        edit.remove ? std::string() : ShopRow(edit.item, edit.price);
    edits[vfs::Key::FromRelative(ShopFile(edit.shop))].push_back(
        {kShopIdCell, match, std::nullopt, row, edit.remove});
  }
  if (edits.empty())
    files.Remove(kShopPatch);
  else
    files.AddPatch(std::string(kShopPatch), vfs::kPriorityMod, {},
                   std::move(edits));

  const std::optional<vfs::ReadResult> header = files.Base(
      vfs::Key::FromRelative(ShopFile(kShopHeaderFile)));
  const vfs::TableText table =
      vfs::TableText::Decode(header ? header->bytes : std::vector<u8>());
  const std::vector<std::string_view> headerRows = table.Rows();
  if (addedShops_.empty() || headerRows.empty()) {
    files.Remove(kShopFilesMount);
    return;
  }
  const std::string_view headerRow = headerRows.front();
  auto mount = std::make_shared<vfs::GeneratedMount>();
  for (const AddedShop &shop : addedShops_) {
    std::vector<std::pair<u32, std::optional<u32>>> rows;
    for (const ShopGood &good : shop.goods)
      if (!good.added || DefinedItemId(*good.added))
        rows.emplace_back(good.added ? *DefinedItemId(*good.added) : good.item,
                          good.price);
    for (const ShopEdit &edit : shopEdits_) {
      if (edit.shop != shop.number || stale(edit))
        continue;
      const auto held = [&edit](const std::pair<u32, std::optional<u32>> &r) {
        return r.first == edit.item;
      };
      if (edit.remove) {
        std::erase_if(rows, held);
        continue;
      }
      const auto found = std::find_if(rows.begin(), rows.end(), held);
      if (found != rows.end())
        found->second = edit.price;
      else
        rows.emplace_back(edit.item, edit.price);
    }
    std::string text = std::string(headerRow) + std::string(kLineBreak);
    for (const auto &[item, price] : rows)
      text += ShopRow(item, price) + std::string(kLineBreak);
    std::vector<u8> bytes = table.Encode(text);
    for (const vfs::Key &key : KeyVariants(ShopFile(shop.number)))
      mount->Set(key, [bytes] { return bytes; });
  }
  files.Add(std::string(kShopFilesMount), vfs::kPriorityGenerated,
            std::move(mount));
}

} // namespace bd::engine
