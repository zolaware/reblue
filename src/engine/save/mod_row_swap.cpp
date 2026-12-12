/**
 * @file    engine/save/mod_row_swap.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 * @license   BSD 3-Clause License
 */
#include "engine/save/mod_row_swap.h"

#include <algorithm>
#include <cstddef>
#include <format>
#include <limits>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

#include "core/guest_global.h"
#include "core/logging.h"
#include "core/memory_helpers.h"
#include "engine/chara/field_player_entity.h"
#include "engine/game.h"
#include "engine/db/game_tables.h"
#include "engine/item_save_data.h"
#include "engine/lua/lua_mod.h"
#include "engine/lua/lua_mods.h"
#include "engine/play_record.h"
#include "engine/chara/player.h"
#include "engine/save/save_types.h"
#include "engine/script/script_man_task.h"

namespace bd::engine {

namespace {

constexpr std::string_view kAbilityEntry = "ability";
constexpr std::string_view kSkillEntry = "skill";
constexpr std::string_view kItemEntry = "item";
constexpr std::string_view kEquipmentEntry = "equipment";
constexpr std::string_view kObtainedEntry = "obtained";
constexpr std::string_view kEnemyEntry = "enemy";

// bdInventoryAddItem holds 99 of an item at most.
constexpr u32 kItemCountMax = 99;

static_assert(kSaveItemSlotCount == ItemSaveData::kSlotCount);

using Grants = std::map<u32, std::vector<Player::SkillGrant>>;
using RowsByMod = std::map<std::string, toml::array, std::less<>>;

ContentTask *Content() {
  const u32 task = mem::global_load(addr::kContentTask);
  return task ? mem::try_at<ContentTask>(task) : nullptr;
}

std::string_view MemberName(u32 member) {
  const u32 slotId = (member + 1) * kSlotIdStep;
  for (const EnumEntry &entry : kCharaEntries)
    if (entry.value == slotId)
      return entry.name;
  return {};
}

std::optional<u32> MemberIndex(std::string_view name) {
  for (const EnumEntry &entry : kCharaEntries)
    if (entry.name == name)
      return entry.value / kSlotIdStep - 1;
  return std::nullopt;
}

std::string_view ClassName(u32 classId) {
  for (const EnumEntry &entry : kClassEntries)
    if (entry.value == classId)
      return entry.name;
  return {};
}

std::optional<u32> ClassIndex(std::string_view name) {
  for (const EnumEntry &entry : kClassEntries)
    if (entry.name == name)
      return entry.value;
  return std::nullopt;
}

const ModRowKey *AddedRowOf(const CharaSkillSlot_t &pair) {
  const u32 classId = static_cast<u32>(pair.classIndex);
  if (classId >= kSkillSlotEmptyClass)
    return nullptr;
  return Player::AddedAbilityAt(classId, static_cast<u32>(pair.rank));
}

void Empty(CharaSkillSlot_t &pair) {
  pair.classIndex = kSkillSlotEmptyClass;
  pair.rank = 0;
}

template <typename Visit> void ForEachRecord(SaveBlock_t &block, Visit visit) {
  for (u32 m = 0; m < kSaveMemberCount; ++m)
    for (u32 c = 0; c < kCharaClassCount; ++c)
      visit(m, c, block.members[m].classes[c]);
}

toml::table AbilityEntry(const ModRowKey &row, u32 member, u32 list,
                         u32 slot) {
  toml::table entry;
  entry.insert("table", std::string(kAbilityEntry));
  entry.insert("key", row.Text());
  entry.insert("member", std::string(MemberName(member)));
  entry.insert("list", std::string(ClassName(list)));
  entry.insert("slot", static_cast<i64>(slot));
  return entry;
}

toml::table SkillEntry(u32 skill, std::string_view member) {
  toml::table entry;
  entry.insert("table", std::string(kSkillEntry));
  if (const ModRowKey *key =
          GameTables::Get().SessionRow(ModTable::kSkill, skill))
    entry.insert("key", key->Text());
  else
    entry.insert("id", static_cast<i64>(skill));
  entry.insert("member", std::string(member));
  return entry;
}

bool PlaceAbility(const toml::table &entry, const ModRowKey &row,
                  const FieldPlayerEntity &party) {
  const std::optional<std::pair<u32, u32>> place =
      Player::AddedAbilityPlace(row);
  const std::optional<std::string> memberName =
      entry["member"].value<std::string>();
  const std::optional<std::string> listName = entry["list"].value<std::string>();
  const std::optional<i64> slot = entry["slot"].value<i64>();
  const std::optional<u32> member =
      memberName ? MemberIndex(*memberName) : std::nullopt;
  const std::optional<u32> list =
      listName ? ClassIndex(*listName) : std::nullopt;
  if (!place || !member || !list || !slot)
    return false;
  const Player player = party.PartyMember((*member + 1) * kSlotIdStep);
  if (!player)
    return false;
  const CharaClass record = static_cast<CharaClass>(*list);
  if (*slot < 0 || *slot >= static_cast<i64>(kCharaSkillSlotCount) ||
      *slot >= static_cast<i64>(player.ClassSlotCount(record)))
    return true;
  const u32 index = static_cast<u32>(*slot);
  const Player::SkillSlot held = player.ClassSlot(record, index);
  const bool empty = held.classIndex == kSkillSlotEmptyClass;
  const bool same =
      held.classIndex == place->first && held.rank == place->second;
  if (empty || same) {
    Player writable = player;
    writable.SetClassSlot(record, index, {place->first, place->second});
    writable.Recalc();
  }
  return true;
}

bool PlaceSkill(const toml::table &entry, const ModRowKey &row,
                const LuaModInfo &info, const FieldPlayerEntity &party) {
  const std::optional<std::string> memberName =
      entry["member"].value<std::string>();
  const std::optional<u32> member =
      memberName ? MemberIndex(*memberName) : std::nullopt;
  const std::optional<u32> number =
      GameTables::Get().FindSessionNumber(ModTable::kSkill, row);
  if (!member || !number)
    return false;
  Player player = party.PartyMember((*member + 1) * kSlotIdStep);
  return player && player.AddSkill(*number, info.folder) ==
                       SkillGrantResult::kGranted;
}

bool IsItemKind(const std::optional<std::string> &kind) {
  return kind == kItemEntry || kind == kEquipmentEntry ||
         kind == kObtainedEntry;
}

be_u32 &ObtainedWord(SaveBlock_t &block, u32 id) {
  return block.obtainedItems[(id - 1) / 32];
}

u32 ObtainedBit(u32 id) { return 1u << ((id - 1) % 32); }

toml::table ItemEntry(std::string_view kind, const ModRowKey &row) {
  toml::table entry;
  entry.insert("table", std::string(kind));
  entry.insert("key", row.Text());
  return entry;
}

u32 TakeItems(SaveBlock_t &block, RowsByMod *rows) {
  const GameTables &tables = GameTables::Get();
  u32 unnamed = 0;
  const auto put = [&](const ModRowKey &row, toml::table entry) {
    if (!rows)
      return;
    if (row.modId.empty())
      ++unnamed;
    else
      (*rows)[row.modId].push_back(std::move(entry));
  };
  for (SaveItemSlot_t &slot : block.items) {
    const ModRowKey *row = tables.ItemRow(static_cast<u32>(slot.id));
    if (!row)
      continue;
    toml::table entry = ItemEntry(kItemEntry, *row);
    entry.insert("count", static_cast<i64>(static_cast<u32>(slot.count)));
    put(*row, std::move(entry));
    slot.id = 0;
    slot.count = 0;
  }
  for (u32 m = 0; m < kSaveMemberCount; ++m)
    for (u32 s = 0; s < kCharaEquipCount; ++s) {
      be_u32 &word = block.members[m].equipment[s];
      const ModRowKey *row = tables.ItemRow(static_cast<u32>(word));
      if (!row)
        continue;
      toml::table entry = ItemEntry(kEquipmentEntry, *row);
      entry.insert("member", std::string(MemberName(m)));
      entry.insert("slot", static_cast<i64>(s));
      put(*row, std::move(entry));
      word = 0;
    }
  for (u32 id = 1; id <= kItemObtainedMax; ++id) {
    const ModRowKey *row = tables.ItemRow(id);
    be_u32 &word = ObtainedWord(block, id);
    if (!row || !(static_cast<u32>(word) & ObtainedBit(id)))
      continue;
    put(*row, ItemEntry(kObtainedEntry, *row));
    word = static_cast<u32>(word) & ~ObtainedBit(id);
  }
  return unnamed;
}

bool AddToBlock(SaveBlock_t &block, u32 id, u32 count) {
  SaveItemSlot_t *open = nullptr;
  for (SaveItemSlot_t &slot : block.items) {
    if (static_cast<u32>(slot.id) == id) {
      slot.count =
          std::min(static_cast<u32>(slot.count) + count, kItemCountMax);
      return true;
    }
    if (!open && static_cast<u32>(slot.id) == 0)
      open = &slot;
  }
  if (!open)
    return false;
  open->id = id;
  open->count = std::min(count, kItemCountMax);
  return true;
}

bool AddToInventory(u32 id, u32 count) {
  ItemSaveData items = Game::Get().ItemSaveData();
  if (!items)
    return false;
  std::optional<size_t> open;
  for (size_t slot = 0; slot < items.SlotCount(); ++slot) {
    const ItemSaveData::Item held = items.At(slot);
    if (held.id == id)
      return items.SetAt(slot, id, held.count + count);
    if (!open && held.id == 0)
      open = slot;
  }
  return open && items.SetAt(*open, id, count);
}

std::optional<u32> EntryCount(const toml::table &entry) {
  const std::optional<i64> count = entry["count"].value<i64>();
  if (!count || *count < 0)
    return std::nullopt;
  return static_cast<u32>(std::min<i64>(*count, kItemCountMax));
}

bool PlaceItem(const toml::table &entry, std::string_view kind,
               const ModRowKey &row) {
  const std::optional<u32> id = GameTables::Get().DefinedItemId(row);
  if (!id)
    return false;
  if (kind == kObtainedEntry) {
    PlayRecord record = Game::Get().PlayRecord();
    if (!record)
      return false;
    record.MarkItem(*id);
    return true;
  }
  if (kind == kEquipmentEntry)
    return AddToInventory(*id, 1);
  const std::optional<u32> count = EntryCount(entry);
  return !count || *count == 0 || AddToInventory(*id, *count);
}

// Moves the defeat counts of the zako variants out of the block, by mod and
// key, and leaves 0 in their words.
u32 TakeEnemies(SaveBlock_t &block, RowsByMod *rows) {
  const GameTables &tables = GameTables::Get();
  u32 unnamed = 0;
  for (u32 id = kEnemyAddedFirst; id <= kEnemyAddedLast; ++id) {
    const ModRowKey *row = tables.EnemyRow(id);
    be_u32 &word = block.zakoDefeats[id - 1];
    if (!row)
      continue;
    const u32 count = static_cast<u32>(word);
    word = 0;
    if (count == 0 || !rows)
      continue;
    if (row->modId.empty()) {
      ++unnamed;
      continue;
    }
    toml::table entry = ItemEntry(kEnemyEntry, *row);
    entry.insert("count", static_cast<i64>(count));
    (*rows)[row->modId].push_back(std::move(entry));
  }
  return unnamed;
}

std::optional<u32> DefeatCount(const toml::table &entry) {
  const std::optional<i64> count = entry["count"].value<i64>();
  if (!count || *count < 0 || *count > std::numeric_limits<u32>::max())
    return std::nullopt;
  return static_cast<u32>(*count);
}

bool PlaceEnemy(const toml::table &entry, const ModRowKey &row) {
  const std::optional<u32> id = GameTables::Get().DefinedEnemyId(row);
  const std::optional<u32> count = DefeatCount(entry);
  PlayRecord record = Game::Get().PlayRecord();
  if (!id || !count || !record)
    return false;
  record.SetZakoDefeats(*id, *count);
  return true;
}

enum class Outcome : u8 { kDone, kHold };

Outcome InjectEnemy(const toml::table &row, SaveBlock_t &block) {
  const std::optional<std::string> keyText = row["key"].value<std::string>();
  const std::optional<ModRowKey> key =
      keyText ? ModRowKey::Parse(*keyText) : std::nullopt;
  const std::optional<u32> id =
      key ? GameTables::Get().DefinedEnemyId(*key) : std::nullopt;
  const std::optional<u32> count = DefeatCount(row);
  if (!id || !count)
    return Outcome::kHold;
  block.zakoDefeats[*id - 1] = *count;
  return Outcome::kDone;
}

Outcome InjectAbility(const toml::table &row, SaveBlock_t &block) {
  const std::optional<std::string> keyText = row["key"].value<std::string>();
  const std::optional<std::string> memberName =
      row["member"].value<std::string>();
  const std::optional<std::string> listName = row["list"].value<std::string>();
  const std::optional<i64> slot = row["slot"].value<i64>();
  if (!keyText || !memberName || !listName || !slot)
    return Outcome::kHold;
  const std::optional<ModRowKey> key = ModRowKey::Parse(*keyText);
  const std::optional<u32> member = MemberIndex(*memberName);
  const std::optional<u32> list = ClassIndex(*listName);
  if (!key || !member || !list || *member >= kSaveMemberCount)
    return Outcome::kHold;
  const std::optional<std::pair<u32, u32>> place =
      Player::AddedAbilityPlace(*key);
  if (!place)
    return Outcome::kHold;
  ClassRecordSave_t &record = block.members[*member].classes[*list];
  if (*slot < 0 || *slot >= static_cast<i64>(kCharaSkillSlotCount) ||
      *slot >= static_cast<i64>(static_cast<u32>(record.slotCount)))
    return Outcome::kDone;
  CharaSkillSlot_t &pair = record.slots[*slot];
  const u32 classId = static_cast<u32>(pair.classIndex);
  const bool empty = classId == kSkillSlotEmptyClass;
  const bool same = classId == place->first &&
                    static_cast<u32>(pair.rank) == place->second;
  if (empty || same) {
    pair.classIndex = place->first;
    pair.rank = place->second;
  }
  return Outcome::kDone;
}

Outcome InjectSkill(const toml::table &row, const LuaModInfo &info,
                    Grants &grants) {
  const std::optional<std::string> memberName =
      row["member"].value<std::string>();
  const std::optional<u32> member =
      memberName ? MemberIndex(*memberName) : std::nullopt;
  if (!member)
    return Outcome::kHold;
  GameTables &tables = GameTables::Get();
  std::optional<u32> number;
  if (const std::optional<std::string> keyText =
          row["key"].value<std::string>()) {
    if (const std::optional<ModRowKey> key = ModRowKey::Parse(*keyText))
      number = tables.FindSessionNumber(ModTable::kSkill, *key);
  } else if (const std::optional<i64> id = row["id"].value<i64>()) {
    if (*id > 0)
      number = static_cast<u32>(*id);
  }
  if (!number || !tables.SkillDefined(*number))
    return Outcome::kHold;
  grants[(*member + 1) * kSlotIdStep].push_back({*number, info.folder});
  return Outcome::kDone;
}

Outcome InjectItem(const toml::table &row, std::string_view kind,
                   SaveBlock_t &block) {
  const std::optional<std::string> keyText = row["key"].value<std::string>();
  const std::optional<ModRowKey> key =
      keyText ? ModRowKey::Parse(*keyText) : std::nullopt;
  const std::optional<u32> id =
      key ? GameTables::Get().DefinedItemId(*key) : std::nullopt;
  if (!id)
    return Outcome::kHold;
  if (kind == kObtainedEntry) {
    if (*id <= kItemObtainedMax)
      ObtainedWord(block, *id) =
          static_cast<u32>(ObtainedWord(block, *id)) | ObtainedBit(*id);
    return Outcome::kDone;
  }
  if (kind == kItemEntry) {
    const std::optional<u32> count = EntryCount(row);
    if (!count || *count == 0)
      return Outcome::kDone;
    return AddToBlock(block, *id, *count) ? Outcome::kDone : Outcome::kHold;
  }
  const std::optional<std::string> memberName =
      row["member"].value<std::string>();
  const std::optional<u32> member =
      memberName ? MemberIndex(*memberName) : std::nullopt;
  const std::optional<i64> slot = row["slot"].value<i64>();
  if (!member || *member >= kSaveMemberCount || !slot)
    return Outcome::kHold;
  if (*slot >= 0 && *slot < static_cast<i64>(kCharaEquipCount)) {
    be_u32 &word = block.members[*member].equipment[*slot];
    if (static_cast<u32>(word) == 0) {
      word = *id;
      return Outcome::kDone;
    }
  }
  return AddToBlock(block, *id, 1) ? Outcome::kDone : Outcome::kHold;
}

} // namespace

ModRowSwap &ModRowSwap::Get() {
  static ModRowSwap instance;
  return instance;
}

bool ModRowSwap::Lists(const MirrorCollection &table) {
  return &table == &GameTables::SkillTable() ||
         &table == &GameTables::EffectTable() ||
         &table == &Player::AbilityTable() ||
         &table == &GameTables::ItemTable() ||
         &table == &ScriptManTask::EnemyZako() ||
         &table == &ScriptManTask::EnemyBoss();
}

void ModRowSwap::Extract() {
  ContentTask *content = Content();
  if (!content)
    return;
  LuaMods &mods = LuaMods::Get();
  RowsByMod rows;
  u32 unnamed = 0;
  ForEachRecord(content->writeBlock, [&](u32 m, u32 c, ClassRecordSave_t &record) {
    const u32 count =
        std::min<u32>(static_cast<u32>(record.slotCount), kCharaSkillSlotCount);
    for (u32 s = 0; s < kCharaSkillSlotCount; ++s) {
      CharaSkillSlot_t &pair = record.slots[s];
      const ModRowKey *row = AddedRowOf(pair);
      if (!row)
        continue;
      if (s < count) {
        if (row->modId.empty())
          ++unnamed;
        else
          rows[row->modId].push_back(AbilityEntry(*row, m, c, s));
      }
      Empty(pair);
    }
  });
  if (unnamed)
    REXBD_DEBUG("savestore {} equipped rows of the scratch state are not saved",
                unnamed);
  if (const u32 items = TakeItems(content->writeBlock, &rows))
    REXBD_DEBUG("savestore {} items of the scratch state are not saved",
                items);
  if (const u32 enemies = TakeEnemies(content->writeBlock, &rows))
    REXBD_DEBUG("savestore {} enemy defeat counts of the scratch state are "
                "not saved",
                enemies);

  const Grants grants = Player::SkillGrants();
  for (const auto &[slotId, list] : grants) {
    const std::string_view member = MemberName(slotId / kSlotIdStep - 1);
    if (member.empty())
      continue;
    for (const Player::SkillGrant &grant : list) {
      const LuaModInfo *info = mods.InfoByFolder(grant.owner);
      if (!info || info->id.empty())
        continue;
      rows[info->id].push_back(SkillEntry(grant.skill, member));
    }
  }

  for (const auto &[id, held] : held_) {
    toml::array &target = rows[id];
    held.for_each([&target](const auto &element) { target.push_back(element); });
  }

  for (const LuaModInfo *info : mods.LoadedInfos()) {
    toml::array array;
    if (const auto found = rows.find(info->id); found != rows.end())
      array = std::move(found->second);
    SaveStore::Get().SetCapturedRows(info->id, std::move(array));
  }

  ForEachRecord(content->writeBlock, [](u32 m, u32 c, ClassRecordSave_t &record) {
    for (u32 s = 0; s < kCharaSkillSlotCount; ++s)
      if (const CharaSkillSlot_t &pair = record.slots[s]; AddedRowOf(pair))
        REXBD_ERROR("savestore a mod row is in the save block after the "
                    "capture: {} {} slot {} names class {} rank {}",
                    MemberName(m), ClassName(c), s,
                    static_cast<u32>(pair.classIndex),
                    static_cast<u32>(pair.rank));
  });
}

void ModRowSwap::Inject(const SaveSession &session) {
  held_.clear();
  restored_ = 0;
  ContentTask *content = Content();
  if (session.start == SaveStart::kNewGame || !content) {
    Player::SetSkillGrants({});
    return;
  }
  const bool retry = i32(content->blockSelector) != 0;
  SaveBlock_t &block = retry ? content->writeBlock : content->readBlock;
  restored_ = mem::global_load(addr::kContentTask) +
              static_cast<u32>(retry ? offsetof(ContentTask, writeBlock)
                                     : offsetof(ContentTask, readBlock));

  LuaMods &mods = LuaMods::Get();
  Grants grants;
  for (const auto &[id, section] : session.sections) {
    if (section.rows.empty())
      continue;
    const LuaModInfo *info = mods.InfoById(id);
    if (!info) {
      REXBD_INFO("savestore keeps {} rows of mod '{}', which is not loaded",
                 section.rows.size(), id);
      continue;
    }
    toml::array held;
    std::string undefined;
    for (const toml::node &node : section.rows) {
      const toml::table *row = node.as_table();
      if (!row)
        continue;
      const std::optional<std::string> kind = (*row)["table"].value<std::string>();
      Outcome outcome = Outcome::kHold;
      if (kind == kAbilityEntry)
        outcome = InjectAbility(*row, block);
      else if (kind == kSkillEntry)
        outcome = InjectSkill(*row, *info, grants);
      else if (IsItemKind(kind))
        outcome = InjectItem(*row, *kind, block);
      else if (kind == kEnemyEntry)
        outcome = InjectEnemy(*row, block);
      if (outcome == Outcome::kDone)
        continue;
      held.push_back(*row);
      if (const std::optional<std::string> key = (*row)["key"].value<std::string>())
        undefined += std::format("{}{}", undefined.empty() ? "" : ", ", *key);
    }
    if (held.empty())
      continue;
    REXBD_WARN("savestore keeps {} rows of mod '{}' whose keys it does not "
               "define: {}",
               held.size(), id, undefined);
    held_[id] = std::move(held);
  }
  Player::SetSkillGrants(std::move(grants));
}

void ModRowSwap::Place(const ModRowKey &row) {
  LuaMods &mods = LuaMods::Get();
  if (!mods.Session())
    return;
  const auto found = held_.find(row.modId);
  const LuaModInfo *info = mods.InfoById(row.modId);
  if (found == held_.end() || !info)
    return;
  const FieldPlayerEntity party = Game::Get().FieldPlayerEntity();
  if (!party)
    return;
  toml::array &list = found->second;
  const std::string text = row.Text();
  for (size_t i = 0; i < list.size();) {
    const toml::table *entry = list[i].as_table();
    const std::optional<std::string> key =
        entry ? (*entry)["key"].value<std::string>() : std::nullopt;
    const std::optional<std::string> kind =
        entry ? (*entry)["table"].value<std::string>() : std::nullopt;
    bool placed = false;
    if (key == text && kind == kAbilityEntry)
      placed = PlaceAbility(*entry, row, party);
    else if (key == text && kind == kSkillEntry)
      placed = PlaceSkill(*entry, row, *info, party);
    else if (key == text && IsItemKind(kind))
      placed = PlaceItem(*entry, *kind, row);
    else if (key == text && kind == kEnemyEntry)
      placed = PlaceEnemy(*entry, row);
    if (placed)
      list.erase(list.cbegin() + static_cast<std::ptrdiff_t>(i));
    else
      ++i;
  }
  if (list.empty())
    held_.erase(found);
}

void ModRowSwap::Hold(std::string_view folder) {
  LuaMods &mods = LuaMods::Get();
  if (!mods.Session())
    return;
  const LuaModInfo *info = mods.InfoByFolder(folder);
  if (!info || info->id.empty())
    return;
  const Grants grants = Player::SkillGrants();
  for (const auto &[slotId, list] : grants) {
    const std::string_view member = MemberName(slotId / kSlotIdStep - 1);
    if (member.empty())
      continue;
    for (const Player::SkillGrant &grant : list)
      if (grant.owner == folder)
        held_[info->id].push_back(SkillEntry(grant.skill, member));
  }
}

void ModRowSwap::Clean() {
  SaveBlock_t *block = restored_ ? mem::try_at<SaveBlock_t>(restored_) : nullptr;
  restored_ = 0;
  if (!block)
    return;
  ForEachRecord(*block, [](u32, u32, ClassRecordSave_t &record) {
    for (CharaSkillSlot_t &pair : record.slots)
      if (AddedRowOf(pair))
        Empty(pair);
  });
  TakeItems(*block, nullptr);
  TakeEnemies(*block, nullptr);
}

} // namespace bd::engine
