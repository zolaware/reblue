/**
 * @file    engine/chara.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#include "engine/chara.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <format>
#include <iterator>
#include <limits>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <unordered_set>

#include <rex/kernel/types/memory.h>
#include <rex/kernel/memory_view.h>
#include <rex/ppc/context.h>
#include <rex/ppc/hook.h>
#include <rex/ppc/midasm.h>
#include <rex/ppc/stack.h>
#include <rex/string/text.h>

#include "core/cvar_table.h"
#include "core/guest_global.h"
#include "core/logging.h"
#include "core/memory_helpers.h"
#include "engine/events.h"
#include "engine/game.h"
#include "engine/game_tables.h"
#include "engine/iss_event.h"
#include "engine/save/mod_row_swap.h"
#include "engine/scene_file.h"
#include "engine/state_layout.h"
#include "engine/visual_object.h"
#include "engine/visual_render.h"
#include "gpu/gpu.h"

REX_IMPORT(__imp__Player__RecalcParams, PlayerRecalcParams, void(u32, u32));
REX_IMPORT(__imp__Player__ApplyPassiveEffect, PlayerApplyPassiveEffect,
           void(u32, u32, u32));

// The position and rotation setters of the NpcTask, which take the task's
// placement object (task + 0x68) and the three floats. The engine reaches them
// through that object's vtable.
REX_IMPORT(__imp__NpcTask__SetPosition, NpcTaskSetPosition,
           void(u32, f64, f64, f64));
REX_IMPORT(__imp__NpcTask__SetRotation, NpcTaskSetRotation,
           void(u32, f64, f64, f64));

// The NpcTask constructor the field load step runs for each NPC entry. The
// last two arguments each point to two words, the entry and its id, then the
// source kind and the model.
REX_IMPORT(__imp__NpcTask__ctor, ConstructNpcTask,
           u32(u32, u32, u32, u32));

REX_IMPORT(__imp__Player__GetEXPForLevel, PlayerGetEXPForLevel, u32(u32, u32));
REX_IMPORT(__imp__CharaClassTable_GetExp, CharaClassTableGetExp,
           u32(u32, u32));
REX_IMPORT(__imp__D3DDevice_SetPixelShaderConstantFN,
           DeviceSetPixelShaderConstantFN, void(u32, u32, u32, u32, u64));
// The hooked entry, to update the host draw state.
REX_IMPORT(D3DDevice_SetTexture, DeviceSetTexture, void(u32, u32, u32, u64));

namespace bd::engine {

namespace addr {
REX_GUEST_GLOBAL(be_u32, kCharaClassTable, 0x82DC9B40); // g_pCharaClassTable
REX_GUEST_GLOBAL(be_u32, kNpcManTask, 0x82DC9970);      // g_pNpcManTask
// g_pCharaBaseStatTable
REX_GUEST_GLOBAL(be_u32, kCharaBaseStatTable, 0x82DC9B44);
// g_charaClassMaxRank. 16, or 99 when bdLoadFixedGameData reads the newTables
// data set.
REX_GUEST_GLOBAL(be_u32, kCharaClassMaxRank, 0x8276FCB4);
REX_GUEST_GLOBAL(be_i32, kShadowLightType, 0x82774168);  // g_shadowLightType
REX_GUEST_GLOBAL(be_u32, kD3DDevice, 0x827A84D4);        // g_pD3DDevice
} // namespace addr

namespace {

// Effect types are carried as raw numbers rather than an enum: the set comes
// from the dev comments in the shipped data tables rather than from engine
// code, so it is advisory and open-ended. effect_names.h labels them.
//
// Type 11 is the one known contradiction. Player__ApplyPassiveEffect handles it
// as a structural type the recompute consumes, Player__RecalcParams adds its
// value to a non-active class's skill slot count, and the SkEf comment names a
// paralysis barrier. A barrier that widens the slot count fits all three, but
// that is unconfirmed in-engine.
//
// An element of CharaBattleParams_t::passiveEffects, rebuilt from the equipped
// skills on every Player__RecalcParams.
struct CharaPassiveEffect_t {
  /* 0x00 */ be_u32 type;
  /* 0x04 */ be_u32 value;
};
static_assert(sizeof(CharaPassiveEffect_t) == 0x08);

// An element of CharaBattleParams_t::timedEffects. Chara_SetTimedEffect erases
// any entry of the same type before pushing a replacement, so type is a key.
// The third word is written from that function's third argument and its
// meaning is not yet confirmed, so it is not named a turn count.
struct CharaTimedEffect_t {
  /* 0x00 */ be_u32 type;
  /* 0x04 */ be_u32 value;
  /* 0x08 */ be_u32 extra;
};
static_assert(sizeof(CharaTimedEffect_t) == 0x0C);

// Chara + 0x16FC. What battle math reads and equipment feeds: the resistances,
// the derived stats, live HP/MP and the status word. Player__RecalcParams
// takes its address as its second argument, and bdEventFindEntry searches
// the effect vector at its tail.
struct CharaBattleParams_t {
  /* 0x00 */ u8 _pad00[0x20];
  /* 0x20 */ i8 statusResist[kCharaResistCount]; // by CharaResist
  /* 0x2B */ u8 _pad2B[0x01];
  /* 0x2C */ be_u16 elementDefense[kCharaElementCount]; // by CharaElement
  /* 0x36 */ u8 _pad36[0x02];
  /* 0x38 */ be_u32 attack;
  /* 0x3C */ be_u32 defense;
  /* 0x40 */ be_u32 hitRate;
  /* 0x44 */ u8 _pad44[0x04];
  /* 0x48 */ be_u32 magicAttack;
  /* 0x4C */ be_u32 magicDefense;
  /* 0x50 */ u8 _pad50[0x04];
  /* 0x54 */ be_u32 agility;
  /* 0x58 */ u8 _pad58[0x07];
  /* 0x5F */ u8 slowResist;
  /* 0x60 */ u8 stopResist;
  /* 0x61 */ u8 _pad61[0x01];
  /* 0x62 */ be_u16 lightDefense;
  /* 0x64 */ be_u16 darkDefense;
  /* 0x66 */ u8 _pad66[0x06];
  /* 0x6C */ be_u32 curHP;
  /* 0x70 */ be_u32 curMP;
  /* 0x74 */ u8 _pad74[0x10];
  /* 0x84 */ be_u32 paralyzeTurns;
  /* 0x88 */ be_u32 stunTurns;
  /* 0x8C */ u8 _pad8C[0x0C];
  /* 0x98 */ be_u32 statusFlags; // CharaStatus bits
  /* 0x9C */ u8 _pad9C[0x14];
  /* 0xB0 */ be_u32 maxHP;
  /* 0xB4 */ be_u32 maxMP;
  /* 0xB8 */ u8 _padB8[0x18];
  /* 0xD0 */ rex::kernel::GuestStdVector<
      CharaTimedEffect_t, rex::kernel::GuestStdVectorLayout::kWithAllocator>
      timedEffects;
  /* 0xE0 */ rex::kernel::GuestStdVector<
      CharaPassiveEffect_t, rex::kernel::GuestStdVectorLayout::kWithAllocator>
      passiveEffects;
};
static_assert(sizeof(CharaBattleParams_t) == 0xF0);
static_assert(offsetof(CharaBattleParams_t, statusResist) == 0x20);
static_assert(offsetof(CharaBattleParams_t, elementDefense) == 0x2C);
static_assert(offsetof(CharaBattleParams_t, attack) == 0x38);
static_assert(offsetof(CharaBattleParams_t, agility) == 0x54);
static_assert(offsetof(CharaBattleParams_t, curHP) == 0x6C);
static_assert(offsetof(CharaBattleParams_t, curMP) == 0x70);
static_assert(offsetof(CharaBattleParams_t, statusFlags) == 0x98);
static_assert(offsetof(CharaBattleParams_t, maxHP) == 0xB0);
static_assert(offsetof(CharaBattleParams_t, maxMP) == 0xB4);
static_assert(offsetof(CharaBattleParams_t, paralyzeTurns) == 0x84);
static_assert(offsetof(CharaBattleParams_t, stunTurns) == 0x88);
static_assert(offsetof(CharaBattleParams_t, timedEffects) == 0xD0);
static_assert(offsetof(CharaBattleParams_t, passiveEffects) == 0xE0);

