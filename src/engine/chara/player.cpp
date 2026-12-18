/**
 * @file    engine/chara/player.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#include "engine/chara/player.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <format>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <string>

#include <rex/ppc/context.h>
#include <rex/ppc/hook.h>
#include <rex/ppc/midasm.h>
#include <rex/ppc/stack.h>
#include <rex/string/text.h>

#include "core/logging.h"
#include "core/mem.h"
#include "engine/events.h"
#include "engine/db/game_tables.h"
#include "engine/save/mod_row_swap.h"

REX_IMPORT(__imp__Player__RecalcParams, PlayerRecalcParams, void(u32, u32));
REX_IMPORT(__imp__Player__ApplyPassiveEffect, PlayerApplyPassiveEffect,
           void(u32, u32, u32));
REX_IMPORT(__imp__Player__GetEXPForLevel, PlayerGetEXPForLevel, u32(u32, u32));
REX_IMPORT(__imp__CharaClassTable_GetExp, CharaClassTableGetExp,
           u32(u32, u32));

namespace bd::engine {

namespace addr {
REX_GUEST_GLOBAL(be_u32, kCharaClassTable, 0x82DC9B40); // g_pCharaClassTable
// g_pCharaBaseStatTable
REX_GUEST_GLOBAL(be_u32, kCharaBaseStatTable, 0x82DC9B44);
// g_charaClassMaxRank. 16, or 99 when bdLoadFixedGameData reads the newTables
// data set.
REX_GUEST_GLOBAL(be_u32, kCharaClassMaxRank, 0x8276FCB4);
} // namespace addr

namespace {

constexpr u32 kClassNameCap = 64;
constexpr u32 kAbilityNameCap = 64;
constexpr u32 kAbilityDescCap = 256;

constexpr std::array<MirrorField, 7> kAbilityFields{{
    {"rank", offsetof(CharaSkillDef_t, rank), MirrorKind::kU32},
    {"index", offsetof(CharaSkillDef_t, index), MirrorKind::kU32},
    {"ability", offsetof(CharaSkillDef_t, code), MirrorKind::kLabel, 1, 0,
     nullptr, &Player::AbilityKeyword},
    {"ability_id",offsetof(CharaSkillDef_t, code), MirrorKind::kU32},
    {"param", offsetof(CharaSkillDef_t, param), MirrorKind::kU32},
    {"name", offsetof(CharaSkillDef_t, name), MirrorKind::kTextPtr16, 1,
     kAbilityNameCap},
    {"description", offsetof(CharaSkillDef_t, desc), MirrorKind::kTextPtr16, 1,
     kAbilityDescCap},
}};
constexpr MirrorType kAbilityType{"ability", sizeof(CharaSkillDef_t),
                                  kAbilityFields};

constexpr std::array<MirrorField, 10> kClassFields{{
    {.lua = "id", .offset = offsetof(CharaClassTableEntry_t, classId),
     .kind = MirrorKind::kU32, .set = &kClassSet},
    {"name", offsetof(CharaClassTableEntry_t, name), MirrorKind::kTextPtr16, 1,
     kClassNameCap},
    {"strength", offsetof(CharaClassTableEntry_t, strength), MirrorKind::kI16},
    {"agility", offsetof(CharaClassTableEntry_t, agility), MirrorKind::kI16},
    {"intellect", offsetof(CharaClassTableEntry_t, intellect),
     MirrorKind::kI16},
    {"wisdom", offsetof(CharaClassTableEntry_t, wisdom), MirrorKind::kI16},
    {"vitality", offsetof(CharaClassTableEntry_t, vitality), MirrorKind::kI16},
    {"evasion", offsetof(CharaClassTableEntry_t, evade), MirrorKind::kI32},
    {"abilities", offsetof(CharaClassTableEntry_t, skills),
     MirrorKind::kStruct, kClassSkillCount, 0, &kAbilityType},
    {"basic", offsetof(CharaClassTableEntry_t, innate), MirrorKind::kStruct,
     kClassInnateCount, 0, &kAbilityType},
}};
constexpr MirrorType kClassType{"class", sizeof(CharaClassTableEntry_t),
                                kClassFields};

MirrorRange ClassRows() {
  return {mem::global_load(addr::kCharaClassTable), kCharaClassCount};
}

MirrorRange AbilityRows() {
  const u32 table = mem::global_load(addr::kCharaClassTable);
  if (!table)
    return {};
  return {table + static_cast<u32>(offsetof(CharaClassTableEntry_t, skills)),
          kCharaClassCount * kClassAbilityCount, kClassAbilityCount,
          static_cast<u32>(sizeof(CharaClassTableEntry_t))};
}

std::optional<std::string> AbilityClassName(const MirrorRecord &row) {
  const u32 table = mem::global_load(addr::kCharaClassTable);
  const u32 address = row.Address();
  if (!table || address < table)
    return std::nullopt;
  const u32 size = static_cast<u32>(sizeof(CharaClassTableEntry_t));
  const auto *entry = mem::try_at<const CharaClassTableEntry_t>(
      table + (address - table) / size * size);
  if (!entry)
    return std::nullopt;
  return MirrorCollection::WideText(static_cast<u32>(entry->name),
                                    kClassNameCap);
}

constexpr MirrorCollection kClassTable{"class", kClassType, ClassRows, "id",
                                       "name"};
constexpr MirrorCollection kAbilityTable{"ability", kAbilityType, AbilityRows,
                                         "", "name", 0,
                                         {"class", AbilityClassName, false}};

// The ability codes whose value is a technique the battle command list shows.
constexpr u32 kAbilityAddSkill = 1;
constexpr u32 kAbilitySwordSkill = 7;

bool IsUnusedRow(const CharaSkillDef_t &def) {
  return static_cast<u32>(def.code) == kAbilityAddSkill &&
         static_cast<u32>(def.param) == 0;
}

struct AddedAbility {
  std::string owner;
  AbilityDefinition definition;
  u32 row = 0;
  CharaSkillDef_t stock{};

  bool IsWritten() const;
  // Empty when the row is written, or when the class table is not built yet
  // and the row waits for it.
  std::optional<std::string> Write();
  void Restore() const;
};

struct HostState {
  std::vector<AddedAbility> addedAbilities;
  std::map<std::string, u32> abilityText;
  std::map<u32, std::vector<Player::SkillGrant>> skillGrants; // by slot id
};

std::optional<HostState> g_host;

// The entry of a class id, zero when the table is not built or lacks it.
u32 ClassEntryAddress(u32 classId) {
  const u32 table = mem::global_load(addr::kCharaClassTable);
  if (!table)
    return 0;
  for (u32 i = 0; i < kCharaClassCount; ++i) {
    const u32 address =
        table + i * static_cast<u32>(sizeof(CharaClassTableEntry_t));
    const auto *entry = mem::try_at<const CharaClassTableEntry_t>(address);
    if (entry && static_cast<u32>(entry->classId) == classId)
      return address;
  }
  return 0;
}

// Text as a wide string on the engine heap, kept for the session and shared
// by every row that carries the same text. Zero when it cannot be stored.
u32 AbilityText(const std::string &text) {
  const std::u16string wide = rex::string::ToUTF16(text);
  const u32 units = static_cast<u32>(wide.size()) + 1;
  const auto kept = g_host->abilityText.find(text);
  if (kept != g_host->abilityText.end() &&
      MirrorCollection::WideText(kept->second, units) ==
          rex::string::ToUTF8(wide))
    return kept->second;

  const u32 bytes = units * static_cast<u32>(sizeof(u16));
  const u32 fresh = mem::TitleAlloc(bytes);
  if (!fresh || !mem::try_at<u8>(fresh + bytes - 1))
    return 0;
  auto *dest = mem::try_at<char16_t>(fresh);
  if (!dest)
    return 0;
  rex::string::CopyAndSwapTruncating(dest, wide, units);
  g_host->abilityText[text] = fresh;
  return fresh;
}

bool AddedAbility::IsWritten() const {
  const u32 table = mem::global_load(addr::kCharaClassTable);
  const u32 size =
      kCharaClassCount * static_cast<u32>(sizeof(CharaClassTableEntry_t));
  if (!table || row < table || row >= table + size)
    return false;
  const auto *def = mem::try_at<const CharaSkillDef_t>(row);
  return def && static_cast<u32>(def->rank) == definition.rank &&
         static_cast<u32>(def->code) == definition.code &&
         static_cast<u32>(def->param) == definition.param;
}

std::optional<std::string> AddedAbility::Write() {
  if (IsWritten())
    return std::nullopt;
  row = 0;
  if (!mem::global_load(addr::kCharaClassTable))
    return std::nullopt;

  const AbilityDefinition &d = definition;
  const u32 entryAddress = ClassEntryAddress(d.classId);
  auto *entry = entryAddress
                    ? mem::try_at<CharaClassTableEntry_t>(entryAddress)
                    : nullptr;
  if (!entry)
    return std::format("the class table has no class {}", d.classId);

  for (const CharaSkillDef_t &def : entry->innate)
    if (static_cast<u32>(def.code) == d.code &&
        static_cast<u32>(def.param) == d.param)
      return std::format("class {} already has an ability with code {} and "
                         "param {}, and the engine lists one of a pair",
                         d.classId, d.code, d.param);

  u32 unused = kClassSkillCount;
  for (u32 i = 0; i < kClassSkillCount; ++i) {
    const CharaSkillDef_t &def = entry->skills[i];
    if (IsUnusedRow(def)) {
      if (unused == kClassSkillCount)
        unused = i;
      continue;
    }
    if (static_cast<u32>(def.rank) == d.rank)
      return std::format("class {} already has an ability at rank {}",
                         d.classId, d.rank);
    if (static_cast<u32>(def.code) == d.code &&
        static_cast<u32>(def.param) == d.param)
      return std::format("class {} already has an ability with code {} and "
                         "param {}, and the engine lists one of a pair",
                         d.classId, d.code, d.param);
  }
  if (unused == kClassSkillCount)
    return std::format("class {} has no free ability row, all {} are used",
                       d.classId, kClassSkillCount);

  const u32 name = AbilityText(d.name);
  const u32 desc = AbilityText(d.desc);
  if (!name || !desc)
    return std::string("the name and description could not be stored");

  CharaSkillDef_t &def = entry->skills[unused];
  stock = def;
  row = entryAddress +
        static_cast<u32>(offsetof(CharaClassTableEntry_t, skills)) +
        unused * static_cast<u32>(sizeof(CharaSkillDef_t));
  def.rank = d.rank;
  def.code = d.code;
  def.param = d.param;
  def.name = name;
  def.desc = desc;
  REXBD_DEBUG("lua [{}] ability '{}' written to class {} at rank {}, row {}",
              owner, d.name, d.classId, d.rank, unused);
  return std::nullopt;
}

void AddedAbility::Restore() const {
  if (!IsWritten())
    return;
  if (auto *def = mem::try_at<CharaSkillDef_t>(row))
    *def = stock;
}

void ApplySkillGrants(u32 chara, u32 paramsAddress) {
  const Chara who(chara);
  const auto it = g_host->skillGrants.find(who.SlotId());
  if (it == g_host->skillGrants.end() || it->second.empty() || who.IsEnemy())
    return;
  const auto *params = mem::try_at<const CharaBattleParams_t>(paramsAddress);
  if (!params)
    return;
  const std::vector<Chara::EffectEntry> passives = params->PassiveEffects();

  rex::ppc::StackFrame frame;
  const auto pair = frame.Push<CharaPassiveEffect_t>();
  const u32 pairAddress = pair.GetGuestAddress();

  for (const Player::SkillGrant &grant : it->second) {
    if (!GameTables::Get().SkillRecord(grant.skill))
      continue;
    const bool listed = std::any_of(
        passives.begin(), passives.end(), [&](const Chara::EffectEntry &e) {
          return (e.type == kAbilityAddSkill ||
                  e.type == kAbilitySwordSkill) &&
                 e.value == grant.skill;
        });
    if (listed)
      continue;
    pair->type = kAbilityAddSkill;
    pair->value = grant.skill;
    PlayerApplyPassiveEffect(chara, paramsAddress, pairAddress);
  }
}

} // namespace

std::optional<Player::ClassSkill> Player::FindClassSkill(CharaClass c,
                                                         u32 rank) {
  const u32 table = mem::global_load(addr::kCharaClassTable);
  if (!table)
    return std::nullopt;
  const u32 classId = static_cast<u32>(c);
  for (u32 i = 0; i < kCharaClassCount; ++i) {
    const auto *entry = mem::try_at<const CharaClassTableEntry_t>(
        table + i * sizeof(CharaClassTableEntry_t));
    if (!entry || static_cast<u32>(entry->classId) != classId)
      continue;
    for (const CharaSkillDef_t &def : entry->skills)
      if (static_cast<u32>(def.rank) == rank)
        return ClassSkill{static_cast<u32>(def.rank),
                          static_cast<u32>(def.code),
                          static_cast<u32>(def.param),
                          static_cast<u32>(def.name)};
    return std::nullopt;
  }
  return std::nullopt;
}

const MirrorCollection &Player::ClassTable() { return kClassTable; }

std::span<const LuaField> Player::AbilityFields() {
  static constexpr std::array<LuaField, 9> fields{{
      {.name = "class", .type = FieldType::kAny, .required = true,
       .text = "The class the ability belongs to. A CLASS_ member, a db.class "
               "row or a class id."},
      {.name = "key", .type = FieldType::kText, .required = true,
       .text = "The name of the row inside the mod. 1 to 48 lowercase "
               "letters, digits and underscores."},
      {.name = "rank", .type = FieldType::kAny, .required = true,
       .text = "The class rank that grants the ability. 1 to 99. No other "
               "ability of the class can hold the rank."},
      {.name = "name", .type = FieldType::kAny, .required = true,
       .text = "The name the Skill screen shows, in every language."},
      {.name = "description", .type = FieldType::kText,
       .text = "The help line of the Skill screen."},
      {.name = "ability", .type = FieldType::kAny,
       .text = "The ability code. An ABILITY_ member or its number. Required "
               "unless on_damage or on_damage_dealt is set."},
      {.name = "param", .type = FieldType::kAny,
       .text = "The param of the code. Its kind depends on the code. nil is 0 "
               "for a code whose param is a number or unused."},
      {.name = "on_damage", .type = FieldType::kFunction,
       .text = "The function that runs as an OnPreDamageApplied hook for a "
               "hit whose owner has the ability equipped."},
      {.name = "on_damage_dealt", .type = FieldType::kFunction,
       .text = "The function that runs as an OnPostDamageApplied hook for a "
               "hit whose owner has the ability equipped."},
  }};
  return fields;
}

std::span<const LuaStruct> Player::Structs() {
  static const std::array<LuaStruct, 1> structs{{
      {.name = "AbilityDefinition",
       .text = "The table db.ability:Add takes. The ability fills a free "
               "rank of its class.",
       .fields = AbilityFields()},
  }};
  return structs;
}
const MirrorCollection &Player::AbilityTable() { return kAbilityTable; }

u32 Player::AbilityCode(std::string_view keyword) {
  for (const EnumEntry &entry : kAbilityEntries)
    if (MirrorCollection::SameText(entry.name, keyword))
      return entry.value;
  return 0;
}

std::string Player::AbilityKeyword(u32 code) {
  const EnumEntry *entry = kAbilityCodeSet.Holding(code);
  return entry ? std::string(entry->name) : std::string();
}

std::optional<AbilityRefusal>
Player::AddAbility(std::string_view owner,
                   const AbilityDefinition &definition) {
  const AbilityDefinition &d = definition;
  const auto refuse = [](std::string message) {
    return std::optional<AbilityRefusal>(AbilityRefusal{std::move(message)});
  };
  if (d.classId >= kCharaClassCount)
    return refuse(std::format("class {} is outside 0 to {}", d.classId,
                              kCharaClassCount - 1));
  if (d.rank == 0 || d.rank > kClassRankMax)
    return refuse(
        std::format("rank {} is outside 1 to {}", d.rank, kClassRankMax));
  if (d.code == 0 || AbilityKeyword(d.code).empty())
    return refuse(std::format("code {} is not an ability code", d.code));
  if (d.code == kAbilityAddSkill && d.param == 0)
    return refuse("ADD_SKILL needs param, the technique it grants");
  if (d.code == kAbilityAddSkill && !GameTables::Get().SkillDefined(d.param))
    return refuse(std::format("ADD_SKILL grants skill {}, which is neither a "
                              "stock row nor one a mod defined",
                              d.param));
  if (d.name.empty())
    return refuse("name is empty");

  const auto same = [&](const AddedAbility &added) {
    return added.owner == owner && added.definition.row == d.row;
  };
  for (const AddedAbility &added : g_host->addedAbilities)
    if (same(added))
      added.Restore();
  std::erase_if(g_host->addedAbilities, same);

  std::string_view className = "?";
  for (const EnumEntry &entry : kClassEntries)
    if (entry.value == d.classId)
      className = entry.name;
  constexpr size_t kLast = std::numeric_limits<size_t>::max();
  bool displaced = false;
  for (const AddedAbility &added : g_host->addedAbilities) {
    const AbilityDefinition &other = added.definition;
    if (other.classId != d.classId)
      continue;
    if (other.rank == d.rank) {
      const bool sameOwner = added.owner == owner;
      if (sameOwner || other.order.value_or(kLast) <= d.order.value_or(kLast))
        return AbilityRefusal{
            std::format("takes a class rank no {} holds, and {} rank {} holds "
                        "{}",
                        sameOwner ? "other ability of the mod"
                                  : "mod higher in the Mods list",
                        className, d.rank, other.row.Text()),
            true};
      displaced = true;
      continue;
    }
    if (other.code == d.code && other.param == d.param)
      return refuse(
          std::format("class {} already has an ability with code {} and "
                      "param {} added by the mod '{}', and the engine "
                      "lists one of a pair",
                      d.classId, d.code, d.param, added.owner));
  }
  if (displaced) {
    const auto held = [&d](const AddedAbility &added) {
      return added.definition.classId == d.classId &&
             added.definition.rank == d.rank;
    };
    for (const AddedAbility &added : g_host->addedAbilities)
      if (held(added)) {
        added.Restore();
        REXBD_WARN("lua [{}] ability {} takes {} rank {} from {}, '{}' is "
                   "higher in the Mods list",
                   owner, d.row.Text(), className, d.rank,
                   added.definition.row.Text(), owner);
      }
    std::erase_if(g_host->addedAbilities, held);
  }

  AddedAbility added{std::string(owner), d};
  if (std::optional<std::string> refused = added.Write())
    return refuse(std::move(*refused));
  g_host->addedAbilities.push_back(std::move(added));
  return std::nullopt;
}

void Player::RemoveAbilitiesGranting(std::string_view owner, u32 skill) {
  const auto granting = [owner, skill](const AddedAbility &added) {
    return added.owner == owner && added.definition.code == kAbilityAddSkill &&
           added.definition.param == skill;
  };
  for (const AddedAbility &added : g_host->addedAbilities)
    if (granting(added)) {
      REXBD_ERROR("lua [{}] ability '{}' removed, it grants skill {} which "
                  "was refused",
                  owner, added.definition.name, skill);
      added.Restore();
    }
  std::erase_if(g_host->addedAbilities, granting);
}

void Player::RemoveAbilitiesOf(std::string_view owner) {
  const auto owned = [owner](const AddedAbility &added) {
    return added.owner == owner;
  };
  for (const AddedAbility &added : g_host->addedAbilities)
    if (owned(added))
      added.Restore();
  std::erase_if(g_host->addedAbilities, owned);
}

MirrorRecord Player::Ability(u32 classId, u32 rank) {
  const u32 table = mem::global_load(addr::kCharaClassTable);
  const u32 entryAddress = ClassEntryAddress(classId);
  const auto *entry =
      entryAddress ? mem::try_at<const CharaClassTableEntry_t>(entryAddress)
                   : nullptr;
  if (!entry)
    return {};
  const u32 first = (entryAddress - table) /
                    static_cast<u32>(sizeof(CharaClassTableEntry_t)) *
                    kClassAbilityCount;
  for (u32 i = 0; i < kClassSkillCount; ++i) {
    const CharaSkillDef_t &def = entry->skills[i];
    if (!IsUnusedRow(def) && static_cast<u32>(def.rank) == rank)
      return kAbilityTable.At(first + i);
  }
  return {};
}

MirrorRecord Player::Ability(const ModRowKey &row) {
  const std::optional<std::pair<u32, u32>> place = AddedAbilityPlace(row);
  return place ? Ability(place->first, place->second) : MirrorRecord{};
}

const ModRowKey *Player::AddedAbilityAt(u32 classId, u32 rank) {
  for (const AddedAbility &added : g_host->addedAbilities)
    if (added.definition.classId == classId && added.definition.rank == rank)
      return &added.definition.row;
  return nullptr;
}

std::optional<std::pair<u32, u32>>
Player::AddedAbilityPlace(const ModRowKey &row) {
  for (const AddedAbility &added : g_host->addedAbilities)
    if (added.definition.row == row)
      return std::pair{added.definition.classId, added.definition.rank};
  return std::nullopt;
}

std::optional<u32> Player::AbilityClass(const MirrorRecord &record) {
  const u32 table = mem::global_load(addr::kCharaClassTable);
  const u32 address = record.Address();
  if (!table || address < table)
    return std::nullopt;
  const u32 size = static_cast<u32>(sizeof(CharaClassTableEntry_t));
  const auto *entry = mem::try_at<const CharaClassTableEntry_t>(
      table + (address - table) / size * size);
  if (!entry)
    return std::nullopt;
  return static_cast<u32>(entry->classId);
}

const ModRowKey *Player::AbilityRow(const MirrorRecord &record) {
  const u32 address = record.Address();
  if (!address)
    return nullptr;
  for (const AddedAbility &added : g_host->addedAbilities)
    if (added.row == address)
      return &added.definition.row;
  return nullptr;
}

u32 Player::FreeParam(std::string_view owner, u32 classId, u32 rank, u32 code) {
  std::set<u32> used;
  const u32 entryAddress = ClassEntryAddress(classId);
  const auto *entry =
      entryAddress ? mem::try_at<const CharaClassTableEntry_t>(entryAddress)
                   : nullptr;
  if (entry) {
    const auto note = [&](const CharaSkillDef_t &def) {
      if (static_cast<u32>(def.code) == code &&
          static_cast<u32>(def.rank) != rank)
        used.insert(static_cast<u32>(def.param));
    };
    for (const CharaSkillDef_t &def : entry->skills)
      note(def);
    for (const CharaSkillDef_t &def : entry->innate)
      note(def);
  }
  for (const AddedAbility &added : g_host->addedAbilities) {
    const AbilityDefinition &other = added.definition;
    if (other.classId == classId && other.code == code &&
        !(added.owner == owner && other.rank == rank))
      used.insert(other.param);
  }
  u32 param = 1;
  while (used.contains(param))
    ++param;
  return param;
}

void Player::WriteAddedAbilities() {
  std::erase_if(g_host->addedAbilities, [](AddedAbility &added) {
    const std::optional<std::string> refused = added.Write();
    if (refused)
      REXBD_WARN("lua [{}] ability '{}' was dropped: {}", added.owner,
                 added.definition.name, *refused);
    return refused.has_value();
  });
}

std::optional<std::string> Player::DisplayName() const {
  return GameTables::DisplayName(
      std::format("pc{:02}", SlotId() / kSlotIdStep));
}

u32 Player::MaxLevel() {
  const u32 va = mem::global_load(addr::kCharaBaseStatTable);
  const auto *table =
      va ? mem::try_at<const CharaBaseStatTable_t>(va) : nullptr;
  return table ? static_cast<u32>(table->maxLevel) : 0;
}

u32 Player::MaxClassRank() {
  return mem::global_load(addr::kCharaClassMaxRank);
}

u32 Player::Level() const {
  const auto *self = Self<PlayerChara_t>();
  return self ? static_cast<u32>(self->level) : 0;
}

u32 Player::Exp() const {
  const auto *self = Self<PlayerChara_t>();
  return self ? static_cast<u32>(self->exp) : 0;
}

u32 Player::EquipCount() const {
  const auto *self = Self<PlayerChara_t>();
  return self ? static_cast<u32>(self->equipCount) : 0;
}

u32 Player::Equipment(u32 slot) const {
  if (slot >= kCharaEquipCount)
    return 0;
  const auto *self = Self<PlayerChara_t>();
  return self ? static_cast<u32>(self->equipment[slot]) : 0;
}

u32 Player::UnlockedClasses() const {
  const auto *self = Self<PlayerChara_t>();
  return self ? static_cast<u32>(self->unlockedClasses) : 0;
}

bool Player::SetUnlockedClasses(u32 mask) {
  auto *self = Self<PlayerChara_t>();
  if (!self)
    return false;
  self->unlockedClasses = mask;
  return true;
}

bool Player::IsClassUnlocked(CharaClass c) const {
  return (UnlockedClasses() & ClassBit(c)) != 0;
}

u32 Player::ClassRank(CharaClass c) const {
  const auto *self = Self<PlayerChara_t>();
  return self ? static_cast<u32>(self->classes[static_cast<u32>(c)].rank) : 0;
}

u32 Player::ClassSP(CharaClass c) const {
  const auto *self = Self<PlayerChara_t>();
  return self ? static_cast<u32>(self->classes[static_cast<u32>(c)].sp) : 0;
}

bool Player::SetClassSP(CharaClass c, u32 v) {
  const u32 i = static_cast<u32>(c);
  if (i >= kCharaClassCount)
    return false;
  auto *self = Self<PlayerChara_t>();
  if (!self)
    return false;
  self->classes[i].sp = v;
  return true;
}

std::optional<u32> Player::NextLevelExp() const {
  const u32 level = Level();
  if (!Address() || level >= MaxLevel())
    return std::nullopt;
  return PlayerGetEXPForLevel(Address(), level + 1);
}

std::optional<u32> Player::NextRankSP(CharaClass c) const {
  const u32 rank = ClassRank(c);
  if (!Address() || rank >= MaxClassRank())
    return std::nullopt;
  return CharaClassTableGetExp(static_cast<u32>(c), rank + 1);
}

u32 Player::BaseStat(u32 i) const {
  if (i >= kCharaBlockStatCount)
    return 0;
  const auto *self = Self<PlayerChara_t>();
  return self ? static_cast<u32>(self->baseStats[i]) : 0;
}

u32 Player::ClassStat(CharaClass c, u32 i) const {
  if (i >= kCharaBlockStatCount)
    return 0;
  const auto *self = Self<PlayerChara_t>();
  return self ? static_cast<u32>(self->classes[static_cast<u32>(c)].stats[i])
              : 0;
}

u32 Player::ClassSlotCount(CharaClass c) const {
  const auto *self = Self<PlayerChara_t>();
  return self ? static_cast<u32>(self->classes[static_cast<u32>(c)].slotCount)
              : 0;
}

Player::SkillSlot Player::ClassSlot(CharaClass c, u32 i) const {
  if (i >= kCharaSkillSlotCount)
    return {};
  const auto *self = Self<PlayerChara_t>();
  if (!self)
    return {};
  const CharaSkillSlot_t &slot = self->classes[static_cast<u32>(c)].slots[i];
  return {static_cast<u32>(slot.classIndex), static_cast<u32>(slot.rank)};
}

bool Player::SetClassSlot(CharaClass list, u32 index, SkillSlot slot) {
  auto *self = Self<PlayerChara_t>();
  if (!self || index >= kCharaSkillSlotCount)
    return false;
  CharaSkillSlot_t &pair = self->classes[static_cast<u32>(list)].slots[index];
  pair.classIndex = slot.classIndex;
  pair.rank = slot.rank;
  return true;
}

u32 Player::ClassGate() const {
  const auto *self = Self<PlayerChara_t>();
  return self ? static_cast<u32>(self->classGate) : 0;
}

std::optional<CharaClass> Player::ActiveClass() const {
  const auto *self = Self<PlayerChara_t>();
  const u32 raw = self ? static_cast<u32>(self->activeClass) : 0;
  switch (raw) {
  case 0:
    return CharaClass::kWhiteMagic;
  case 1:
    return CharaClass::kBlackMagic;
  case 2:
    return CharaClass::kSupportMagic;
  case 3:
    return CharaClass::kBarrierMagic;
  case 4:
    return CharaClass::kSwordMaster;
  case 5:
    return CharaClass::kMonk;
  case 6:
    return CharaClass::kGuardian;
  case 7:
    return CharaClass::kAssassin;
  case 8:
    return CharaClass::kGeneralist;
  default:
    return std::nullopt;
  }
}

u32 Player::PermanentBonus(engine::PermanentBonus which) const {
  const auto *self = Self<PlayerChara_t>();
  return self ? static_cast<u32>(self->permanentBonus[static_cast<u32>(which)])
              : 0;
}

bool Player::SetPermanentBonus(engine::PermanentBonus which, u32 v) {
  const u32 i = static_cast<u32>(which);
  if (i >= kPermanentBonusCount)
    return false;
  auto *self = Self<PlayerChara_t>();
  if (!self)
    return false;
  self->permanentBonus[i] = v;
  return true;
}

bool Player::CanLead() const { return !HasStatus(CharaStatus::kPetrify); }

SkillGrantResult Player::AddSkill(u32 skill, std::string_view owner) {
  if (!Self<PlayerChara_t>() || skill == 0)
    return SkillGrantResult::kNoMember;
  GameTables &tables = GameTables::Get();
  if (!tables.SkillDefined(skill))
    return SkillGrantResult::kUndefined;
  if (tables.TableBuilt() && tables.SkillRecord(skill) == 0)
    return SkillGrantResult::kNotInTable;
  std::vector<SkillGrant> &grants = g_host->skillGrants[SlotId()];
  const bool granted =
      std::any_of(grants.begin(), grants.end(),
                  [skill](const SkillGrant &g) { return g.skill == skill; });
  if (!granted)
    grants.push_back({skill, std::string(owner)});
  ApplySkillGrants(Address(), ParamsAddress());
  return SkillGrantResult::kGranted;
}

bool Player::RemoveSkill(u32 skill) {
  const auto it = g_host->skillGrants.find(SlotId());
  if (!Self<PlayerChara_t>() || it == g_host->skillGrants.end())
    return false;
  if (std::erase_if(it->second, [skill](const SkillGrant &g) {
        return g.skill == skill;
      }) == 0)
    return false;
  PlayerRecalcParams(Address(), ParamsAddress());
  ApplySkillGrants(Address(), ParamsAddress());
  return true;
}

void Player::Init() {
  Events::Subscribe<PreModUnloaded>([](const PreModUnloaded &e) {
    const std::string_view owner = e.owner ? *e.owner : e.folder;
    ModRowSwap::Get().Hold(owner);
    RemoveSkillsOf(owner);
  });
  Events::Subscribe<PreModUnloaded>([](const PreModUnloaded &e) {
    RemoveAbilitiesOf(e.owner ? *e.owner : e.folder);
  });
}

void Player::AttachTitle() { g_host.emplace(); }

void Player::DetachTitle() { g_host.reset(); }

std::map<u32, std::vector<Player::SkillGrant>> Player::SkillGrants() {
  return g_host ? g_host->skillGrants
                : std::map<u32, std::vector<Player::SkillGrant>>();
}

void Player::SetSkillGrants(
    std::map<u32, std::vector<Player::SkillGrant>> grants) {
  if (g_host)
    g_host->skillGrants = std::move(grants);
}

void Player::RemoveSkillsOf(std::string_view owner) {
  for (auto &[slot, grants] : g_host->skillGrants)
    std::erase_if(grants,
                  [owner](const SkillGrant &g) { return g.owner == owner; });
}

void Player::Recalc() {
  if (!Self<PlayerChara_t>())
    return;
  WriteAddedAbilities();
  PlayerRecalcParams(Address(), ParamsAddress());
  ApplySkillGrants(Address(), ParamsAddress());
}

} // namespace bd::engine

REX_MIDASM_HOOK(bdClassTableStoredHook, ()) {
  bd::engine::Player::WriteAddedAbilities();
}
REX_MIDASM_AT(bdClassTableStoredHook, kbdClassTableStoredHook, after);

REX_DETOUR(Player__RecalcParams, void, (u32 chara, u32 params)) {
  bd::engine::Player::WriteAddedAbilities();
  original(chara, params);
  bd::engine::ApplySkillGrants(chara, params);
}
