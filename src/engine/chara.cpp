/**
 * @file    engine/chara.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#include "engine/chara.h"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <mutex>
#include <unordered_set>

#include <rex/kernel/types/memory.h>
#include <rex/kernel/memory_view.h>
#include <rex/ppc/context.h>
#include <rex/ppc/hook.h>
#include <rex/ppc/midasm.h>

#include "core/cvar_table.h"
#include "core/guest_global.h"
#include "core/logging.h"
#include "core/memory_helpers.h"
#include "engine/game.h"
#include "engine/iss_event.h"
#include "engine/state_layout.h"
#include "engine/visual_object.h"
#include "engine/visual_render.h"
#include "gpu/gpu.h"

REX_IMPORT(__imp__Player_GetExpForLevel, PlayerGetExpForLevel, u32(u32, u32));
REX_IMPORT(__imp__CharaClassTable_GetExp, CharaClassTableGetExp,
           u32(u32, u32));
REX_IMPORT(__imp__D3DDevice_SetPixelShaderConstantFN,
           DeviceSetPixelShaderConstantFN, void(u32, u32, u32, u32, u64));
// The hooked entry, to update the host draw state.
REX_IMPORT(D3DDevice_SetTexture, DeviceSetTexture, void(u32, u32, u32, u64));

namespace bd::engine {

namespace addr {
REX_GUEST_GLOBAL(be_u32, kCharaClassTable, 0x82DC9B40); // g_pCharaClassTable
// g_pCharaBaseStatTable
REX_GUEST_GLOBAL(be_u32, kCharaBaseStatTable, 0x82DC9B44);
// g_charaClassMaxRank. 16, or 99 when bdLoadFixedGameData reads the newTables
// data set.
REX_GUEST_GLOBAL(be_u32, kCharaClassMaxRank, 0x8276FCB4);
REX_GUEST_GLOBAL(be_u32, kCameraRenderMode, 0x8277405C); // g_cameraRenderMode
REX_GUEST_GLOBAL(be_i32, kShadowLightType, 0x82774168);  // g_shadowLightType
REX_GUEST_GLOBAL(be_u32, kD3DDevice, 0x827A84D4);        // g_pD3DDevice
} // namespace addr

namespace {

// Effect types are carried as raw numbers rather than an enum: the set comes
// from the dev comments in the shipped data tables rather than from engine
// code, so it is advisory and open-ended. effect_names.h labels them.
//
// Type 11 is the one known contradiction. Player_ApplyPassiveEffect handles it
// as a structural type the recompute consumes, Player_RecalcParams adds its
// value to a non-active class's skill slot count, and the SkEf comment names a
// paralysis barrier. A barrier that widens the slot count fits all three, but
// that is unconfirmed in-engine.
//
// An element of CharaBattleParams_t::passiveEffects, rebuilt from the equipped
// skills on every Player_RecalcParams.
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
// the derived stats, live HP/MP and the status word. Player_RecalcParams
// (0x823B2270) takes its address as its second argument, and bdEventFindEntry
// searches the effect vector at its tail.
struct CharaBattleParams_t {
  /* 0x00 */ u8 _pad00[0x20];
  /* 0x20 */ u8 statusResist[kCharaResistCount]; // by CharaResist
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

// One equipped skill slot: which class supplied the skill, and its rank within
// that class.
struct CharaSkillSlot_t {
  /* 0x00 */ be_u32 classIndex;
  /* 0x04 */ be_u32 rank;
};
static_assert(offsetof(CharaSkillSlot_t, rank) == 0x04);
static_assert(sizeof(CharaSkillSlot_t) == 0x08);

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
  // Set for a model with a mirror material. CharaVO__vf08 then binds the
  // mirror component at +0x1344, and that bind writes PS c50..c52 too.
  /* 0x1594 */ be_u32 mirror;
  /* 0x1598 */ u8 unk_0x1598[0x159C - 0x1598];
};
static_assert(offsetof(CharaVO_t, base) == 0x0000);
static_assert(offsetof(CharaVO_t, mirror) == 0x1594);
static_assert(sizeof(CharaVO_t) == 0x159C);