// The block at Chara+0x1AF0 and each of the nine records in
// PlayerChara_t::classes are the same type: Chara_CopyStatBlock copies one
// onto the other field for field. The player body spends on level and exp the
// two words a class record spends on rank and sp.
struct CharaStatBlock_t {
  /* 0x000 */ be_u16 stats[kCharaBlockStatCount];
  /* 0x00A */ u8 _pad00A[0x06];
  /* 0x010 */ be_u32 rank; // level, on the player body
  /* 0x014 */ be_u32 sp;   // exp, on the player body
  /* 0x018 */ be_u32 extraBonus;
  /* 0x01C */ be_u16 stats2[kCharaBlockStatCount];
  /* 0x026 */ u8 _pad026[0x02];
  /* 0x028 */ be_u32 equipment[kCharaEquipCount];
  /* 0x044 */ be_u32 equipCount;
  /* 0x048 */ u8 _pad048[0x1C];
  /* 0x064 */ CharaSkillSlot_t slots[kCharaSkillSlotCount];
  /* 0x154 */ be_u32 slotCount;
  /* 0x158 */ u8 resistBonus[kCharaResistCount];
  /* 0x163 */ u8 _pad163[0x05];
};
static_assert(sizeof(CharaStatBlock_t) == 0x168);
static_assert(offsetof(CharaStatBlock_t, rank) == 0x010);
static_assert(offsetof(CharaStatBlock_t, sp) == 0x014);
static_assert(offsetof(CharaStatBlock_t, equipment) == 0x028);
static_assert(offsetof(CharaStatBlock_t, equipCount) == 0x044);
static_assert(offsetof(CharaStatBlock_t, slots) == 0x064);
static_assert(offsetof(CharaStatBlock_t, slotCount) == 0x154);
static_assert(offsetof(CharaStatBlock_t, resistBonus) == 0x158);

// One of the nine job records in PlayerChara_t::classes.
using CharaClassRecord_t = CharaStatBlock_t;
static_assert(sizeof(CharaClassRecord_t) == 0x168);
static_assert(offsetof(CharaClassRecord_t, rank) == 0x10);
static_assert(offsetof(CharaClassRecord_t, sp) == 0x14);

// The head of the table g_pCharaBaseStatTable points at.
struct CharaBaseStatTable_t {
  /* 0x00 */ be_u32 maxLevel;
};
static_assert(offsetof(CharaBaseStatTable_t, maxLevel) == 0x00);

constexpr u32 kCharaAmbientChannels = 3;

// The model every Chara embeds at +0x08. A standalone is_view_toon_object is a
// CharaVO with no Chara around it.
struct CharaVO_t {
  /* 0x0000 */ VisualObject_t base;
  /* 0x1228 */ u8 unk_0x1228[0x1594 - 0x1228];
  // Set for a model with a mirror material. CharaVO__BindConstantsAndTexture
  // then binds the mirror component at +0x1344, and that bind writes PS
  // c50..c52 too.
  /* 0x1594 */ be_u32 mirror;
  /* 0x1598 */ u8 unk_0x1598[0x159C - 0x1598];
};
static_assert(offsetof(CharaVO_t, base) == 0x0000);
static_assert(offsetof(CharaVO_t, mirror) == 0x1594);
static_assert(sizeof(CharaVO_t) == 0x159C);

constexpr u32 kCharaVOOffset = 0x08;

// Task + 0x70. The vtable'd character object Chara__ctor builds,
// shared by party members and enemies: CharaVO carries the model and world
// transform, params the combat state. Everything past it belongs to whichever
// body extends this base.
struct Chara_t {
  /* 0x0000 */ be_u32 vtable;
  /* 0x0004 */ u8 _pad0004[0x0B50]; // CharaVO +0x08, ChrPresetAnim +0x15A4
  /* 0x0B54 */ be_f32 ambient[kCharaAmbientChannels];
  /* 0x0B60 */ u8 _pad0B60[0x70];
  /* 0x0BD0 */ be_f32 alpha;
  /* 0x0BD4 */ u8 _pad0BD4[0x10];
  /* 0x0BE4 */ be_u32 alphaDirty;
  /* 0x0BE8 */ u8 _pad0BE8[0x9F0];
  /* 0x15D8 */ be_f32 position[3];
  /* 0x15E4 */ be_f32 rotation[3];
  /* 0x15F0 */ u8 _pad15F0[0xCC];
  // Position in the marching order, and the camp formation grid's only storage:
  // the Rank screen derives row from partyOrder / activeCount and column from
  // 4 - partyOrder % activeCount. Never renumber it flat.
  /* 0x16BC */ be_u32 partyOrder;
  /* 0x16C0 */ u8 _pad16C0[0x3C];
  /* 0x16FC */ CharaBattleParams_t params;
  /* 0x17EC */ u8 _pad17EC[0x34];
  /* 0x1820 */ be_u32 kind; // Chara__ctor's first argument
  /* 0x1824 */ be_u32
      slotId; // 10/20/30/40/50, the engine spells pc%02d from slotId/10
  /* 0x1828 */ u8 _pad1828[0x2C8];
};
static_assert(sizeof(Chara_t) == 0x1AF0);
static_assert(offsetof(Chara_t, ambient) == 0x0B54);
static_assert(offsetof(Chara_t, alpha) == 0x0BD0);
static_assert(offsetof(Chara_t, alphaDirty) == 0x0BE4);
static_assert(offsetof(Chara_t, position) == 0x15D8);
static_assert(offsetof(Chara_t, rotation) == 0x15E4);
static_assert(offsetof(Chara_t, partyOrder) == 0x16BC);
static_assert(offsetof(Chara_t, params) == 0x16FC);
static_assert(offsetof(Chara_t, kind) == 0x1820);
static_assert(offsetof(Chara_t, slotId) == 0x1824);

