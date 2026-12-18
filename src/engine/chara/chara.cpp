/**
 * @file    engine/chara/chara.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#include "engine/chara/chara.h"

#include <algorithm>
#include <cstddef>
#include <mutex>
#include <optional>
#include <unordered_set>
#include <vector>

#include <rex/kernel/types/memory.h>
#include <rex/kernel/memory_view.h>
#include <rex/ppc/context.h>
#include <rex/ppc/hook.h>
#include <rex/ppc/midasm.h>

#include "core/logging.h"
#include "core/mem.h"
#include "engine/iss/iss_event.h"

namespace bd::engine {

namespace {

u32 ParamsOf(u32 chara) {
  return chara + static_cast<u32>(offsetof(Chara_t, params));
}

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

struct HostState {
  std::unordered_set<u32> destroyedCharas;
  // Written by the engine thread as Charas come and go, read by the render
  // thread under g_liveCharasMutex.
  std::unordered_set<u32> liveCharas;
};

std::mutex g_liveCharasMutex;
std::optional<HostState> g_host;

} // namespace

std::vector<Chara::EffectEntry> CharaBattleParams_t::PassiveEffects() const {
  return ReadEffects(passiveEffects);
}

std::vector<Chara::EffectEntry> CharaBattleParams_t::TimedEffects() const {
  return ReadEffects(timedEffects);
}

Chara Chara::FromParams(u32 paramsAddress) {
  return paramsAddress ? Chara(paramsAddress - offsetof(Chara_t, params))
                       : Chara();
}

u32 Chara::ParamsAddress() const {
  return Address() ? ParamsOf(Address()) : 0;
}

Chara Chara::FromVisualObject(u32 visualObject) {
  if (visualObject < offsetof(Chara_t, charaVO))
    return Chara();
  const u32 chara =
      visualObject - static_cast<u32>(offsetof(Chara_t, charaVO));
  std::lock_guard<std::mutex> lock(g_liveCharasMutex);
  return g_host->liveCharas.contains(chara) ? Chara(chara) : Chara();
}

void Chara::AttachTitle() {
  std::lock_guard<std::mutex> lock(g_liveCharasMutex);
  g_host.emplace();
}

void Chara::DetachTitle() {
  std::lock_guard<std::mutex> lock(g_liveCharasMutex);
  g_host.reset();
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

bool Chara::SetStatusFlags(u32 v) {
  auto *self = Self<Chara_t>();
  if (!self)
    return false;
  self->params.statusFlags = v;
  return true;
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

bool Chara::SetStatusResist(CharaResist which, u32 v) {
  const u32 i = static_cast<u32>(which);
  if (i >= kCharaResistCount)
    return false;
  auto *self = Self<Chara_t>();
  if (!self)
    return false;
  self->params.statusResist[i] = static_cast<i8>(v);
  return true;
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
  return self ? self->params.PassiveEffects()
              : std::vector<EffectEntry>{};
}

std::vector<Chara::EffectEntry> Chara::TimedEffects() const {
  const Chara_t *self = Self<Chara_t>();
  return self ? self->params.TimedEffects()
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

bool Chara::SetParalyzeTurns(u32 v) {
  auto *self = Self<Chara_t>();
  if (!self)
    return false;
  self->params.paralyzeTurns = v;
  return true;
}

bool Chara::SetStunTurns(u32 v) {
  auto *self = Self<Chara_t>();
  if (!self)
    return false;
  self->params.stunTurns = v;
  return true;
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
  if (channel >= kVisualAmbientChannels)
    return 0.0f;
  const auto *self = Self<Chara_t>();
  return self ? static_cast<f32>(self->charaVO.base.ambient[channel]) : 0.0f;
}

bool Chara::SetAmbient(u32 channel, f32 v) {
  if (channel >= kVisualAmbientChannels)
    return false;
  auto *self = Self<Chara_t>();
  if (!self)
    return false;
  self->charaVO.base.ambient[channel] = v;
  return true;
}

f32 Chara::Alpha() const {
  const auto *self = Self<Chara_t>();
  return self ? static_cast<f32>(self->charaVO.base.alpha) : 0.0f;
}

bool Chara::SetAlpha(f32 v) {
  auto *self = Self<Chara_t>();
  if (!self)
    return false;
  self->charaVO.base.alpha = v;
  return true;
}

u32 Chara::AlphaDirty() const {
  const auto *self = Self<Chara_t>();
  return self ? static_cast<u32>(self->charaVO.base.alphaDirty) : 0;
}

bool Chara::SetAlphaDirty(u32 v) {
  auto *self = Self<Chara_t>();
  if (!self)
    return false;
  self->charaVO.base.alphaDirty = v;
  return true;
}

} // namespace bd::engine

REX_MIDASM_HOOK(CharaConstructedHook, (u32 chara)) {
  bd::engine::g_host->destroyedCharas.erase(chara);
  std::lock_guard<std::mutex> lock(bd::engine::g_liveCharasMutex);
  bd::engine::g_host->liveCharas.insert(chara);
}
REX_MIDASM_AT(CharaConstructedHook, kCharaConstructedHook, before, r31);

REX_MIDASM_HOOK(CharaDestroyedHook, (u32 chara)) {
  bd::engine::g_host->destroyedCharas.insert(chara);
  std::lock_guard<std::mutex> lock(bd::engine::g_liveCharasMutex);
  bd::engine::g_host->liveCharas.erase(chara);
}
REX_MIDASM_AT(CharaDestroyedHook, kCharaDestroyedHook, before, r31);

REX_MIDASM_BRANCH(issActorReleaseDestroyedCharaHook, (u32 actorVA)) {
  auto *actor = bd::mem::at<bd::engine::IssActor_t>(actorVA);
  const auto *holder =
      actor ? bd::mem::at<bd::engine::EvtChara_t>(actor->evtChara) : nullptr;
  if (!holder || u32(holder->owns) != 0)
    return false;
  const u32 chara = holder->chara;
  if (!bd::engine::g_host->destroyedCharas.contains(chara))
    return false;
  REXBD_DEBUG("issActor '{}' released after its borrowed Chara {:08X} was "
              "destroyed, borrowedTask {:08X} fieldTask {:08X}",
              bd::mem::cstr(actorVA +
                                offsetof(bd::engine::IssActor_t, modelName),
                            sizeof(actor->modelName)),
              chara, u32(actor->borrowedTask), u32(actor->fieldTask));
  actor->fieldTask = 0u;
  return true;
}
REX_MIDASM_AT(issActorReleaseDestroyedCharaHook,
              kissActorReleaseDestroyedCharaHook, before,
              kissActorReleaseDestroyedCharaHook_Target, r31);
