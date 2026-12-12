/**
 * @file    engine/db/game_tables.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 * @license   BSD 3-Clause License
 */
#include "engine/db/game_tables.h"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <format>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>

#include <rex/kernel/title_runtime.h>
#include <rex/kernel/types/memory.h>

#include "core/cvar_table.h"
#include "core/guest_global.h"
#include "core/logging.h"
#include "core/memory_helpers.h"
#include "engine/db/database_file.h"
#include "engine/events.h"
#include "engine/menus/camp_main_task.h"
#include "vfs/vfs.h"

namespace bd::engine {

namespace {

// The pointer comes out of a table we do not own, so a bad entry must yield an
// empty name rather than a walk off the end of engine memory.
constexpr u32 kMaxNameChars = 128;

template <typename Record, u32 RootAddress, u32 CountAddress>
u32 FindRecord(rex::kernel::GuestGlobal<be_u32, RootAddress> rootGlobal,
               rex::kernel::GuestGlobal<be_u32, CountAddress> countGlobal, u32 id) {
  const u32 root = mem::global_load(rootGlobal);
  const u32 count = mem::global_load(countGlobal);
  if (!root || !count || count > MirrorCollection::kRowCap)
    return 0;
  for (u32 i = 0; i < count; ++i) {
    const u32 rec = root + i * u32(sizeof(Record));
    const auto *p = mem::try_at<const Record>(rec);
    if (!p)
      return 0;
    if (static_cast<u32>(p->phenome.id) == id)
      return rec;
  }
  return 0;
}

template <u32 FirstAddress, u32 FillAddress>
MirrorRange FilledRows(rex::kernel::GuestGlobal<be_u32, FirstAddress> first,
                       rex::kernel::GuestGlobal<be_u32, FillAddress> fill) {
  return {mem::global_load(first), mem::global_load(fill)};
}

MirrorRange ItemRows() {
  return FilledRows(addr::kItemTable, addr::kItemTableFill);
}

MirrorRange EffectRows() {
  return FilledRows(addr::kEffectPool, addr::kEffectPoolFill);
}

MirrorRange BGMRows() {
  return {addr::kBGMTable.GetAddress(), kBGMTableCount};
}

constexpr std::string_view kEffectNamePrefix = "reblue effect ";

std::string PatchName(std::string_view owner) {
  return std::format("lua:{}:db", owner);
}

std::optional<u32> ItemCategoryOf(const MirrorRecord &row) {
  const std::optional<u32> category =
      CampMainTask::Get().Data().CategoryOf(row.Id());
  if (!category || !kItemCategorySet.Holding(*category))
    return std::nullopt;
  return category;
}

constexpr MirrorCollection kItemTable{
    "item",
    kItemTableType,
    ItemRows,
    "id",
    "name",
    0,
    {.lua = "category", .number = ItemCategoryOf, .set = &kItemCategorySet}};
constexpr MirrorCollection kEffectTable{
    "effect", kEffectTableType, EffectRows, "pool_key", "",
    -static_cast<i32>(kEffectKeyBase)};

constexpr MirrorCollection kBGMTable{"bgm", kBGMType, BGMRows, "", "cue"};

} // namespace

MirrorRange SkillRows() {
  return FilledRows(addr::kSkillTable, addr::kSkillTableFill);
}

std::string GameTables::Name(u32 stringVA) {
  rex::kernel::GuestMemory *memory = REX_GUEST_MEMORY();
  if (!stringVA || !memory)
    return {};
  const auto wide = memory->ReadString16(stringVA, kMaxNameChars);
  if (!wide)
    return {};
  std::string out;
  // Transliterating rather than dropping keeps a garbled read visible instead
  // of silently empty.
  for (const char16_t c : *wide)
    out += (c < 0x80) ? static_cast<char>(c) : '?';
  return out;
}

GameTables &GameTables::Get() {
  static GameTables instance;
  return instance;
}

u32 GameTables::SkillRecord(u32 id) const {
  return FindRecord<SKILL__TABLE>(addr::kSkillTable, addr::kSkillTableCount,
                                   id);
}

GameTables::TableWords GameTables::Words() const {
  return {mem::global_load(addr::kItemTable),
          mem::global_load(addr::kItemTableFill),
          mem::global_load(addr::kItemTableCount),
          mem::global_load(addr::kSkillTable),
          mem::global_load(addr::kSkillTableFill),
          mem::global_load(addr::kSkillTableCount),
          mem::global_load(addr::kEffectPool),
          mem::global_load(addr::kEffectPoolFill)};
}

void GameTables::Reload() {
  servedEffects_.clear();
  servedItemEffects_.clear();
  ItemIdsFixed();
  ResolvePending();
}

void GameTables::Init() {
  Events::Subscribe<PreModUnloaded>([this](const PreModUnloaded &e) {
    RemoveRowsOf(e.owner ? *e.owner : e.folder);
  });
  StartSession();
}

void GameTables::StartSession() {
  u32 shift = 0;
  if (bd::cvars::Get().devmode.Get()) {
    std::random_device device;
    shift = std::uniform_int_distribution<u32>(0, 4095)(device);
  }
  session_[static_cast<size_t>(ModTable::kSkill)].next = kModSkillFirst + shift;
  session_[static_cast<size_t>(ModTable::kEffect)].next =
      kEffectIdFirst + shift;
  if (shift)
    REXBD_DEBUG("game_tables mod rows this run start at skill {} and effect {}",
                kModSkillFirst + shift, kEffectIdFirst + shift);
}

void GameTables::Reset() {
  vfs::FileSystem &files = vfs::VFS::Get().Files();
  for (const auto &[owner, skills] : addedSkills_)
    files.Remove(PatchName(owner));
  for (const auto &[owner, effects] : addedEffects_)
    files.Remove(PatchName(owner));
  for (const std::string_view name :
       {kItemPatch, kItemPictureMount, kShopPatch, kShopFilesMount,
        kUpdatePatch, kEnemyPatch, kEnemyFilesMount, kWrittenScriptPatch})
    files.Remove(name);

  addedSkills_.clear();
  addedEffects_.clear();
  updatedSkills_.clear();
  updatedEffects_.clear();
  updatedItems_.clear();
  addedItems_.clear();
  itemFirst_ = 0;
  itemIdsFixed_ = false;
  updatedEnemies_.clear();
  stockNames_.clear();
  addedEnemies_.clear();
  enemyIdsFixed_ = false;
  liveEnemies_.clear();
  shopEdits_.clear();
  addedShops_.clear();
  shopNumbers_.clear();
  for (SessionNumbers &session : session_)
    session = SessionNumbers{};
  StartSession();
  servedEffects_.clear();
  servedItemEffects_.clear();
  cues_.clear();
  stockLabels_.clear();
  stockLabelsRevision_ = 0;
  for (std::atomic<u32> &script : scriptOf_)
    script.store(0);
  scriptSection_.clear();
}

bool GameTables::IsKeyText(std::string_view text) {
  constexpr size_t kKeyMax = 48;
  return !text.empty() && text.size() <= kKeyMax &&
         std::all_of(text.begin(), text.end(), [](char c) {
           return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                  c == '_';
         });
}

std::string ModRowKey::Text() const { return modId + ":" + key; }

std::optional<ModRowKey> ModRowKey::Parse(std::string_view text) {
  const size_t colon = text.rfind(':');
  if (colon == std::string_view::npos)
    return std::nullopt;
  const std::string_view key = text.substr(colon + 1);
  if (!GameTables::IsKeyText(key))
    return std::nullopt;
  return ModRowKey{std::string(text.substr(0, colon)), std::string(key)};
}

u32 GameTables::SessionNumber(ModTable table, const ModRowKey &row) {
  SessionNumbers &session = session_[static_cast<size_t>(table)];
  if (const auto kept = session.numbers.find(row);
      kept != session.numbers.end())
    return kept->second;
  const bool skill = table == ModTable::kSkill;
  const u32 first = skill ? kModSkillFirst : kEffectIdFirst;
  const u32 last = skill ? kModSkillLast : kEffectIdMax;
  if (session.next < first || session.next > last)
    session.next = first;
  u32 number = session.next;
  for (u32 tried = 0; tried <= last - first; ++tried) {
    if (!session.rows.contains(number) &&
        (skill || !EffectNumberTaken(number))) {
      session.numbers[row] = number;
      session.rows[number] = row;
      session.next = number == last ? first : number + 1;
      return number;
    }
    number = number == last ? first : number + 1;
  }
  return 0;
}

std::optional<u32> GameTables::FindSessionNumber(ModTable table,
                                                 const ModRowKey &row) const {
  const SessionNumbers &session = session_[static_cast<size_t>(table)];
  if (const auto kept = session.numbers.find(row);
      kept != session.numbers.end())
    return kept->second;
  return std::nullopt;
}

const ModRowKey *GameTables::SessionRow(ModTable table, u32 number) const {
  const SessionNumbers &session = session_[static_cast<size_t>(table)];
  if (const auto found = session.rows.find(number); found != session.rows.end())
    return &found->second;
  return nullptr;
}

void GameTables::RemoveRowsOf(std::string_view owner) {
  const auto skills = addedSkills_.find(owner);
  const auto effects = addedEffects_.find(owner);
  const auto ownedBy = [owner](const AddedItem &item) {
    return item.defined && item.owner == owner;
  };
  const bool items =
      std::any_of(addedItems_.begin(), addedItems_.end(), ownedBy);
  if (items) {
    if (ItemIdsFixed())
      for (AddedItem &item : addedItems_)
        item.defined = item.defined && item.owner != owner;
    else
      std::erase_if(addedItems_, ownedBy);
    if (const std::optional<std::string> refused = MountItems())
      REXBD_ERROR("lua [{}] removing its items {}", owner, *refused);
  }
  const size_t shops =
      std::erase_if(shopEdits_,
                    [owner](const ShopEdit &edit) {
                      return edit.owner == owner;
                    }) +
      std::erase_if(addedShops_, [owner](const AddedShop &shop) {
        return shop.owner == owner;
      });
  if (items || shops)
    MountShops();
  const auto enemyOwnedBy = [owner](const AddedEnemy &enemy) {
    return enemy.defined && enemy.owner == owner;
  };
  if (std::any_of(addedEnemies_.begin(), addedEnemies_.end(),
                  enemyOwnedBy)) {
    if (enemyIdsFixed_)
      for (AddedEnemy &enemy : addedEnemies_)
        enemy.defined = enemy.defined && enemy.owner != owner;
    else
      std::erase_if(addedEnemies_, enemyOwnedBy);
    MountEnemies();
  } else if (items && !addedEnemies_.empty()) {
    MountEnemies();
  }
  if (skills == addedSkills_.end() && effects == addedEffects_.end() &&
      updatedSkills_.find(owner) == updatedSkills_.end() &&
      updatedEffects_.find(owner) == updatedEffects_.end() &&
      updatedItems_.find(owner) == updatedItems_.end() &&
      updatedEnemies_.find(owner) == updatedEnemies_.end())
    return;
  if (skills != addedSkills_.end())
    addedSkills_.erase(skills);
  if (effects != addedEffects_.end())
    addedEffects_.erase(effects);
  MountAdded(owner);
  const bool updatedSkills = updatedSkills_.erase(std::string(owner)) != 0;
  const bool updatedEffects = updatedEffects_.erase(std::string(owner)) != 0;
  const bool updatedItems = updatedItems_.erase(std::string(owner)) != 0;
  const bool updatedEnemies = updatedEnemies_.erase(std::string(owner)) != 0;
  if (updatedSkills || updatedEffects || updatedItems || updatedEnemies)
    MountUpdates();
}

bool GameTables::TableBuilt() const {
  return mem::global_load(addr::kSkillTable) != 0;
}

void GameTables::MountAdded(std::string_view owner) {
  RebuildScriptOf();
  MountScripts();
  vfs::FileSystem &files = vfs::VFS::Get().Files();
  const std::string name = PatchName(owner);
  const auto skills = addedSkills_.find(owner);
  const auto effects = addedEffects_.find(owner);
  const bool hasSkills =
      skills != addedSkills_.end() &&
      std::any_of(skills->second.begin(), skills->second.end(),
                  [](const AddedSkill &skill) { return skill.verified; });
  const bool hasEffects =
      effects != addedEffects_.end() && !effects->second.empty();
  if (!hasSkills && !hasEffects) {
    files.Remove(name);
    return;
  }

  const vfs::Key table = vfs::Key::FromRelative(kSkillTableFile);
  const vfs::Key motion = vfs::Key::FromRelative(kSkillMotionFile);
  const vfs::Key effect = vfs::Key::FromRelative(kSkillEffectFile);
  const vfs::Key sound = vfs::Key::FromRelative(kSkillSoundFile);
  const vfs::Key effectTable = vfs::Key::FromRelative(kEffectTableFile);
  vfs::DbRows rows;
  std::unordered_map<vfs::Key, char> separators;
  const auto separatorOf = [&separators](const vfs::Key &key) {
    auto separator = separators.find(key);
    if (separator == separators.end())
      separator =
          separators.emplace(key, DatabaseFile::Base(key).Separator()).first;
    return separator->second;
  };
  const auto rowFor = [&separatorOf](const vfs::Key &key,
                                     std::string_view row) {
    return DatabaseFile::Joined(DatabaseFile::Cells(row), separatorOf(key));
  };
  if (hasSkills)
    for (const AddedSkill &skill : skills->second) {
      if (!skill.verified)
        continue;
      rows[table].push_back(rowFor(table, skill.table));
      for (const std::string_view language : kWordLanguages) {
        const vfs::Key words = vfs::Key::FromRelative(
            std::format("database\\skwd_new_{}.u16", language));
        rows[words].push_back(
            DatabaseFile::WordRow(skill.words, separatorOf(words)));
      }
      rows[motion].push_back(skill.motion);
      rows[effect].push_back(skill.effect);
      rows[sound].push_back(skill.sound);
    }
  if (hasEffects)
    for (const AddedEffect &added : effects->second)
      rows[effectTable].push_back(rowFor(
          effectTable, std::format("{},{}{},{}", added.id, kEffectNamePrefix,
                                   added.id, added.cells)));
  files.AddPatch(name, vfs::kPriorityMod, std::move(rows));
}

std::string GameTables::ItemName(u32 id) const {
  const auto *p =
      mem::try_at<const ITEM__TABLE>(ItemTable().Get(id).Address());
  return p ? MirrorCollection::WideText(p->phenome.name, kTextCap)
                 .value_or(std::string())
           : std::string{};
}

std::string GameTables::SkillName(u32 id) const {
  const u32 rec = SkillRecord(id);
  const auto *p = mem::try_at<const SKILL__TABLE>(rec);
  return Name(p ? u32(p->phenome.name) : 0);
}

const MirrorCollection &GameTables::ItemTable() { return kItemTable; }
const MirrorCollection &GameTables::SkillTable() { return kSkillTable; }
const MirrorCollection &GameTables::EffectTable() { return kEffectTable; }

const MirrorCollection &GameTables::BGMTable() { return kBGMTable; }

} // namespace bd::engine