// Chara extended for a party member.
struct PlayerChara_t {
  /* 0x0000 */ Chara_t base;
  /* 0x1AF0 */ be_u16 baseStats[kCharaBlockStatCount];
  /* 0x1AFA */ u8 _pad1AFA[0x06];
  /* 0x1B00 */ be_u32 level;
  /* 0x1B04 */ be_u32 exp;
  /* 0x1B08 */ u8 _pad1B08[0x10];
  /* 0x1B18 */ be_u32
      equipment[kCharaEquipCount]; // item ids, equipCount of them live
  /* 0x1B34 */ be_u32
      equipCount; // Player__RecalcParams sets 4 or 5, load clamps to 7
  /* 0x1B38 */ be_u32 unlockedClasses;    // ClassBit(CharaClass)
  /* 0x1B3C */ be_u32 classGate;          // gates the class recompute
  /* 0x1B40 */ be_u32 activeClass;        // CharaClass
  /* 0x1B44 */ be_u32 activeClassLatched; // copy Player__RecalcParams stamps
  /* 0x1B48 */ u8 _pad1B48[0x10];
  /* 0x1B58 */ CharaClassRecord_t classes[kCharaClassCount];
  /* 0x2800 */ be_u32 permanentBonus[kPermanentBonusCount];
  /* 0x281C */ u8 _pad281C[0x0C];
};
static_assert(sizeof(PlayerChara_t) == 0x2828);
static_assert(offsetof(PlayerChara_t, baseStats) == 0x1AF0);
static_assert(offsetof(PlayerChara_t, level) == 0x1B00);
static_assert(offsetof(PlayerChara_t, exp) == 0x1B04);
static_assert(offsetof(PlayerChara_t, equipment) == 0x1B18);
static_assert(offsetof(PlayerChara_t, equipCount) == 0x1B34);
static_assert(offsetof(PlayerChara_t, unlockedClasses) == 0x1B38);
static_assert(offsetof(PlayerChara_t, classGate) == 0x1B3C);
static_assert(offsetof(PlayerChara_t, activeClass) == 0x1B40);
static_assert(offsetof(PlayerChara_t, classes) == 0x1B58);
static_assert(offsetof(PlayerChara_t, permanentBonus) == 0x2800);

// One ability a class grants. Chara_FindClassSkill finds a class entry by
// classId then scans its skills for a rank. The camp Skill screen orders rows
// by index and shows name and desc as they are, both wide strings.
struct CharaSkillDef_t {
  /* 0x00 */ be_u32 rank;
  /* 0x04 */ be_u32 index;
  /* 0x08 */ be_u32 code;
  /* 0x0C */ be_u32 param;
  /* 0x10 */ be_u32 name;
  /* 0x14 */ be_u32 desc;
};
static_assert(sizeof(CharaSkillDef_t) == 0x18);
static_assert(offsetof(CharaSkillDef_t, index) == 0x04);
static_assert(offsetof(CharaSkillDef_t, code) == 0x08);
static_assert(offsetof(CharaSkillDef_t, param) == 0x0C);
static_assert(offsetof(CharaSkillDef_t, name) == 0x10);
static_assert(offsetof(CharaSkillDef_t, desc) == 0x14);

constexpr u32 kClassSkillCount = 15;
constexpr u32 kClassInnateCount = 3;
constexpr u32 kClassAbilityCount = kClassSkillCount + kClassInnateCount;

// One entry of the table g_pCharaClassTable points at.
struct CharaClassTableEntry_t {
  /* 0x000 */ u8 _pad000[0x10];
  /* 0x010 */ be_u32 classId;
  /* 0x014 */ be_i16 strength;
  /* 0x016 */ be_i16 agility;
  /* 0x018 */ be_i16 intellect;
  /* 0x01A */ be_i16 wisdom;
  /* 0x01C */ be_i16 vitality;
  /* 0x01E */ u8 _pad01E[0x0E];
  /* 0x02C */ be_i32 evade;
  /* 0x030 */ u8 _pad030[0x0C];
  /* 0x03C */ be_u32 name;
  /* 0x040 */ u8 _pad040[0x10];
  /* 0x050 */ CharaSkillDef_t skills[kClassSkillCount];
  /* 0x1B8 */ CharaSkillDef_t innate[kClassInnateCount];
  /* 0x200 */ u8 _pad200[0x30];
};
static_assert(sizeof(CharaClassTableEntry_t) == 0x230);
static_assert(offsetof(CharaClassTableEntry_t, classId) == 0x010);
static_assert(offsetof(CharaClassTableEntry_t, strength) == 0x014);
static_assert(offsetof(CharaClassTableEntry_t, vitality) == 0x01C);
static_assert(offsetof(CharaClassTableEntry_t, evade) == 0x02C);
static_assert(offsetof(CharaClassTableEntry_t, name) == 0x03C);
static_assert(offsetof(CharaClassTableEntry_t, skills) == 0x050);
static_assert(offsetof(CharaClassTableEntry_t, innate) == 0x1B8);

constexpr u32 kClassNameCap = 64;
constexpr u32 kAbilityNameCap = 64;
constexpr u32 kAbilityDescCap = 256;