constexpr u32 kCharaVOOffset = 0x08;

// Task + 0x70. The vtable'd character object Chara__ctor (0x822B7BD0) builds,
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
      equipCount; // Player_RecalcParams sets 4 or 5, load clamps to 7
  /* 0x1B38 */ be_u32 unlockedClasses;    // ClassBit(CharaClass)
  /* 0x1B3C */ be_u32 classGate;          // gates the class recompute
  /* 0x1B40 */ be_u32 activeClass;        // CharaClass
  /* 0x1B44 */ be_u32 activeClassLatched; // copy Player_RecalcParams stamps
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

// One skill a class grants. Chara_FindClassSkill finds a class entry by
// classId then scans its skills for a skillId.
struct CharaSkillDef_t {
  /* 0x00 */ be_u32 skillId;
  /* 0x04 */ be_u32 _unk04;
  /* 0x08 */ be_u32 effectType;
  /* 0x0C */ be_u32 value;
  // Camp_Shadow_BindSkillClassWindow feeds this to the d2anime wide-string
  // setter, so a skill names itself rather than being looked up in a table.
  /* 0x10 */ be_u32 namePtr;
  /* 0x14 */ u8 _pad14[0x04];
};
static_assert(sizeof(CharaSkillDef_t) == 0x18);
static_assert(offsetof(CharaSkillDef_t, namePtr) == 0x10);

constexpr u32 kClassSkillCount = 15;
constexpr u32 kClassInnateCount = 3;

// One entry of the table g_pCharaClassTable points at.
struct CharaClassTableEntry_t {
  /* 0x000 */ u8 _pad000[0x10];
  /* 0x010 */ be_u32 classId;
  /* 0x014 */ u8 _pad014[0x3C];
  /* 0x050 */ CharaSkillDef_t skills[kClassSkillCount];
  /* 0x1B8 */ CharaSkillDef_t innate[kClassInnateCount];
  /* 0x200 */ u8 _pad200[0x30];
};
static_assert(sizeof(CharaClassTableEntry_t) == 0x230);
static_assert(offsetof(CharaClassTableEntry_t, classId) == 0x010);
static_assert(offsetof(CharaClassTableEntry_t, skills) == 0x050);
static_assert(offsetof(CharaClassTableEntry_t, innate) == 0x1B8);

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

std::unordered_set<u32> g_destroyedCharas;

// Written by the engine thread as Charas come and go, read by the render
// thread.
std::mutex g_liveCharasMutex;
std::unordered_set<u32> g_liveCharas;

enum class CameraRenderMode : u32 {
  kMain = 3,
  kSsScatterPrepass = 6,
};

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

Chara Chara::FromVisualObject(u32 visualObject) {
  if (visualObject < kCharaVOOffset)
    return Chara();
  const u32 chara = visualObject - kCharaVOOffset;
  std::lock_guard<std::mutex> lock(g_liveCharasMutex);
  return g_liveCharas.contains(chara) ? Chara(chara) : Chara();
}

std::optional<Chara::ClassSkill> Chara::FindClassSkill(CharaClass c,
                                                       u32 skillId) {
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
      if (static_cast<u32>(def.skillId) == skillId)
        return ClassSkill{static_cast<u32>(def.skillId),
                          static_cast<u32>(def.effectType),
                          static_cast<u32>(def.value),
                          static_cast<u32>(def.namePtr)};
    return std::nullopt;
  }
  return std::nullopt;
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
  return slot >= kSlotIdStride ? slot / kSlotIdStride - 1 : 0;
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

u32 Chara::StatusResist(CharaResist which) const {
  const u32 i = static_cast<u32>(which);
  if (i >= kCharaResistCount)
    return 0;
  const auto *self = Self<Chara_t>();
  return self ? static_cast<u32>(self->params.statusResist[i]) : 0;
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
  return PlayerGetExpForLevel(Address(), level + 1);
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

} // namespace bd::engine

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
REX_DETOUR(CharaVO__vf08, void, (u32 visualObject)) {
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
