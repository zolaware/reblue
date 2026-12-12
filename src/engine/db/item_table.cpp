/**
 * @file    engine/db/item_table.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 * @license   BSD 3-Clause License
 */
#include "engine/db/game_tables.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <filesystem>
#include <format>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <rex/memory/endian.h>
#include <rex/platform/file.h>
#include <rex/string/text.h>

#include "core/guest_global.h"
#include "core/logging.h"
#include "core/memory_helpers.h"
#include "engine/db/database_file.h"
#include "vfs/vfs.h"

namespace bd::engine {

namespace {

constexpr u32 kItemConvNumberCell = 1;

// ImpItemSkill__ctor opens the word file of the game's language.
constexpr std::string_view kItemWordFile = "database\\itwd_xx.u16";

// bdEquipItemStatUpdate 0x822E43C0 shows item_rec\itm_%03d.dds of the item id.
constexpr std::string_view kItemPictureFile = "item_rec\\itm_{:03}.dds";
// bdAllocRenderBuffer 0x82285740 loads a file without DDS at byte 0 from 2048.
constexpr u64 kPictureDataAt = 2048;
constexpr u64 kPictureDDSHeader = 128;

// ImpItemSkill__TranslateItemRow reads any other subtype as 0.
constexpr std::array<u32, 3> kItemSubtypesUse{0, 1, 2};
constexpr std::array<u32, 6> kItemSubtypesEquipment{0, 1, 2, 4, 5, 6};
constexpr std::array<u32, 7> kItemSubtypesKey{0, 1, 2, 4, 5, 6, 7};

std::span<const u32> ItemSubtypes(u32 engineType) {
  if (engineType == kItemEngineTypeEquipment)
    return kItemSubtypesEquipment;
  if (engineType == kItemEngineTypeKey)
    return kItemSubtypesKey;
  return kItemSubtypesUse;
}

std::string NumbersText(std::span<const u32> numbers) {
  std::string out;
  for (size_t i = 0; i < numbers.size(); ++i) {
    if (i)
      out += i + 1 == numbers.size() ? " or " : ", ";
    out += std::to_string(numbers[i]);
  }
  return out;
}

// bdItemGetCategory 0x822E2430 derives the tab from type and subtype.
ItemCategory DerivedCategory(u32 engineType, u32 subtype) {
  if (engineType <= 2) {
    if (subtype == 2)
      return ItemCategory::kCure;
    if (subtype == 0)
      return ItemCategory::kAttack;
    if (subtype == 1 || subtype == 3)
      return ItemCategory::kSupport;
  }
  if (engineType == kItemEngineTypeSpellbook)
    return subtype == kItemSubtypeSpellbook ? ItemCategory::kMagicbook
                                            : ItemCategory::kGrow;
  if (engineType == kItemEngineTypeEquipment)
    return ItemCategory::kEquip;
  return ItemCategory::kImportant;
}

} // namespace

std::optional<std::string>
ItemDefinition::PictureRefused(std::string_view key) const {
  if (rex::string::utf8_lower_ascii(
          rex::string::PathToUTF8(pictureFile.extension())) != ".dds")
    return std::format("gives item '{}' the picture '{}', and a picture is a "
                       ".dds file",
                       key, picture);
  std::error_code ec;
  const u64 size = std::filesystem::file_size(pictureFile, ec);
  const auto head = rex::platform::ReadHostFile(pictureFile, 0, 4);
  if (ec || !head || head->size() != 4)
    return std::format("cannot read the picture '{}' of item '{}'", picture,
                       key);
  if ((*head)[0] == 'D' && (*head)[1] == 'D' && (*head)[2] == 'S') {
    if (size >= kPictureDDSHeader)
      return std::nullopt;
  } else {
    const u64 data = rex::memory::load_and_swap<u32>(head->data());
    if (data != 0 && size >= kPictureDataAt + data)
      return std::nullopt;
  }
  return std::format("gives item '{}' the picture '{}', which is neither a DDS "
                     "file nor a texture of the item_rec form, a big endian "
                     "data size at byte 0 and that much data from byte 2048",
                     key, picture);
}

bool GameTables::ItemIsStock(u32 id) {
  return id != 0 && id <= DatabaseFile::Base(ServedKey(kItemTableFile)).size();
}

std::optional<std::string>
GameTables::AddItem(std::string_view owner, const ItemDefinition &definition) {
  std::optional<std::string> refused = DefineItem(owner, definition, true);
  if (!refused)
    ++definitions_;
  return refused;
}

std::optional<std::string>
GameTables::CheckItem(const ItemDefinition &definition) {
  return DefineItem({}, definition, false);
}

std::optional<std::string>
GameTables::DefineItem(std::string_view owner,
                       const ItemDefinition &definition, bool commit) {
  if (!definition.row.key.empty())
    return DefineNewItem(owner, definition, commit);
  const ItemDefinition &d = definition;
  const u32 id = d.id;
  const DatabaseFile table = DatabaseFile::Base(ServedKey(kItemTableFile));
  if (table.empty())
    return std::string("cannot read the item table file");
  if (id == 0 || id > table.size())
    return std::format("has no stock item {}", id);
  if (d.given.empty())
    return std::string("needs a field to change beside id");
  if (d.given.contains("name") && d.name.empty())
    return std::format("cannot give item {} an empty name", id);
  const auto breaks = [](const std::string &text) {
    return text.find_first_of(kTextBreakers) != std::string::npos;
  };
  const std::string_view broken = breaks(d.name)     ? "name"
                                  : breaks(d.record) ? "record"
                                  : breaks(d.desc)   ? "description"
                                                     : "";
  if (!broken.empty())
    return std::format("cannot write a tab, a double quote or a line break "
                       "in {}",
                       broken);
  if (d.given.contains("category") &&
      !DatabaseFile::Base(ServedKey(kItemConvFile))
           .RowWithId(kItemConvIdCell, id))
    return std::string("cannot set the category of an item the menus do not "
                       "list");

  std::string effects;
  if (d.given.contains("effects")) {
    const std::vector<std::string> cells =
        DatabaseFile::Cells(table[id - 1], table.Separator());
    const auto column = [&cells](ItemColumn at) {
      const u32 i = static_cast<u32>(at);
      return i < cells.size() ? Number(cells[i]) : std::optional<u32>();
    };
    if (column(ItemColumn::kFileType) == kItemFileTypeSpellbook &&
        column(ItemColumn::kSubtype) == kItemSubtypeSpellbook)
      return std::string("cannot change the spell of a spellbook");
    if (!d.effects.empty() && ServedEffects().empty())
      return std::string("cannot read the effect table file");
    if (const std::optional<u32> unknown =
            UnknownEffect(d.effects, {}, true, effects))
      return std::format("names effect {}, which is not a row of an effect "
                         "table or one a mod defined",
                         *unknown);
    if (column(ItemColumn::kFileType) == kItemFileTypeEquipment)
      for (const u32 effect : d.effects)
        if (IsLuaEffect(effect))
          return std::format("cannot give effect {} to equipment item {}. An "
                             "effect written in Lua runs only from a skill "
                             "or a used item",
                             effect, id);
  }
  if (!commit)
    return std::nullopt;

  UpdatedItem updated;
  updated.id = id;
  updated.fields.assign(d.given.begin(), d.given.end());
  updated.definition = d;
  updated.effects = effects;
  if (const UpdatedItem *stored =
          StoreUpdate(updatedItems_, owner, std::move(updated)))
    LogUpdate(updatedItems_, owner, *stored, "item",
              mem::global_load(addr::kItemTable) ? "the item table" : "");
  return std::nullopt;
}

std::optional<std::string>
GameTables::DefineNewItem(std::string_view owner,
                          const ItemDefinition &definition, bool commit) {
  const ItemDefinition &d = definition;
  const std::string key = d.row.Text();
  const DatabaseFile table = DatabaseFile::Base(ServedKey(kItemTableFile));
  if (table.empty())
    return std::string("cannot read the item table file");
  if (d.name.empty())
    return std::format("cannot give item '{}' an empty name", key);
  const auto breaks = [](const std::string &text) {
    return text.find_first_of(kTextBreakers) != std::string::npos;
  };
  const std::string_view broken = breaks(d.name)     ? "name"
                                  : breaks(d.record) ? "record"
                                  : breaks(d.desc)   ? "description"
                                                     : "";
  if (!broken.empty())
    return std::format("cannot write a tab, a double quote or a line break "
                       "in {}",
                       broken);
  if (d.engineType > kItemEngineTypeMax)
    return std::format("gives item '{}' engine type {}, and an item takes "
                       "engine type 0 to {}",
                       key, d.engineType, kItemEngineTypeMax);
  const std::span<const u32> subtypes = ItemSubtypes(d.engineType);
  if (std::find(subtypes.begin(), subtypes.end(), d.subtype) ==
      subtypes.end())
    return std::format("gives item '{}' subtype {}, and engine type {} takes "
                       "subtype {}",
                       key, d.subtype, d.engineType, NumbersText(subtypes));

  const bool spellbook = d.engineType == kItemEngineTypeSpellbook &&
                         d.subtype == kItemSubtypeSpellbook;
  if (spellbook) {
    if (!d.given.contains("spell"))
      return std::format("needs spell for item '{}', which is a spellbook",
                         key);
    if (d.spell == 0 || d.spell > kItemSpellMax)
      return std::format("gives item '{}' spell {}, and a spellbook teaches "
                         "only stock spells 1 to {}",
                         key, d.spell, kItemSpellMax);
    if (d.given.contains("effects"))
      return std::format("cannot give effects to item '{}', a spellbook "
                         "teaches its spell and takes no effects",
                         key);
  } else if (d.given.contains("spell")) {
    return std::format("cannot give spell to item '{}', only a spellbook of "
                       "engine type {} and subtype {} takes it",
                       key, kItemEngineTypeSpellbook, kItemSubtypeSpellbook);
  }

  if (!d.effects.empty() && ServedEffects().empty())
    return std::string("cannot read the effect table file");
  std::string effects;
  if (const std::optional<u32> unknown =
          UnknownEffect(d.effects, {}, true, effects))
    return std::format("names effect {}, which is not a row of an effect "
                       "table or one a mod defined",
                       *unknown);
  if (d.engineType == kItemEngineTypeEquipment)
    for (const u32 effect : d.effects)
      if (IsLuaEffect(effect))
        return std::format("cannot give effect {} to equipment item '{}'. An "
                           "effect written in Lua runs only from a skill or "
                           "a used item",
                           effect, key);
  if (d.given.contains("picture"))
    if (std::optional<std::string> refused = d.PictureRefused(key))
      return refused;
  if (d.given.contains("notebook_number"))
    if (std::optional<std::string> refused = NotebookNumberRefused(d, key))
      return refused;
  if (!commit)
    return std::nullopt;

  std::vector<std::string> cells(kItemColumnCount);
  const auto set = [&cells](ItemColumn column, std::string text) {
    cells[static_cast<u32>(column)] = std::move(text);
  };
  set(ItemColumn::kFileType, std::to_string(kItemFileTypeOf[d.engineType]));
  set(ItemColumn::kSubtype, std::to_string(d.subtype));
  set(ItemColumn::kUsable, std::to_string(d.usable));
  set(ItemColumn::kReach, std::to_string(d.reach));
  set(ItemColumn::kTargetShape, std::to_string(d.targetShape));
  set(ItemColumn::kTargetSide, std::to_string(d.targetSide));
  set(ItemColumn::kFlags, std::to_string(d.flags));
  set(ItemColumn::kEffects, effects);
  set(ItemColumn::kPrice, std::to_string(d.price));
  set(ItemColumn::kSpell, spellbook ? std::to_string(d.spell) : std::string());
  set(ItemColumn::kIcon, std::to_string(d.icon));

  AddedItem added;
  added.row = d.row;
  added.owner = std::string(owner);
  added.table = std::move(cells);
  added.words = {d.name, {}, d.record, d.desc};
  added.category =
      d.given.contains("category")
          ? d.category
          : static_cast<u32>(DerivedCategory(d.engineType, d.subtype));
  if (d.given.contains("picture"))
    added.picture = d.pictureFile;
  if (d.given.contains("notebook_number"))
    added.notebookNumber = d.notebookNumber;

  ItemIdsFixed();
  const std::vector<AddedItem> before = addedItems_;
  const u32 firstBefore = itemFirst_;
  if (!itemIdsFixed_)
    itemFirst_ = static_cast<u32>(table.size()) + 1;
  const auto existing =
      std::find_if(addedItems_.begin(), addedItems_.end(),
                   [&d](const AddedItem &item) { return item.row == d.row; });
  if (existing != addedItems_.end() && *existing == added &&
      itemFirst_ == firstBefore)
    return std::nullopt;
  if (existing != addedItems_.end()) {
    *existing = std::move(added);
  } else {
    addedItems_.push_back(std::move(added));
    if (!itemIdsFixed_)
      std::sort(addedItems_.begin(), addedItems_.end(),
                [](const AddedItem &a, const AddedItem &b) {
                  return a.row < b.row;
                });
  }
  if (std::optional<std::string> refused = MountItems()) {
    addedItems_ = before;
    itemFirst_ = firstBefore;
    MountItems();
    return refused;
  }
  if (!shopEdits_.empty() || !addedShops_.empty())
    MountShops();
  if (!addedEnemies_.empty())
    MountEnemies();
  if (mem::global_load(addr::kItemTable))
    REXBD_WARN("lua [{}] item '{}' was defined after the item table was "
               "built, it takes effect at the next load from the title",
               owner, key);
  return std::nullopt;
}

bool GameTables::ItemIdsFixed() {
  if (!itemIdsFixed_ && itemFirst_ && mem::global_load(addr::kItemTable) &&
      mem::global_load(addr::kItemTableFill) >= itemFirst_)
    itemIdsFixed_ = true;
  return itemIdsFixed_;
}

std::optional<std::string>
GameTables::NotebookNumberRefused(const ItemDefinition &d,
                                  std::string_view key) {
  const u32 number = d.notebookNumber;
  if (number >= kItemConvCodeFirst && number < kItemConvModDisplayFirst)
    return std::format("gives item '{}' notebook number {}, and the item list "
                       "gives {} to {} to stock items",
                       key, number, kItemConvCodeFirst,
                       kItemConvModDisplayFirst - 1);
  const vfs::Key conv = ServedKey(kItemConvFile);
  const DatabaseFile rows = DatabaseFile::Base(conv);
  const char separator = rows.Separator();
  for (const std::string &row : rows) {
    if (row.starts_with('#'))
      continue;
    const std::vector<std::string> cells = DatabaseFile::Cells(row, separator);
    if (cells.size() > kItemConvNumberCell &&
        Number(cells[kItemConvNumberCell]) == number)
      return std::format("gives item '{}' notebook number {}, and item {} of "
                         "{} holds it",
                         key, number, cells[kItemConvIdCell], conv.str());
  }
  for (const AddedItem &item : addedItems_)
    if (item.defined && item.row != d.row && item.notebookNumber == number)
      return std::format("gives item '{}' notebook number {}, and item '{}' "
                         "holds it",
                         key, number, item.row.Text());
  return std::nullopt;
}

void GameTables::MountPictures() {
  vfs::FileSystem &files = vfs::VFS::Get().Files();
  auto mount = std::make_shared<vfs::LooseMount>();
  for (size_t i = 0; i < addedItems_.size(); ++i) {
    if (!addedItems_[i].defined || addedItems_[i].picture.empty())
      continue;
    const u32 id = itemFirst_ + static_cast<u32>(i);
    mount->Set(vfs::Key::FromRelative(
                   std::vformat(kItemPictureFile, std::make_format_args(id))),
               addedItems_[i].picture);
  }
  if (mount->KeyCount() == 0) {
    files.Remove(kItemPictureMount);
    return;
  }
  files.Add(std::string(kItemPictureMount), vfs::kPriorityGenerated,
            std::move(mount));
}

std::optional<std::string> GameTables::MountItems() {
  MountPictures();
  vfs::FileSystem &files = vfs::VFS::Get().Files();
  if (addedItems_.empty()) {
    files.Remove(kItemPatch);
    return std::nullopt;
  }

  vfs::DbBlocks blocks;
  const auto add = [this, &blocks](const vfs::Key &key,
                                   std::vector<std::string> AddedItem::*cells) {
    const char separator = DatabaseFile::Base(key).Separator();
    std::string text;
    for (const AddedItem &item : addedItems_)
      text += DatabaseFile::WordRow(item.*cells, separator) +
              std::string(kLineBreak);
    blocks[key].push_back(std::move(text));
  };
  for (const vfs::Key &key : KeyVariants(kItemTableFile))
    add(key, &AddedItem::table);
  for (const std::string_view language : kWordLanguages) {
    for (const vfs::Key &key : KeyVariants(
             std::format("database\\{}_{}.u16", kItemWordStem, language)))
      add(key, &AddedItem::words);
    add(vfs::Key::FromRelative(std::format("script\\message\\{}_{}.u16",
                                           kItemWordStem, language)),
        &AddedItem::words);
  }
  files.AddPatch(std::string(kItemPatch), vfs::kPriorityMod, {}, {},
                 std::move(blocks));

  const vfs::Key tableKey = ServedKey(kItemTableFile);
  const vfs::Key wordKey = ServedKey(kItemWordFile);
  const size_t tableRows = DatabaseFile::Served(tableKey).LoadedRowCount();
  const size_t wordRows = DatabaseFile::Served(wordKey).LoadedRowCount();
  if (wordRows == 0) {
    REXBD_WARN("game_tables cannot read {} to check its rows against {}",
               wordKey.str(), tableKey.str());
    return std::nullopt;
  }
  if (tableRows != wordRows)
    return std::format("leaves {} rows in {} and {} rows in {}, and the two "
                       "files must hold the same number of rows",
                       tableRows, tableKey.str(), wordRows, wordKey.str());
  return std::nullopt;
}

const ModRowKey *GameTables::ItemRow(u32 id) const {
  if (!itemFirst_ || id < itemFirst_ || id - itemFirst_ >= addedItems_.size())
    return nullptr;
  return &addedItems_[id - itemFirst_].row;
}

std::optional<u32> GameTables::FindItemId(const ModRowKey &row) const {
  for (size_t i = 0; i < addedItems_.size(); ++i)
    if (addedItems_[i].row == row)
      return itemFirst_ + static_cast<u32>(i);
  return std::nullopt;
}

std::optional<u32> GameTables::DefinedItemId(const ModRowKey &row) const {
  for (size_t i = 0; i < addedItems_.size(); ++i)
    if (addedItems_[i].defined && addedItems_[i].row == row)
      return itemFirst_ + static_cast<u32>(i);
  return std::nullopt;
}

std::vector<ItemListEntry> GameTables::ItemListEntries() const {
  std::set<u32> given;
  for (const AddedItem &item : addedItems_)
    if (item.defined && item.notebookNumber)
      given.insert(item.notebookNumber);
  std::vector<ItemListEntry> entries;
  u32 next = kItemConvModDisplayFirst;
  for (size_t i = 0; i < addedItems_.size(); ++i) {
    const AddedItem &item = addedItems_[i];
    if (!item.defined)
      continue;
    u32 number = item.notebookNumber;
    if (!number) {
      while (given.contains(next))
        ++next;
      number = next++;
    }
    entries.push_back(
        {itemFirst_ + static_cast<u32>(i), number, item.category});
  }
  return entries;
}

} // namespace bd::engine