constexpr std::array<MirrorField, 7> kAbilityFields{{
    {"rank", offsetof(CharaSkillDef_t, rank), MirrorKind::kU32},
    {"index", offsetof(CharaSkillDef_t, index), MirrorKind::kU32},
    {"ability", offsetof(CharaSkillDef_t, code), MirrorKind::kLabel, 1, 0,
     nullptr, &Chara::AbilityKeyword},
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

// A ceiling on a vector walk. A larger count means the pointer triple was read
// while the engine was reallocating, not that a character has that many
// effects.
constexpr u32 kEffectWalkCap = 256;

Chara::EffectEntry ToEntry(const CharaPassiveEffect_t &e) {
  return {e.type, e.value, 0};
}

Chara::EffectEntry ToEntry(const CharaTimedEffect_t &e) {
  return {e.type, e.value, e.extra};
}

template <class T>
std::vector<Chara::EffectEntry>
ReadEffects(const rex::kernel::GuestStdVector<
            T, rex::kernel::GuestStdVectorLayout::kWithAllocator> &vec) {
  std::vector<Chara::EffectEntry> out;
  const auto view = mem::view();
  if (!view || !vec.first.GetAddress())
    return out;
  const u32 n = std::min<u32>(static_cast<u32>(vec.size()), kEffectWalkCap);
  out.reserve(n);
  for (u32 i = 0; i < n; ++i) {
    const T *effect = vec.TryAt(i, *view);
    out.push_back(ToEntry(effect ? *effect : T{}));
  }
  return out;
}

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
};

std::vector<AddedAbility> g_addedAbilities;
std::map<std::string, u32> g_abilityText;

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
  const auto kept = g_abilityText.find(text);
  if (kept != g_abilityText.end() &&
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
  g_abilityText[text] = fresh;
  return fresh;
}

bool IsWritten(const AddedAbility &added) {
  const u32 table = mem::global_load(addr::kCharaClassTable);
  const u32 size =
      kCharaClassCount * static_cast<u32>(sizeof(CharaClassTableEntry_t));
  if (!table || added.row < table || added.row >= table + size)
    return false;
  const auto *def = mem::try_at<const CharaSkillDef_t>(added.row);
  return def && static_cast<u32>(def->rank) == added.definition.rank &&
         static_cast<u32>(def->code) == added.definition.code &&
         static_cast<u32>(def->param) == added.definition.param;
}

// Empty when the row is written, or when the class table is not built yet
// and the row waits for it.
std::optional<std::string> WriteAbility(AddedAbility &added) {
  if (IsWritten(added))
    return std::nullopt;
  added.row = 0;
  if (!mem::global_load(addr::kCharaClassTable))
    return std::nullopt;

  const AbilityDefinition &d = added.definition;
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
  added.stock = def;
  added.row = entryAddress +
              static_cast<u32>(offsetof(CharaClassTableEntry_t, skills)) +
              unused * static_cast<u32>(sizeof(CharaSkillDef_t));
  def.rank = d.rank;
  def.code = d.code;
  def.param = d.param;
  def.name = name;
  def.desc = desc;
  REXBD_DEBUG("lua [{}] ability '{}' written to class {} at rank {}, row {}",
              added.owner, d.name, d.classId, d.rank, unused);
  return std::nullopt;
}

void RestoreRow(const AddedAbility &added) {
  if (!IsWritten(added))
    return;
  if (auto *def = mem::try_at<CharaSkillDef_t>(added.row))
    *def = added.stock;
}

void WriteAddedAbilities() {
  std::erase_if(g_addedAbilities, [](AddedAbility &added) {
    const std::optional<std::string> refused = WriteAbility(added);
    if (refused)
      REXBD_WARN("lua [{}] ability '{}' was dropped: {}", added.owner,
                 added.definition.name, *refused);
    return refused.has_value();
  });
}

std::map<u32, std::vector<Player::SkillGrant>> g_skillGrants; // by slot id

u32 ParamsOf(u32 chara) {
  return chara + static_cast<u32>(offsetof(Chara_t, params));
}

void ApplySkillGrants(u32 chara, u32 paramsAddress) {
  const Chara who(chara);
  const auto it = g_skillGrants.find(who.SlotId());
  if (it == g_skillGrants.end() || it->second.empty() || who.IsEnemy())
    return;
  const auto *params = mem::try_at<const CharaBattleParams_t>(paramsAddress);
  if (!params)
    return;
  const std::vector<Chara::EffectEntry> passives =
      ReadEffects(params->passiveEffects);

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

std::unordered_set<u32> g_destroyedCharas;

// Written by the engine thread as Charas come and go, read by the render
// thread.
std::mutex g_liveCharasMutex;
std::unordered_set<u32> g_liveCharas;

// bdCameraRender turns a model with this render pass into toon technique 1, or
// mirror technique 11, on every draw.
constexpr i32 kRenderPassChara = 12;
// bd_ssscatter_ps. The prepass draws only objects with this technique.
constexpr i32 kTechniqueSsScatter = 12;
// bdRenderViewSubmit selects shader column 1 for this light type, and the
// scattering technique has no column 1.
constexpr i32 kShadowLightTypeColumnOne = 2;

constexpr u32 kSsScatterConstantReg = 50;
constexpr u32 kSsScatterConstantCount = 3;
// m_Pending PS bits of register groups 12 (c48..c51) and 13 (c52..c55).
constexpr u64 kSsScatterConstantMask =
    (1ull << (63 - kSsScatterConstantReg / 4)) |
    (1ull << (63 - (kSsScatterConstantReg + kSsScatterConstantCount - 1) / 4));
constexpr u32 kSsScatterSampler = 12;
// The pending mask mcl__ssscattering_object__BindConstantsAndTexture passes
// with sampler 12.
constexpr u64 kSsScatterSamplerMask = 0x80000000ull;

// Render thread only.
u32 g_ssScatterConstants = 0;

u32 g_npcSource = 0;

bool SsScatterPass() {
  const auto mode =
      static_cast<CameraRenderMode>(mem::global_load(addr::kCameraRenderMode));
  return mode == CameraRenderMode::kMain ||
         mode == CameraRenderMode::kSsScatterPrepass;
}

bool DrawsWithSsScatter(u32 visualObject) {
  if (!cvars::SsScatterTable::Get().chara.Get() || !SsScatterPass())
    return false;
  if (mem::global_load(addr::kShadowLightType) == kShadowLightTypeColumnOne)
    return false;
  if (Game::Get().BattleCameraTask())
    return false;
  const auto *object = mem::try_at<const VisualObject_t>(visualObject);
  if (!object || i32(object->renderPass) != kRenderPassChara)
    return false;
  const Chara chara = Chara::FromVisualObject(visualObject);
  if (!chara || chara.IsEnemy())
    return false;
  const auto *vo = mem::try_at<const CharaVO_t>(visualObject);
  return vo && u32(vo->mirror) == 0;
}

// The binds mcl__ssscattering_object__BindConstantsAndTexture makes, with the
// values from the bd.ssscatter settings.
void BindSsScatter() {
  if (!g_ssScatterConstants)
    g_ssScatterConstants = gpu::HostHeap::Get().AllocGuest(
        kSsScatterConstantCount * 4 * sizeof(f32), 16);
  auto *constants = mem::try_at<be_f32>(g_ssScatterConstants);
  const u32 device = mem::global_load(addr::kD3DDevice);
  if (!constants || !device)
    return;
  const auto &s = cvars::SsScatterTable::Get();
  const f64 values[kSsScatterConstantCount * 4] = {
      s.tex_marge_k.Get(),
      static_cast<f64>(s.reflect_mode.Get()),
      s.reflect_k.Get(),
      s.light_pow_k.Get(),
      s.dif_r.Get(),
      s.dif_g.Get(),
      s.dif_b.Get(),
      s.depth_k.Get(),
      s.amb_r.Get(),
      s.amb_g.Get(),
      s.amb_b.Get(),
      s.depth_pow.Get(),
  };
  for (u32 i = 0; i < std::size(values); ++i)
    constants[i] = static_cast<f32>(values[i]);
  DeviceSetPixelShaderConstantFN(device, kSsScatterConstantReg,
                                 g_ssScatterConstants, kSsScatterConstantCount,
                                 kSsScatterConstantMask);
  const auto *info =
      mem::try_at<const ShadowMapInfo_t>(addr::kProjectorMapInfos);
  DeviceSetTexture(device, kSsScatterSampler, info ? u32(info->texture2) : 0u,
                   kSsScatterSamplerMask);
}

} // namespace

Chara Chara::FromParams(u32 paramsAddress) {
  return paramsAddress ? Chara(paramsAddress - offsetof(Chara_t, params))
                       : Chara();
}

u32 Chara::ParamsAddress() const {
  return Address() ? ParamsOf(Address()) : 0;
}

Chara Chara::FromVisualObject(u32 visualObject) {
  if (visualObject < kCharaVOOffset)
    return Chara();
  const u32 chara = visualObject - kCharaVOOffset;
  std::lock_guard<std::mutex> lock(g_liveCharasMutex);
  return g_liveCharas.contains(chara) ? Chara(chara) : Chara();
}

std::optional<Chara::ClassSkill> Chara::FindClassSkill(CharaClass c,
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

const MirrorCollection &Chara::ClassTable() { return kClassTable; }

std::span<const LuaField> Chara::AbilityFields() {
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

std::span<const LuaStruct> Chara::Structs() {
  static const std::array<LuaStruct, 1> structs{{
      {.name = "AbilityDefinition",
       .text = "The table db.ability:Add takes. The ability fills a free "
               "rank of its class.",
       .fields = AbilityFields()},
  }};
  return structs;
}
const MirrorCollection &Chara::AbilityTable() { return kAbilityTable; }

u32 Chara::AbilityCode(std::string_view keyword) {
  for (const EnumEntry &entry : kAbilityEntries)
    if (MirrorCollection::SameText(entry.name, keyword))
      return entry.value;
  return 0;
}

std::string Chara::AbilityKeyword(u32 code) {
  const EnumEntry *entry = kAbilityCodeSet.Holding(code);
  return entry ? std::string(entry->name) : std::string();
}

std::optional<AbilityRefusal>
Chara::AddAbility(std::string_view owner,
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
  for (const AddedAbility &added : g_addedAbilities)
    if (same(added))
      RestoreRow(added);
  std::erase_if(g_addedAbilities, same);

  std::string_view className = "?";
  for (const EnumEntry &entry : kClassEntries)
    if (entry.value == d.classId)
      className = entry.name;
  constexpr size_t kLast = std::numeric_limits<size_t>::max();
  bool displaced = false;
  for (const AddedAbility &added : g_addedAbilities) {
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
    for (const AddedAbility &added : g_addedAbilities)
      if (held(added)) {
        RestoreRow(added);
        REXBD_WARN("lua [{}] ability {} takes {} rank {} from {}, '{}' is "
                   "higher in the Mods list",
                   owner, d.row.Text(), className, d.rank,
                   added.definition.row.Text(), owner);
      }
    std::erase_if(g_addedAbilities, held);
  }

  AddedAbility added{std::string(owner), d};
  if (std::optional<std::string> refused = WriteAbility(added))
    return refuse(std::move(*refused));
  g_addedAbilities.push_back(std::move(added));
  return std::nullopt;
}

void Chara::RemoveAbilitiesGranting(std::string_view owner, u32 skill) {
  const auto granting = [owner, skill](const AddedAbility &added) {
    return added.owner == owner && added.definition.code == kAbilityAddSkill &&
           added.definition.param == skill;
  };
  for (const AddedAbility &added : g_addedAbilities)
    if (granting(added)) {
      REXBD_ERROR("lua [{}] ability '{}' removed, it grants skill {} which "
                  "was refused",
                  owner, added.definition.name, skill);
      RestoreRow(added);
    }
  std::erase_if(g_addedAbilities, granting);
}

void Chara::Init() {
  Events::Subscribe<PreModUnloaded>([](const PreModUnloaded &e) {
    RemoveAbilitiesOf(e.owner ? *e.owner : e.folder);
  });
}

void Chara::ResetHostState() {
  g_addedAbilities.clear();
  g_abilityText.clear();
  g_skillGrants.clear();
  g_destroyedCharas.clear();
  {
    std::lock_guard<std::mutex> lock(g_liveCharasMutex);
    g_liveCharas.clear();
  }
  g_ssScatterConstants = 0;
  g_npcSource = 0;
}

void Chara::RemoveAbilitiesOf(std::string_view owner) {
  const auto owned = [owner](const AddedAbility &added) {
    return added.owner == owner;
  };
  for (const AddedAbility &added : g_addedAbilities)
    if (owned(added))
      RestoreRow(added);
  std::erase_if(g_addedAbilities, owned);
}

MirrorRecord Chara::Ability(u32 classId, u32 rank) {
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

MirrorRecord Chara::Ability(const ModRowKey &row) {
  const std::optional<std::pair<u32, u32>> place = AddedAbilityPlace(row);
  return place ? Ability(place->first, place->second) : MirrorRecord{};
}

const ModRowKey *Chara::AddedAbilityAt(u32 classId, u32 rank) {
  for (const AddedAbility &added : g_addedAbilities)
    if (added.definition.classId == classId && added.definition.rank == rank)
      return &added.definition.row;
  return nullptr;
}

std::optional<std::pair<u32, u32>>
Chara::AddedAbilityPlace(const ModRowKey &row) {
  for (const AddedAbility &added : g_addedAbilities)
    if (added.definition.row == row)
      return std::pair{added.definition.classId, added.definition.rank};
  return std::nullopt;
}

std::optional<u32> Chara::AbilityClass(const MirrorRecord &record) {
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

const ModRowKey *Chara::AbilityRow(const MirrorRecord &record) {
  const u32 address = record.Address();
  if (!address)
    return nullptr;
  for (const AddedAbility &added : g_addedAbilities)
    if (added.row == address)
      return &added.definition.row;
  return nullptr;
}

u32 Chara::FreeParam(std::string_view owner, u32 classId, u32 rank, u32 code) {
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
  for (const AddedAbility &added : g_addedAbilities) {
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

u32 Chara::Kind() const {
  const auto *self = Self<Chara_t>();
  return self ? static_cast<u32>(self->kind) : 0;
}

bool Chara::IsEnemy() const { return Kind() == kCharaKindEnemy; }

u32 Chara::SlotId() const {
  const auto *self = Self<Chara_t>();
  return self ? static_cast<u32>(self->slotId) : 0;
}

u32 Chara::SlotIndex() const {
  const u32 slot = SlotId();
  return slot >= kSlotIdStep ? slot / kSlotIdStep - 1 : 0;
}

u32 Chara::PartyOrder() const {
  const auto *self = Self<Chara_t>();
  return self ? static_cast<u32>(self->partyOrder) : 0;
}

u32 Chara::HP() const {
  const auto *self = Self<Chara_t>();
  return self ? static_cast<u32>(self->params.curHP) : 0;
}

u32 Chara::MaxHP() const {
  const auto *self = Self<Chara_t>();
  return self ? static_cast<u32>(self->params.maxHP) : 0;
}

u32 Chara::MP() const {
  const auto *self = Self<Chara_t>();
  return self ? static_cast<u32>(self->params.curMP) : 0;
}

u32 Chara::MaxMP() const {
  const auto *self = Self<Chara_t>();
  return self ? static_cast<u32>(self->params.maxMP) : 0;
}

bool Chara::IsAlive() const { return HP() > 0; }

bool Chara::SetHP(u32 v) {
  auto *self = Self<Chara_t>();
  if (!self)
    return false;
  const u32 max = self->params.maxHP;
  self->params.curHP = max > 0 ? std::min(v, max) : v;
  return true;
}

bool Chara::SetMP(u32 v) {
  auto *self = Self<Chara_t>();
  if (!self)
    return false;
  const u32 max = self->params.maxMP;
  self->params.curMP = max > 0 ? std::min(v, max) : v;
  return true;
}

CharaStats Chara::Stats() const {
  const auto *self = Self<Chara_t>();
  if (!self)
    return {};
  const CharaBattleParams_t &params = self->params;
  return {
      params.attack,
      params.defense,
      params.hitRate,
      params.magicAttack,
      params.magicDefense,
      params.agility,
  };
}

u32 Chara::StatusFlags() const {
  const auto *self = Self<Chara_t>();
  return self ? static_cast<u32>(self->params.statusFlags) : 0;
}

bool Chara::HasStatus(CharaStatus bit) const {
  const auto status = static_cast<CharaStatus>(StatusFlags());
  return rex::HasFlags(status, bit);
}

i32 Chara::StatusResist(CharaResist which) const {
  const u32 i = static_cast<u32>(which);
  if (i >= kCharaResistCount)
    return 0;
  const auto *self = Self<Chara_t>();
  return self ? static_cast<i32>(self->params.statusResist[i]) : 0;
}

i32 Chara::StatusResist(CharaStatus status) const {
  switch (status) {
  case CharaStatus::kSleep:
    return StatusResist(CharaResist::kSleep);
  case CharaStatus::kDizzy:
    return StatusResist(CharaResist::kDizzy);
  case CharaStatus::kPanic:
    return StatusResist(CharaResist::kPanic);
  case CharaStatus::kParalyze:
    return StatusResist(CharaResist::kParalyze);
  case CharaStatus::kStun:
    return StatusResist(CharaResist::kStun);
  case CharaStatus::kPoison:
    return StatusResist(CharaResist::kPoison);
  case CharaStatus::kKelolon:
    return StatusResist(CharaResist::kKelolon);
  case CharaStatus::kStink:
    return StatusResist(CharaResist::kStink);
  case CharaStatus::kPetrify:
    return StatusResist(CharaResist::kPetrify);
  case CharaStatus::kKnockedOut:
    return StatusResist(CharaResist::kInstantDeath);
  case CharaStatus::kUnknown20:
    return 0;
  }
  return 0;
}

u32 Chara::ElementDefense(CharaElement which) const {
  const u32 i = static_cast<u32>(which);
  if (i >= kCharaElementCount)
    return 0;
  const auto *self = Self<Chara_t>();
  return self ? static_cast<u32>(self->params.elementDefense[i]) : 0;
}

std::vector<Chara::EffectEntry> Chara::PassiveEffects() const {
  const Chara_t *self = Self<Chara_t>();
  return self ? ReadEffects(self->params.passiveEffects)
              : std::vector<EffectEntry>{};
}

std::vector<Chara::EffectEntry> Chara::TimedEffects() const {
  const Chara_t *self = Self<Chara_t>();
  return self ? ReadEffects(self->params.timedEffects)
              : std::vector<EffectEntry>{};
}

i32 Chara::ElementResist(u32 elementBit) const {
  const auto *self = Self<Chara_t>();
  if (!self)
    return 0;
  const CharaBattleParams_t &params = self->params;
  u16 stored = 0;
  switch (elementBit) {
  case 0:
    stored = params.elementDefense[static_cast<u32>(CharaElement::kGeneral)];
    break;
  case 1:
    stored = params.elementDefense[static_cast<u32>(CharaElement::kFire)];
    break;
  case 2:
    stored = params.elementDefense[static_cast<u32>(CharaElement::kWater)];
    break;
  case 3:
    stored = params.elementDefense[static_cast<u32>(CharaElement::kWind)];
    break;
  case 4:
    stored = params.elementDefense[static_cast<u32>(CharaElement::kEarth)];
    break;
  case 5:
    stored = params.lightDefense;
    break;
  case 6:
    stored = params.darkDefense;
    break;
  default:
    return 0;
  }
  return static_cast<i16>(stored);
}

u32 Chara::ParalyzeTurns() const {
  const auto *self = Self<Chara_t>();
  return self ? static_cast<u32>(self->params.paralyzeTurns) : 0;
}

u32 Chara::StunTurns() const {
  const auto *self = Self<Chara_t>();
  return self ? static_cast<u32>(self->params.stunTurns) : 0;
}

Vec3 Chara::Position() const {
  Vec3 v{};
  const auto *self = Self<Chara_t>();
  if (!self)
    return v;
  for (u32 i = 0; i < v.size(); ++i)
    v[i] = self->position[i];
  return v;
}

Vec3 Chara::Rotation() const {
  Vec3 v{};
  const auto *self = Self<Chara_t>();
  if (!self)
    return v;
  for (u32 i = 0; i < v.size(); ++i)
    v[i] = self->rotation[i];
  return v;
}

f32 Chara::Ambient(u32 channel) const {
  if (channel >= kCharaAmbientChannels)
    return 0.0f;
  const auto *self = Self<Chara_t>();
  return self ? static_cast<f32>(self->ambient[channel]) : 0.0f;
}

bool Chara::SetAmbient(u32 channel, f32 v) {
  if (channel >= kCharaAmbientChannels)
    return false;
  auto *self = Self<Chara_t>();
  if (!self)
    return false;
  self->ambient[channel] = v;
  return true;
}

f32 Chara::Alpha() const {
  const auto *self = Self<Chara_t>();
  return self ? static_cast<f32>(self->alpha) : 0.0f;
}

bool Chara::SetAlpha(f32 v) {
  auto *self = Self<Chara_t>();
  if (!self)
    return false;
  self->alpha = v;
  return true;
}

u32 Chara::AlphaDirty() const {
  const auto *self = Self<Chara_t>();
  return self ? static_cast<u32>(self->alphaDirty) : 0;
}

bool Chara::SetAlphaDirty(u32 v) {
  auto *self = Self<Chara_t>();
  if (!self)
    return false;
  self->alphaDirty = v;
  return true;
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

bool Player::CanLead() const { return !HasStatus(CharaStatus::kPetrify); }

SkillGrantResult Player::AddSkill(u32 skill, std::string_view owner) {
  if (!Self<PlayerChara_t>() || skill == 0)
    return SkillGrantResult::kNoMember;
  GameTables &tables = GameTables::Get();
  if (!tables.SkillDefined(skill))
    return SkillGrantResult::kUndefined;
  if (tables.TableBuilt() && tables.SkillRecord(skill) == 0)
    return SkillGrantResult::kNotInTable;
  std::vector<SkillGrant> &grants = g_skillGrants[SlotId()];
  const bool granted =
      std::any_of(grants.begin(), grants.end(),
                  [skill](const SkillGrant &g) { return g.skill == skill; });
  if (!granted)
    grants.push_back({skill, std::string(owner)});
  ApplySkillGrants(Address(), ParamsOf(Address()));
  return SkillGrantResult::kGranted;
}

bool Player::RemoveSkill(u32 skill) {
  const auto it = g_skillGrants.find(SlotId());
  if (!Self<PlayerChara_t>() || it == g_skillGrants.end())
    return false;
  if (std::erase_if(it->second, [skill](const SkillGrant &g) {
        return g.skill == skill;
      }) == 0)
    return false;
  PlayerRecalcParams(Address(), ParamsOf(Address()));
  ApplySkillGrants(Address(), ParamsOf(Address()));
  return true;
}

void Player::Init() {
  Events::Subscribe<PreModUnloaded>([](const PreModUnloaded &e) {
    const std::string_view owner = e.owner ? *e.owner : e.folder;
    ModRowSwap::Get().Hold(owner);
    RemoveSkillsOf(owner);
  });
}

std::map<u32, std::vector<Player::SkillGrant>> Player::SkillGrants() {
  return g_skillGrants;
}

void Player::SetSkillGrants(
    std::map<u32, std::vector<Player::SkillGrant>> grants) {
  g_skillGrants = std::move(grants);
}

void Player::RemoveSkillsOf(std::string_view owner) {
  for (auto &[slot, grants] : g_skillGrants)
    std::erase_if(grants,
                  [owner](const SkillGrant &g) { return g.owner == owner; });
}

void Player::Recalc() {
  if (!Self<PlayerChara_t>())
    return;
  WriteAddedAbilities();
  PlayerRecalcParams(Address(), ParamsOf(Address()));
  ApplySkillGrants(Address(), ParamsOf(Address()));
}

namespace {

constexpr u32 kNpcPlacementOffset = 0x68;
constexpr u32 kNpcCharaOffset = 0x70;

constexpr u32 kNpcModelSpecial = 60900;

// The behavior the NpcTask update runs each tick.
enum class NpcState : u32 {
  Talk = 0,
  Idle = 1,
  Scripted = 2,
  SpecialModel = 3,
  Carried = 4,
  Paired = 5,
  Motion = 6,
};

enum class NpcWalkMode : u32 {
  None = 0,
  ToPoint = 1,
  AlongPath = 2,
  Turn = 3,
  Gone = 5,
};

struct NpcTask_t {
  /* 0x0000 */ u8 _pad0000[0x1898];
  /* 0x1898 */ be_u32 shown;
  /* 0x189C */ u8 _pad189C[0x19B8 - 0x189C];
  /* 0x19B8 */ be_f32 walkYaw;
  /* 0x19BC */ be_u32 walkMode;
  /* 0x19C0 */ be_u32 walkProgress;
  /* 0x19C4 */ u8 _pad19C4[0x19CC - 0x19C4];
  /* 0x19CC */ be_u32 walkPhase;
  /* 0x19D0 */ be_u32 walkActive;
  /* 0x19D4 */ u8 _pad19D4[0x19E0 - 0x19D4];
  /* 0x19E0 */ be_f32 walkSpeed;
  /* 0x19E4 */ u8 _pad19E4[0x1B68 - 0x19E4];
  /* 0x1B68 */ be_u32 entry;
  /* 0x1B6C */ u8 _pad1B6C[0x1B74 - 0x1B6C];
  /* 0x1B74 */ be_u32 model;
  /* 0x1B78 */ be_u32 moveMode;
  /* 0x1B7C */ be_u32 moveArea;
  /* 0x1B80 */ be_u32 routeCount;
  /* 0x1B84 */ u8 unk_0x1B84[0x1B88 - 0x1B84];
  /* 0x1B88 */ be_u32 npcManNext;
  /* 0x1B8C */ u8 unk_0x1B8C[0x1BA0 - 0x1B8C];
  /* 0x1BA0 */ be_u32 idleTargetHeld;
  /* 0x1BA4 */ u8 _pad1BA4[0x1BAC - 0x1BA4];
  /* 0x1BAC */ be_u32 state;
  /* 0x1BB0 */ be_u32 savedState;
  /* 0x1BB4 */ u8 _pad1BB4[0x1BCC - 0x1BB4];
  /* 0x1BCC */ be_f32 idleCenter[3];
  /* 0x1BD8 */ u8 unk_0x1BD8[0x1BE8 - 0x1BD8];
  /* 0x1BE8 */ be_u32 renderFlags;
  /* 0x1BEC */ u8 unk_0x1BEC[0x1BF0 - 0x1BEC];
  /* 0x1BF0 */ be_u32 pauseLevel;
  /* 0x1BF4 */ u8 unk_0x1BF4[0x1C28 - 0x1BF4];
  /* 0x1C28 */ be_u32 carrier;
  /* 0x1C2C */ u8 unk_0x1C2C[0x1C38 - 0x1C2C];
};
static_assert(offsetof(NpcTask_t, shown) == 0x1898);
static_assert(offsetof(NpcTask_t, walkYaw) == 0x19B8);
static_assert(offsetof(NpcTask_t, walkMode) == 0x19BC);
static_assert(offsetof(NpcTask_t, walkProgress) == 0x19C0);
static_assert(offsetof(NpcTask_t, walkPhase) == 0x19CC);
static_assert(offsetof(NpcTask_t, walkActive) == 0x19D0);
static_assert(offsetof(NpcTask_t, walkSpeed) == 0x19E0);
static_assert(offsetof(NpcTask_t, entry) == 0x1B68);
static_assert(offsetof(NpcTask_t, model) == 0x1B74);
static_assert(offsetof(NpcTask_t, moveMode) == 0x1B78);
static_assert(offsetof(NpcTask_t, moveArea) == 0x1B7C);
static_assert(offsetof(NpcTask_t, routeCount) == 0x1B80);
static_assert(offsetof(NpcTask_t, npcManNext) == 0x1B88);
static_assert(offsetof(NpcTask_t, idleTargetHeld) == 0x1BA0);
static_assert(offsetof(NpcTask_t, state) == 0x1BAC);
static_assert(offsetof(NpcTask_t, savedState) == 0x1BB0);
static_assert(offsetof(NpcTask_t, idleCenter) == 0x1BCC);
static_assert(offsetof(NpcTask_t, renderFlags) == 0x1BE8);
static_assert(offsetof(NpcTask_t, pauseLevel) == 0x1BF0);
static_assert(offsetof(NpcTask_t, carrier) == 0x1C28);
static_assert(sizeof(NpcTask_t) == 0x1C38);

struct NpcManTask_t {
  /* 0x00 */ u8 _pad00[0x70];
  /* 0x70 */ be_u32 firstNpc;
};
static_assert(offsetof(NpcManTask_t, firstNpc) == 0x70);

// The two word pairs the constructor reads.
struct NpcTaskSource_t {
  /* 0x00 */ be_u32 entry;
  /* 0x04 */ be_u32 entryId;
  /* 0x08 */ be_u32 kind;
  /* 0x0C */ be_u32 model;
};
static_assert(sizeof(NpcTaskSource_t) == 0x10);

// The source kind the load step gives an NPC built from a scene entry.
constexpr u32 kNpcSourceSceneEntry = 1;
constexpr u32 kNpcSourceAlignment = 16;

NpcState StateOf(const NpcTask_t &npc) {
  return static_cast<NpcState>(static_cast<u32>(npc.state));
}

NpcWalkMode WalkModeOf(const NpcTask_t &npc) {
  return static_cast<NpcWalkMode>(static_cast<u32>(npc.walkMode));
}

} // namespace

engine::Chara NpcTask::Chara() const {
  return engine::Chara(Address() ? Address() + kNpcCharaOffset : 0);
}

bool NpcTask::BuiltFrom(u32 entry) const {
  const auto *self = Self<NpcTask_t>();
  return self && entry && static_cast<u32>(self->entry) == entry;
}

u32 NpcTask::Entry() const {
  const auto *self = Self<NpcTask_t>();
  return self ? static_cast<u32>(self->entry) : 0;
}

bool NpcTask::Shown() const {
  const auto *self = Self<NpcTask_t>();
  return self && static_cast<u32>(self->shown) != 0;
}

bool NpcTask::Visible() const {
  return Address() && (Flags() & kTaskFlagHidden) == 0 && Shown();
}

bool NpcTask::Carried() const {
  const auto *self = Self<NpcTask_t>();
  return self && static_cast<u32>(self->carrier) != 0;
}

Vec3 NpcTask::Position() const { return Chara().Position(); }

f32 NpcTask::Yaw() const { return Chara().Rotation()[1]; }

bool NpcTask::Teleport(const Vec3 &position, bool resetState) {
  auto *self = Self<NpcTask_t>();
  if (!self || Carried())
    return false;
  NpcTaskSetPosition(Address() + kNpcPlacementOffset, position[0], position[1],
                     position[2]);
  if (resetState && StateOf(*self) != NpcState::Carried)
    self->state = static_cast<u32>(
        static_cast<u32>(self->model) == kNpcModelSpecial
            ? NpcState::SpecialModel
            : NpcState::Scripted);
  self->walkMode = 0u;
  self->walkProgress = 0u;
  self->walkPhase = 0u;
  self->walkActive = 0u;
  return true;
}

bool NpcTask::Steerable() const {
  const auto *self = Self<NpcTask_t>();
  if (!self || !Visible() || Carried() ||
      static_cast<u32>(self->model) == kNpcModelSpecial)
    return false;
  const NpcState state = StateOf(*self);
  return state != NpcState::Carried && state != NpcState::SpecialModel &&
         state != NpcState::Paired;
}

bool NpcTask::HoldForTalk() {
  auto *self = Self<NpcTask_t>();
  if (!self || static_cast<u32>(self->model) == kNpcModelSpecial)
    return false;
  const NpcState state = StateOf(*self);
  if (state != NpcState::Idle && state != NpcState::Scripted)
    return false;
  self->state = static_cast<u32>(NpcState::Talk);
  return true;
}

bool NpcTask::Walking() const {
  const auto *self = Self<NpcTask_t>();
  if (!self)
    return false;
  const NpcWalkMode mode = WalkModeOf(*self);
  return mode == NpcWalkMode::ToPoint || mode == NpcWalkMode::AlongPath ||
         mode == NpcWalkMode::Turn;
}

bool NpcTask::Turning() const {
  const auto *self = Self<NpcTask_t>();
  return self && WalkModeOf(*self) == NpcWalkMode::Turn;
}

bool NpcTask::SetWalkYaw(f32 radians) {
  auto *self = Self<NpcTask_t>();
  if (!self)
    return false;
  self->walkYaw = radians;
  return true;
}

f32 NpcTask::WalkSpeed() const {
  const auto *self = Self<NpcTask_t>();
  return self ? static_cast<f32>(self->walkSpeed) : 0.0f;
}

u32 NpcTask::Model() const {
  const auto *self = Self<NpcTask_t>();
  return self ? static_cast<u32>(self->model) : 0;
}

SceneMoveMode NpcTask::MoveMode() const {
  const auto *self = Self<NpcTask_t>();
  if (!self)
    return SceneMoveMode::Stand;
  switch (static_cast<u32>(self->moveMode)) {
  case static_cast<u32>(SceneMoveMode::Wander):
    return SceneMoveMode::Wander;
  case static_cast<u32>(SceneMoveMode::Patrol):
    return SceneMoveMode::Patrol;
  default:
    return SceneMoveMode::Stand;
  }
}

SceneMoveArea NpcTask::MoveArea() const {
  const auto *self = Self<NpcTask_t>();
  if (!self)
    return SceneMoveArea::None;
  switch (static_cast<u32>(self->moveArea)) {
  case static_cast<u32>(SceneMoveArea::Circle):
    return SceneMoveArea::Circle;
  case static_cast<u32>(SceneMoveArea::Waypoints):
    return SceneMoveArea::Waypoints;
  case static_cast<u32>(SceneMoveArea::Box):
    return SceneMoveArea::Box;
  default:
    return SceneMoveArea::None;
  }
}

u32 NpcTask::PauseLevel() const {
  const auto *self = Self<NpcTask_t>();
  return self ? static_cast<u32>(self->pauseLevel) : 0;
}

bool NpcTask::EndWalk() {
  auto *self = Self<NpcTask_t>();
  if (!self)
    return false;
  self->walkMode = 0u;
  self->walkProgress = 0u;
  self->walkPhase = 0u;
  self->walkActive = 0u;
  const NpcState state = StateOf(*self);
  if (state == NpcState::Scripted)
    self->state = static_cast<u32>(NpcState::Idle);
  else if (state == NpcState::Motion &&
           static_cast<u32>(self->savedState) ==
               static_cast<u32>(NpcState::Scripted))
    self->savedState = static_cast<u32>(NpcState::Idle);
  const Vec3 at = Position();
  self->idleCenter[0] = at[0];
  self->idleCenter[1] = at[1];
  self->idleCenter[2] = at[2];
  self->idleTargetHeld = 0u;
  return true;
}

bool NpcTask::SetYaw(f32 radians) {
  if (!Address() || Carried())
    return false;
  NpcTaskSetRotation(Address() + kNpcPlacementOffset, 0.0, radians, 0.0);
  return true;
}

NpcTask NpcTask::Create(u32 entry, u32 entryId, u32 model) {
  const u32 manager = mem::global_load(addr::kNpcManTask);
  auto *list = mem::try_at<NpcManTask_t>(manager);
  if (!g_npcSource)
    g_npcSource = mem::SystemAlloc(
        static_cast<u32>(sizeof(NpcTaskSource_t)), kNpcSourceAlignment);
  auto *words = mem::try_at<NpcTaskSource_t>(g_npcSource);
  if (!list || !words)
    return NpcTask();
  const u32 task = mem::TitleAlloc(static_cast<u32>(sizeof(NpcTask_t)));
  if (!mem::try_at<NpcTask_t>(task)) {
    mem::TitleFree(task);
    return NpcTask();
  }
  words->entry = entry;
  words->entryId = entryId;
  words->kind = kNpcSourceSceneEntry;
  words->model = model;
  ConstructNpcTask(
      task, manager,
      g_npcSource + static_cast<u32>(offsetof(NpcTaskSource_t, entry)),
      g_npcSource + static_cast<u32>(offsetof(NpcTaskSource_t, kind)));

  // As the load step does: the head of the manager's NPC list, which
  // bdScriptEntityCleanup walks to kill the task, and the update held until
  // bdScriptCharApplyEntry places it.
  auto *self = mem::at<NpcTask_t>(task);
  self->npcManNext = static_cast<u32>(list->firstNpc);
  list->firstNpc = task;
  NpcTask npc(task);
  npc.SetFlag(kTaskFlagSuspended, true);
  return npc;
}

bool NpcTask::Initialized() const {
  return Address() && (Flags() & kTaskFlagInitialized) != 0;
}

} // namespace bd::engine

REX_MIDASM_HOOK(bdClassTableStoredHook, ()) {
  bd::engine::WriteAddedAbilities();
}
REX_MIDASM_AT(bdClassTableStoredHook, 0x8222F04C, after);

REX_DETOUR(Player__RecalcParams, void, (u32 chara, u32 params)) {
  bd::engine::WriteAddedAbilities();
  original(chara, params);
  bd::engine::ApplySkillGrants(chara, params);
}

REX_MIDASM_HOOK(CharaConstructedHook, (PPCRegister &r31)) {
  bd::engine::g_destroyedCharas.erase(r31.u32);
  std::lock_guard<std::mutex> lock(bd::engine::g_liveCharasMutex);
  bd::engine::g_liveCharas.insert(r31.u32);
}
REX_MIDASM_AT(CharaConstructedHook, 0x822B7EB8, before, r31);

REX_MIDASM_HOOK(CharaDestroyedHook, (PPCRegister &r31)) {
  bd::engine::g_destroyedCharas.insert(r31.u32);
  std::lock_guard<std::mutex> lock(bd::engine::g_liveCharasMutex);
  bd::engine::g_liveCharas.erase(r31.u32);
}
REX_MIDASM_AT(CharaDestroyedHook, 0x822B7FEC, before, r31);

// All three technique paths of bdCameraRender join here, after the character
// branch has set toon technique 1 and before the scene tree draws. Base
// technique 12 draws as technique 12 in the main pass and 13 in the prepass.
REX_MIDASM_HOOK(bdCameraRenderSsScatterHook, (PPCRegister &r31)) {
  if (!bd::engine::DrawsWithSsScatter(r31.u32))
    return;
  if (auto *vo = bd::mem::try_at<bd::engine::VisualObject_t>(r31.u32))
    vo->baseTechnique = bd::engine::kTechniqueSsScatter;
}
REX_MIDASM_AT(bdCameraRenderSsScatterHook, 0x821430D4, before, r31);

// bdRenderInfoSelectTechnique calls this after each technique selection, where
// a native scattering object binds its material.
REX_DETOUR(CharaVO__BindConstantsAndTexture, void, (u32 visualObject)) {
  original(visualObject);
  const auto *vo =
      bd::mem::try_at<const bd::engine::VisualObject_t>(visualObject);
  if (vo && i32(vo->baseTechnique) == bd::engine::kTechniqueSsScatter &&
      bd::engine::DrawsWithSsScatter(visualObject))
    bd::engine::BindSsScatter();
}

REX_MIDASM_BRANCH(issActorReleaseDestroyedCharaHook, (PPCRegister &r31)) {
  auto *actor = bd::mem::at<bd::engine::IssActor_t>(r31.u32);
  const auto *holder =
      actor ? bd::mem::at<bd::engine::EvtChara_t>(actor->evtChara) : nullptr;
  if (!holder || u32(holder->owns) != 0)
    return false;
  const u32 chara = holder->chara;
  if (!bd::engine::g_destroyedCharas.contains(chara))
    return false;
  REXBD_DEBUG("issActor '{}' released after its borrowed Chara {:08X} was "
              "destroyed, borrowedTask {:08X} fieldTask {:08X}",
              bd::mem::cstr(r31.u32 +
                                offsetof(bd::engine::IssActor_t, modelName),
                            sizeof(actor->modelName)),
              chara, u32(actor->borrowedTask), u32(actor->fieldTask));
  actor->fieldTask = 0u;
  return true;
}
REX_MIDASM_AT(issActorReleaseDestroyedCharaHook, 0x82408E50, before, 0x82409640,
              r31);
