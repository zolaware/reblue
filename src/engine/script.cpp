/**
 * @file    engine/script.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#include "engine/script.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <rex/kernel/types/memory.h>
#include <rex/memory/endian.h>
#include <rex/ppc/hook.h>
#include <rex/ppc/midasm.h>
#include <rex/string/text.h>

#include "core/guest_global.h"
#include "core/memory_helpers.h"
#include "core/parse.h"
#include "engine/ene_pty_task.h"
#include "engine/frame_clock.h"
#include "engine/game.h"
#include "engine/gimmicks.h"
#include "engine/gmk/gimmick_task.h"
#include "engine/lua/lua_runner.h"
#include "engine/lua/lua_script_op.h"
#include "engine/lua/lua_map.h"
#include "engine/map_task.h"
#include "engine/npc_task.h"
#include "engine/script_man_task.h"
#include "engine/state_layout.h"

// The engine's own refresh of an NPC from its entry, and the call that
// enables or disables one object of the collision world.
REX_IMPORT(__imp__bdScriptCharApplyEntry, CharApplyEntry, void(u32, u32));
REX_IMPORT(__imp__bdSkeletonSetAllBoneFlags, SetAllBoneFlags,
           void(u32, u32, u32, u32));

// The block the engine picks for an entry, past the hook that hides entries,
// and the move_character handler, which takes the script and the address of a
// word holding the record's address.
REX_IMPORT(__imp__bdScriptEvaluateConditions, EvaluateConditions,
           u32(u32, u32));
REX_IMPORT(__imp__bdScriptOpMoveCharacter, OpMoveCharacter, u32(u32, u32));

// The stock message record lookup and the name lookup the plate uses, called
// past the hooks on them.
REX_IMPORT(__imp__bdScriptFindMessage, FindMessageRecord,
           u32(u32, u32, u32));
REX_IMPORT(__imp__bdCharaDisplayName, FindCharacterName, u32(u32, u32));

// What EneTeam runs on the etl bytes it copied: every offset becomes an
// address and the average weight is worked out.
REX_IMPORT(__imp__EneTeam__LinkTeams, LinkTeams, void(u32));

namespace bd::engine {

namespace addr {
// The namelist_map_<locale>.u16 table bdMapDataInit fills, one vector per
// category. bdStageRecordFindByNumber (0x82394220) is the engine's own lookup.
inline constexpr u32 kStageRecordVectors = 0x82DEB908;
} // namespace addr

namespace {

constexpr u32 kMaxCategory = 8; // bdStageRecordFindByNumber's own bound

constexpr size_t kStageNameCap = 32;

constexpr u32 kScenePathCap = 0x40;

constexpr u32 kAreaDivisor = 100;
constexpr u32 kIndoorAreaScale = 10000;
constexpr size_t kStemLength = 7;
constexpr size_t kPrefixLength = 2;

constexpr u32 kMaxEntryWalk = 0x4000;

constexpr f32 kDegreesToRadians = 0.017453292f;
constexpr f32 kRadiansToDegrees = 1.0f / kDegreesToRadians;

// The flag set bdSkeletonSetAllBoneFlags is given for a collision object, and
// the flag value that disables it.
constexpr u32 kBoneFlagSetCollision = 4;
constexpr u32 kBoneFlagDisabled = 1;
constexpr u32 kBoneFlagEnabled = 0;

// Entry ids hidden through Lua, by script task, each with the visible word a
// chest had when it was hidden. Engine thread only.
std::unordered_map<u64, std::unordered_map<u32, u32>> g_hidden;

bool HiddenId(u64 script, u32 id) {
  const auto it = g_hidden.find(script);
  return it != g_hidden.end() && it->second.contains(id);
}

void Unhide(u64 script, u32 id) { g_hidden[script].erase(id); }

// By script task: the ones whose load step is done, the TitleAlloc block of
// each entry AddNPC added, and the ids of those whose NPC is not placed yet.
// Engine thread only.
std::unordered_set<u64> g_loaded;
std::unordered_map<u64, std::vector<u32>> g_added;
std::unordered_map<u64, std::unordered_set<u32>> g_pending;

bool PendingId(u64 script, u32 id) {
  const auto it = g_pending.find(script);
  return it != g_pending.end() && it->second.contains(id);
}

// After bdScriptResourceFree, which has walked the entries for the last time.
void FreeAdded(const Script &script) {
  const u64 uid = script.UID();
  if (!uid)
    return;
  g_loaded.erase(uid);
  g_pending.erase(uid);
  const auto it = g_added.find(uid);
  if (it == g_added.end())
    return;
  for (const u32 record : it->second)
    mem::TitleFree(record);
  g_added.erase(it);
}

struct LiveEntity {
  SceneEntry entry;
  SceneEntryType type = SceneEntryType::Spawn;
  u32 runtime = 0;
};

// An NPC or link entry whose object is gone or was not built from the entry
// does not resolve. An enemy entry resolves without its object being read.
std::optional<LiveEntity> Resolve(const Script &script, u32 id) {
  const SceneEntry entry = script.FindEntry(id);
  if (!entry)
    return std::nullopt;
  const LiveEntity live{entry, entry.Type(), entry.Runtime()};
  switch (live.type) {
  case SceneEntryType::Spawn:
    if (!NpcTask(live.runtime).BuiltFrom(entry.Address()))
      return std::nullopt;
    break;
  case SceneEntryType::Link:
    if (!GimmickTask(live.runtime))
      return std::nullopt;
    break;
  default:
    break;
  }
  return live;
}

// The refresh writes the entry's position back into an NPC, so the entry
// takes where the NPC stands.
void SyncPlacement(const NpcTask &npc, SceneEntry entry) {
  entry.SetPosition(npc.Position());
  entry.SetFacing(npc.Yaw());
}

void SetBoxDisabled(u32 box, bool disabled) {
  if (!mem::try_load<u32>(box))
    return;
  SetAllBoneFlags(bd::mem::global_load(addr::kCollisionWorld),
                  kBoneFlagSetCollision, box,
                  disabled ? kBoneFlagDisabled : kBoneFlagEnabled);
}

// The state and next state the camp warp leaves its Script in once the new map
// is loading.
constexpr u32 kStateWarped = 3;
constexpr u32 kStateIdle = 0;

struct ScaOp_t {
  /* 0x00 */ ScriptOpRecord_t header;
  /* 0x08 */ u8 _pad08[0x10 - 0x08];
  /* 0x10 */ be_u32 group;
};
static_assert(offsetof(ScaOp_t, group) == 0x10);

// One file the loader reads, as LoadBinary__ctor builds it.
struct LoadBinary_t {
  /* 0x00 */ u8 unk_0x00[0x10];
  /* 0x10 */ be_u32 flags;
  /* 0x14 */ be_u32 refCount;
  /* 0x18 */ be_u32 size;
  /* 0x1C */ char name[0x80];
  /* 0x9C */ u8 unk_0x9C[0xAC - 0x9C];
  /* 0xAC */ be_u32 data;
};
static_assert(offsetof(LoadBinary_t, flags) == 0x10);
static_assert(offsetof(LoadBinary_t, refCount) == 0x14);
static_assert(offsetof(LoadBinary_t, size) == 0x18);
static_assert(offsetof(LoadBinary_t, name) == 0x1C);
static_assert(offsetof(LoadBinary_t, data) == 0xAC);

// A load request, released through bdAsyncRequestRelease.
struct LH_Binary_t {
  /* 0x00 */ be_u32 vtable;
  /* 0x04 */ rex::kernel::be_ptr<LoadBinary_t> binary;
  /* 0x08 */ u8 unk_0x08[0x14 - 0x08];
};
static_assert(offsetof(LH_Binary_t, binary) == 0x04);
REX_STATIC_ASSERT_SIZE(LH_Binary_t, 0x14);

struct Script_t {
  /* 0x000 */ u8 _pad000[0x6C];
  /* 0x06C */ be_u32 category;
  /* 0x070 */ be_u32 combinedNum;
  /* 0x074 */ u8 _pad074[0x078 - 0x074];
  /* 0x078 */ be_u32 nextCategory;
  /* 0x07C */ be_u32 nextCombinedNum;
  /* 0x080 */ u8 _pad080[0x130 - 0x080];
  /* 0x130 */ be_u32 state;
  /* 0x134 */ be_u32 nextState;
  /* 0x138 */ be_u32 phase;
  /* 0x13C */ be_u32 playerHoldPending;
  /* 0x140 */ u8 _pad140[0x148 - 0x140];
  /* 0x148 */ be_u32 cleanedUp;
  /* 0x14C */ LH_Binary_t sceneLoad;
  /* 0x160 */ be_u32 scene;
  /* 0x164 */ char scenePath[kScenePathCap];
  /* 0x1A4 */ u8 _pad1A4[0x474 - (0x164 + kScenePathCap)];
  /* 0x474 */ be_u32 mapTask;
  /* 0x478 */ u8 _pad478[0x47C - 0x478];
  /* 0x47C */ be_u32 eneEmit;
  /* 0x480 */ u8 _pad480[0x4A0 - 0x480];
  /* 0x4A0 */ be_u32 block;
  /* 0x4A4 */ be_u32 blockStart;
  /* 0x4A8 */ be_u32 pc;
  /* 0x4AC */ be_u32 blockSize;
  /* 0x4B0 */ u8 _pad4B0[0x4C8 - 0x4B0];
  /* 0x4C8 */ be_u32 header;
  /* 0x4CC */ be_u32 entryCount;
  /* 0x4D0 */ be_u32 locals;
  /* 0x4D4 */ be_u32 entry;
  /* 0x4D8 */ u8 _pad4D8[0x6C8 - 0x4D8];
  /* 0x6C8 */ be_u32 searchPoints;
  /* 0x6CC */ be_u32 searchPointCount;
};
static_assert(offsetof(Script_t, category) == 0x06C);
static_assert(offsetof(Script_t, combinedNum) == 0x070);
static_assert(offsetof(Script_t, nextCategory) == 0x078);
static_assert(offsetof(Script_t, nextCombinedNum) == 0x07C);
static_assert(offsetof(Script_t, state) == 0x130);
static_assert(offsetof(Script_t, nextState) == 0x134);
static_assert(offsetof(Script_t, phase) == 0x138);
static_assert(offsetof(Script_t, playerHoldPending) == 0x13C);
static_assert(offsetof(Script_t, cleanedUp) == 0x148);
static_assert(offsetof(Script_t, sceneLoad) == 0x14C);
static_assert(offsetof(Script_t, scene) == 0x160);
static_assert(offsetof(Script_t, scenePath) == 0x164);
static_assert(offsetof(Script_t, mapTask) == 0x474);
static_assert(offsetof(Script_t, eneEmit) == 0x47C);
static_assert(offsetof(Script_t, block) == 0x4A0);
static_assert(offsetof(Script_t, blockStart) == 0x4A4);
static_assert(offsetof(Script_t, pc) == 0x4A8);
static_assert(offsetof(Script_t, blockSize) == 0x4AC);
static_assert(offsetof(Script_t, header) == 0x4C8);
static_assert(offsetof(Script_t, entryCount) == 0x4CC);
static_assert(offsetof(Script_t, locals) == 0x4D0);
static_assert(offsetof(Script_t, entry) == 0x4D4);
static_assert(offsetof(Script_t, searchPoints) == 0x6C8);
static_assert(offsetof(Script_t, searchPointCount) == 0x6CC);

// One row of a message table, as bdScriptFindMessage returns it.
struct MessageRecord_t {
  /* 0x00 */ be_u32 id;
  /* 0x04 */ be_u32 line1;
  /* 0x08 */ be_u32 line2;
  /* 0x0C */ be_u32 line3;
  /* 0x10 */ be_u32 jump;
  /* 0x14 */ be_u32 speaker;
  /* 0x18 */ be_u32 extra;
};
REX_STATIC_ASSERT_SIZE(MessageRecord_t, 0x1C);
static_assert(offsetof(MessageRecord_t, line1) == 0x04);
static_assert(offsetof(MessageRecord_t, speaker) == 0x14);

constexpr u32 kStageNameChars = 64;
constexpr u32 kStageClassCount = 9;
constexpr u32 kStageItemCount = 7;

struct StageWarpName_t {
  /* 0x000 */ be_i32 warpId;
  /* 0x004 */ be_u16 name[kStageNameChars];
  /* 0x084 */ be_u16 nameAlt[kStageNameChars];
  /* 0x104 */ be_i32 camera;
  /* 0x108 */ be_i32 globalVar;
  /* 0x10C */ be_f32 fadeIn;
  /* 0x110 */ be_f32 expand;
  /* 0x114 */ be_f32 fadeOut;
};
REX_STATIC_ASSERT_SIZE(StageWarpName_t, 0x118);
static_assert(offsetof(StageWarpName_t, name) == 0x04);
static_assert(offsetof(StageWarpName_t, nameAlt) == 0x84);
static_assert(offsetof(StageWarpName_t, camera) == 0x104);
static_assert(offsetof(StageWarpName_t, globalVar) == 0x108);
static_assert(offsetof(StageWarpName_t, fadeIn) == 0x10C);
static_assert(offsetof(StageWarpName_t, expand) == 0x110);
static_assert(offsetof(StageWarpName_t, fadeOut) == 0x114);

struct StageRecord_t {
  /* 0x000 */ be_u16 name[kStageNameChars];
  /* 0x080 */ be_u16 nameAlt[kStageNameChars];
  /* 0x100 */ be_u16 devName[kStageNameChars];
  /* 0x180 */ rex::kernel::GuestStdVector<
      StageWarpName_t, rex::kernel::GuestStdVectorLayout::kWithAllocator>
      warps;
  /* 0x190 */ be_u32 lightCRC;
  /* 0x194 */ be_u32 toonCRC;
  /* 0x198 */ be_i32 combinedNum;
  /* 0x19C */ be_f32 unk_0x19C;
  /* 0x1A0 */ char stem[kStageNameCap];
  /* 0x1C0 */ be_i32 warpGroup;
  /* 0x1C4 */ be_i32 warpForbidden;
  /* 0x1C8 */ be_i32 chapter;
  /* 0x1CC */ be_i32 level;
  /* 0x1D0 */ be_i32 classRanks[kStageClassCount];
  /* 0x1F4 */ be_i32 items[kStageItemCount];
};
REX_STATIC_ASSERT_SIZE(StageRecord_t, 0x210);
static_assert(offsetof(StageRecord_t, devName) == 0x100);
static_assert(offsetof(StageRecord_t, warps) == 0x180);
static_assert(offsetof(StageRecord_t, lightCRC) == 0x190);
static_assert(offsetof(StageRecord_t, toonCRC) == 0x194);
static_assert(offsetof(StageRecord_t, combinedNum) == 0x198);
static_assert(offsetof(StageRecord_t, unk_0x19C) == 0x19C);
static_assert(offsetof(StageRecord_t, stem) == 0x1A0);
static_assert(offsetof(StageRecord_t, warpGroup) == 0x1C0);
static_assert(offsetof(StageRecord_t, warpForbidden) == 0x1C4);
static_assert(offsetof(StageRecord_t, chapter) == 0x1C8);
static_assert(offsetof(StageRecord_t, level) == 0x1CC);
static_assert(offsetof(StageRecord_t, classRanks) == 0x1D0);
static_assert(offsetof(StageRecord_t, items) == 0x1F4);

using StageVector = rex::kernel::GuestStdVector<
    StageRecord_t, rex::kernel::GuestStdVectorLayout::kWithAllocator>;
REX_STATIC_ASSERT_SIZE(StageVector, 0x10);

constexpr u32 kTeamsLoaded = 2;
constexpr u32 kMaxTeamWalk = 4096;
constexpr u32 kMaxTeamEnemyWalk = 64;

struct EneTeam_t {
  /* 0x00 */ be_u32 vtable;
  /* 0x04 */ be_i32 loadState;
  /* 0x08 */ be_i32 averageWeight;
  /* 0x0C */ be_i32 unk_0xC;
  /* 0x10 */ u8 unk_0x10[0x20 - 0x10];
  /* 0x20 */ be_u32 teams;
};
static_assert(offsetof(EneTeam_t, loadState) == 0x04);
static_assert(offsetof(EneTeam_t, averageWeight) == 0x08);
static_assert(offsetof(EneTeam_t, unk_0xC) == 0x0C);
static_assert(offsetof(EneTeam_t, unk_0x10) == 0x10);
static_assert(offsetof(EneTeam_t, teams) == 0x20);

struct EneEmit_t {
  /* 0x000 */ u8 _pad000[0xF2C];
  /* 0xF2C */ EneTeam_t team;
};
static_assert(offsetof(EneEmit_t, team) == 0xF2C);

const StageVector *StageVectorAt(u32 cat) {
  if (cat > kMaxCategory)
    return nullptr;
  const auto *vec = mem::try_at<const StageVector>(
      addr::kStageRecordVectors + cat * sizeof(StageVector));
  return vec && vec->first.GetAddress() ? vec : nullptr;
}

std::string StageDisplayName(u32 cat, u32 num) {
  const StageVector *vec = StageVectorAt(cat);
  if (!vec)
    return {};

  for (size_t i = 0; i < vec->size(); ++i) {
    const auto *rec = vec->TryAt(i);
    if (!rec || static_cast<u32>(rec->combinedNum) != num)
      continue;
    std::u16string name;
    for (const be_u16 &unit : rec->name) {
      if (!unit)
        break;
      name.push_back(static_cast<char16_t>(static_cast<u16>(unit)));
    }
    return rex::string::ToUTF8(name);
  }
  return {};
}

u32 TwoDigits(const std::string &s, size_t at) {
  return static_cast<u32>((s[at] - '0') * 10 + (s[at + 1] - '0'));
}

// The load step's copy of the scene file is on the engine's own heap and its
// unload frees it with the engine's free, so the replacement comes from that
// heap and the old one goes back to it.
void SwapSceneImage(u32 scriptAddress, u32 binarySlot) {
  const Script script(scriptAddress);
  const u32 buffer = script.Scene().Address();
  const u32 loadBinary =
      mem::try_field<u32>(binarySlot, offsetof(LH_Binary_t, binary));
  const u32 size =
      mem::try_field<u32>(loadBinary, offsetof(LoadBinary_t, size));
  if (!buffer || size < sizeof(SceneHeader_t))
    return;
  const u8 *bytes = mem::try_at<const u8>(buffer);
  if (!bytes || !mem::readable(buffer, size))
    return;

  LuaEntries::Get().Rewrite(
      script, std::span<const u8>(bytes, size),
      [scriptAddress, buffer](std::span<const u8> grown) {
        const u32 fresh = mem::TitleAlloc(static_cast<u32>(grown.size()));
        u8 *target = mem::try_at<u8>(fresh);
        if (!target ||
            !mem::readable(fresh, static_cast<u32>(grown.size()))) {
          mem::TitleFree(fresh);
          return false;
        }
        std::memcpy(target, grown.data(), grown.size());
        Script(scriptAddress).SetScene(fresh);
        mem::TitleFree(buffer);
        return true;
      });
}

constexpr size_t kTextPageChars = 140;
constexpr size_t kRowChars = 43;
constexpr u32 kPageRows = 3;
constexpr size_t kOptionChars = 63;
constexpr size_t kPlateChars = 59;

constexpr char32_t kInvalidCodePoint = 0xFFFFFFFF;
constexpr char32_t kFirstASCII = 32;
constexpr char32_t kLastASCII = 126;
constexpr char32_t kFirstLatin1 = 160;
constexpr char32_t kLastLatin1 = 255;
constexpr char16_t kMissingGlyph = u'?';

constexpr u32 kTextAlignment = 16;

// The kind the name plate passes to the name lookup for a character.
constexpr u32 kNameKindCharacter = 1;

// The live host text. The engine looks a message up again every time it lays
// the window out, so the records stay until the next set replaces them.
// serving is whether the last record looked up was one of ours. It tells the
// plate's name lookup that the window it is for shows host text.
struct TextState {
  u32 block = 0;
  u32 messages = 0;
  u32 messageCount = 0;
  u32 options = 0;
  u32 optionCount = 0;
  u32 plate = 0;
  bool serving = false;
};

TextState g_liveText;

TextState &LiveText() { return g_liveText; }

char32_t NextCodePoint(std::string_view text, size_t &at) {
  const auto lead = static_cast<unsigned char>(text[at++]);
  if (lead < 0x80)
    return lead;
  size_t extra = 0;
  char32_t point = 0;
  if ((lead & 0xE0) == 0xC0) {
    extra = 1;
    point = lead & 0x1F;
  } else if ((lead & 0xF0) == 0xE0) {
    extra = 2;
    point = lead & 0x0F;
  } else if ((lead & 0xF8) == 0xF0) {
    extra = 3;
    point = lead & 0x07;
  } else {
    return kInvalidCodePoint;
  }
  if (at + extra > text.size()) {
    at = text.size();
    return kInvalidCodePoint;
  }
  for (size_t i = 0; i < extra; ++i) {
    const auto next = static_cast<unsigned char>(text[at + i]);
    if ((next & 0xC0) != 0x80)
      return kInvalidCodePoint;
    point = (point << 6) | (next & 0x3F);
  }
  at += extra;
  return point;
}

std::u16string Trimmed(std::u16string_view text) {
  constexpr std::u16string_view kEdge = u" \n";
  return std::u16string(rex::string::Trim(text, kEdge));
}

u32 StringBytes(const std::u16string &text) {
  return static_cast<u32>((text.size() + 1) * sizeof(u16));
}

u32 PutString(u32 &cursor, const std::u16string &text) {
  const u32 at = cursor;
  auto *dest = mem::at<char16_t>(at);
  rex::memory::store_and_swap<std::u16string_view>(dest, text);
  dest[text.size()] = 0;
  cursor += StringBytes(text);
  return at;
}

std::u16string PlateText(std::string_view name) {
  std::u16string plate = Script::DrawableText(name, false);
  plate.erase(std::remove(plate.begin(), plate.end(), u'<'), plate.end());
  plate = Trimmed(plate);
  if (plate.size() > kPlateChars)
    plate.resize(kPlateChars);
  return plate;
}

// The names Lua gave NPCs as engine strings, by script task and entry id, kept
// until the scene is freed. Engine thread only.
struct Label {
  std::string name;
  u32 text = 0;
};
std::unordered_map<u64, std::unordered_map<u32, Label>> g_labels;

// The name Lua gave the entry an NPC was built from, zero when it gave none.
u32 EntryLabel(const Script &script, u32 entry) {
  const u32 id = mem::try_load<u32>(entry);
  if (!script || !id)
    return 0;
  const std::string_view name = LuaEntries::Get().Name(script, id);
  if (name.empty())
    return 0;
  Label &label = g_labels[script.UID()][id];
  if (label.text && label.name == name)
    return label.text;
  if (label.text)
    mem::SystemFree(label.text);
  label = Label{};
  const std::u16string text = PlateText(name);
  const u32 at = mem::SystemAlloc(StringBytes(text), kTextAlignment);
  if (!at)
    return 0;
  u32 cursor = at;
  PutString(cursor, text);
  label.name = name;
  label.text = at;
  return at;
}

void FreeLabels(const Script &script) {
  if (!script.UID())
    return;
  const auto it = g_labels.find(script.UID());
  if (it == g_labels.end())
    return;
  for (const auto &label : it->second)
    if (label.second.text)
      mem::SystemFree(label.second.text);
  g_labels.erase(it);
}

// The control code a stock prompt ends with. The window that reads it does not
// wait for a button and keeps its text, so the choice opens over the prompt.
constexpr std::u16string_view kChoiceFollowsCode = u"#Y";

// A page as the rows a message record carries, cut at its line breaks. Text
// past the last row joins it.
std::array<std::u16string, kPageRows> PageRows(std::u16string_view page) {
  std::array<std::u16string, kPageRows> rows;
  u32 row = 0;
  for (const char16_t unit : page) {
    if (unit != u'\n')
      rows[row].push_back(unit);
    else if (row + 1 < kPageRows)
      ++row;
    else
      rows[row].push_back(u' ');
  }
  return rows;
}

// Serves a record of the open text set under its reserved id and leaves every
// other lookup to the engine.
u32 bdScriptFindMessage_hook(u32 script, u32 id, u32 mode) {
  TextState &text = LiveText();
  text.serving = false;
  if (mode && text.block) {
    if (id >= Script::kTextIdFirst &&
        id - Script::kTextIdFirst < text.messageCount) {
      text.serving = true;
      return text.messages + (id - Script::kTextIdFirst) *
                                 static_cast<u32>(sizeof(MessageRecord_t));
    }
    if (id == Script::kChoiceGroupId && text.optionCount)
      return text.options;
  }
  return FindMessageRecord(script, id, mode);
}

// The name the message window prints on its plate for a speaker. A text set
// with no plate of its own takes the game's name for the record's speaker.
u32 CharacterName_hook(u32 kind, u32 number) {
  TextState &text = LiveText();
  if (text.block && text.serving && kind == kNameKindCharacter) {
    text.serving = false;
    if (text.plate)
      return text.plate;
  }
  return FindCharacterName(kind, number);
}

// The move_character record: target type, move type, the point, the yaw to
// end on, and the flags the handler stores on the task.
enum class MoveTarget : u32 { Party = 0, Npc = 1 };
enum class MoveType : u32 { ToPoint = 0, AlongPath = 1, Motion = 2, Show = 3 };
constexpr u32 kMoveFlagProbeWalls = 4;

struct MoveCharacterRecord_t {
  /* 0x00 */ ScriptOpRecord_t header;
  /* 0x08 */ be_u32 targetType;
  /* 0x0C */ be_u32 moveType;
  /* 0x10 */ be_f32 x;
  /* 0x14 */ be_f32 y;
  /* 0x18 */ be_f32 z;
  /* 0x1C */ be_f32 yaw;
  /* 0x20 */ be_u32 param;
  /* 0x24 */ be_u32 entry;
  /* 0x28 */ be_u32 flags;
  /* 0x2C */ be_u32 callbackVar;
};
REX_STATIC_ASSERT_SIZE(MoveCharacterRecord_t, 0x30);
static_assert(offsetof(MoveCharacterRecord_t, targetType) == 0x08);
static_assert(offsetof(MoveCharacterRecord_t, x) == 0x10);
static_assert(offsetof(MoveCharacterRecord_t, yaw) == 0x1C);
static_assert(offsetof(MoveCharacterRecord_t, entry) == 0x24);
static_assert(offsetof(MoveCharacterRecord_t, flags) == 0x28);

struct MoveCharacterCall_t {
  MoveCharacterRecord_t record;
  be_u32 recordAddress;
};

u32 g_moveCharacterCall = 0;

u32 MoveCharacterCall() {
  if (!g_moveCharacterCall)
    g_moveCharacterCall = mem::SystemAlloc(
        static_cast<u32>(sizeof(MoveCharacterCall_t)), kTextAlignment);
  return g_moveCharacterCall;
}

// The steady step of a walk at speed 1.0 is 1.46 units a tick, and 0.88 for
// the models the engine slows to 0.6.
constexpr f32 kWalkSlowestUnitsPerTick = 0.85f;
constexpr f32 kWalkSlowestSpeed = 1.0f;

// A walk WalkEntry was asked for, by script task and entry id. Engine thread
// only.
struct Walk {
  Vec3 target{};
  std::optional<f32> yaw; // radians
  bool issued = false;
  u64 deadline = 0; // tick count
};
std::unordered_map<u64, std::unordered_map<u32, Walk>> g_walks;

bool IssueWalk(Script &script, u32 id, const NpcTask &npc, Walk &walk) {
  const Vec3 from = npc.Position();
  const f32 dx = walk.target[0] - from[0];
  const f32 dz = walk.target[2] - from[2];
  const f32 yaw = walk.yaw ? *walk.yaw : std::atan2(dx, dz);
  if (!script.MoveCharacter(id, walk.target, yaw))
    return false;
  const f32 speed = std::max(npc.WalkSpeed(), kWalkSlowestSpeed);
  const f32 expected =
      std::sqrt(dx * dx + dz * dz) / (kWalkSlowestUnitsPerTick * speed);
  walk.issued = true;
  walk.deadline =
      TickCount() +
      std::max(Script::kWalkTimeoutFloorTicks,
               static_cast<u64>(expected * Script::kWalkTimeoutSlack));
  return true;
}

void SettleWalk(NpcTask npc, SceneEntry entry) {
  SyncPlacement(npc, entry);
  npc.EndWalk();
}

// Forgets the entry's walk, settling the NPC when the walk was under way.
void DropWalk(u64 script, u32 id, const NpcTask &npc, SceneEntry entry) {
  const auto it = g_walks.find(script);
  if (it == g_walks.end())
    return;
  const auto walk = it->second.find(id);
  if (walk == it->second.end())
    return;
  if (walk->second.issued)
    SettleWalk(npc, entry);
  it->second.erase(walk);
}

EntryResult Took(bool done) {
  return done ? EntryResult::kDone : EntryResult::kGone;
}

} // namespace

StemResult Script::ParseName(std::string_view stem, AreaCategory &category,
                             u32 &combinedNum) {
  const std::string s = rex::string::utf8_lower_ascii(stem);

  if (s.size() < kPrefixLength)
    return StemResult::Malformed;
  const std::string prefix = s.substr(0, kPrefixLength);
  if (prefix == "wc" || prefix == "wd" || prefix == "eb" || prefix == "bt")
    return StemResult::Unsupported;
  if (s.size() != kStemLength)
    return StemResult::Malformed;

  if (prefix == "bg" || prefix == "dg") {
    if (!IsDigit(s[2]) || !IsDigit(s[3]) || s[4] != '_' || !IsDigit(s[5]) ||
        !IsDigit(s[6]))
      return StemResult::Malformed;
    category = prefix == "bg" ? AreaCategory::Bg : AreaCategory::Dg;
    combinedNum = TwoDigits(s, 2) * kAreaDivisor + TwoDigits(s, 5);
    return StemResult::Ok;
  }

  if (prefix == "bi") {
    if (!IsDigit(s[2]) || !IsDigit(s[3]) || s[4] < 'a' || s[4] > 'z' ||
        !IsDigit(s[5]) || !IsDigit(s[6]))
      return StemResult::Malformed;
    category = AreaCategory::Bi;
    combinedNum = TwoDigits(s, 2) * kIndoorAreaScale +
                  static_cast<u32>(s[4] - 'a') * kAreaDivisor +
                  TwoDigits(s, 5);
    return StemResult::Ok;
  }

  return StemResult::Malformed;
}

u32 Script::AreaBGM() const {
  const auto *self = Self<Script_t>();
  return self ? SceneFile(static_cast<u32>(self->header)).AreaBGM() : 0;
}

std::u16string Script::DrawableText(std::string_view utf8, bool lines,
                                    bool *altered) {
  std::u16string out;
  size_t at = 0;
  bool changed = false;
  while (at < utf8.size()) {
    const char32_t point = NextCodePoint(utf8, at);
    if (point == U'#' || point == U'$' || point == U'>' || point == U'\r') {
      changed = true;
      continue;
    }
    if (point == U'\n') {
      out.push_back(lines ? u'\n' : u' ');
    } else if ((point >= kFirstASCII && point <= kLastASCII) ||
               (point >= kFirstLatin1 && point <= kLastLatin1)) {
      out.push_back(static_cast<char16_t>(point));
    } else {
      out.push_back(kMissingGlyph);
      changed = true;
    }
  }
  if (altered && changed)
    *altered = true;
  return out;
}

std::vector<std::u16string> Script::TextPages(std::string_view utf8,
                                              bool *altered) {
  const std::u16string text = DrawableText(utf8, true, altered);
  std::vector<std::u16string> pages;
  std::u16string page;
  u32 rows = 0;
  size_t col = 0;

  const auto flush = [&] {
    std::u16string trimmed = Trimmed(page);
    if (!trimmed.empty())
      pages.push_back(std::move(trimmed));
    page.clear();
    rows = 0;
    col = 0;
  };

  size_t at = 0;
  while (at < text.size()) {
    if (text[at] == u'\n') {
      ++at;
      if (rows == 0)
        continue;
      if (rows + 1 > kPageRows) {
        flush();
      } else {
        ++rows;
        col = 0;
        page.push_back(u'\n');
      }
      continue;
    }
    if (text[at] == u' ') {
      ++at;
      continue;
    }

    size_t end = at;
    while (end < text.size() && text[end] != u' ' && text[end] != u'\n')
      ++end;
    std::u16string_view word(text.data() + at, end - at);
    at = end;

    bool first = true;
    while (!word.empty()) {
      const size_t take = std::min(word.size(), kRowChars);
      size_t gap = first && !page.empty() && page.back() != u'\n' ? 1 : 0;
      if (rows == 0)
        rows = 1;
      if (col > 0 && col + gap + take > kRowChars) {
        if (rows + 1 > kPageRows) {
          flush();
          rows = 1;
          gap = 0;
        } else {
          ++rows;
          col = 0;
        }
      }
      if (page.size() + gap + take > kTextPageChars) {
        flush();
        rows = 1;
        gap = 0;
      }
      if (gap) {
        page.push_back(u' ');
        if (col > 0)
          ++col;
      }
      page.append(word.substr(0, take));
      col += take;
      word.remove_prefix(take);
      first = false;
    }
  }
  flush();
  return pages;
}

std::u16string Script::OptionText(std::string_view utf8, bool *altered) {
  std::u16string text = Trimmed(DrawableText(utf8, false, altered));
  if (text.size() > kOptionChars)
    text.resize(kOptionChars);
  return text;
}

bool Script::OpenText(const Text &text,
                      std::optional<std::string_view> speaker,
                      u32 speakerModel) {
  CloseText();
  if (text.messages.size() > kTextMaxMessages ||
      text.options.size() > kChoiceMaxOptions)
    return false;

  const std::u16string plate = speaker ? PlateText(*speaker) : std::u16string();

  std::vector<std::array<std::u16string, kPageRows>> pages;
  for (const std::u16string &page : text.messages)
    pages.push_back(PageRows(page));
  if (text.choiceFollows && !pages.empty()) {
    auto &rows = pages.back();
    const auto last = std::find_if(
        rows.rbegin(), rows.rend(),
        [](const std::u16string &row) { return !row.empty(); });
    (last == rows.rend() ? rows.front() : *last) += kChoiceFollowsCode;
  }

  const u32 records = static_cast<u32>(
      (text.messages.size() + text.options.size()) * sizeof(MessageRecord_t));
  u32 bytes = records + StringBytes(plate);
  for (const auto &rows : pages)
    for (const std::u16string &row : rows)
      bytes += StringBytes(row);
  for (const std::u16string &line : text.options)
    bytes += StringBytes(line);

  const u32 block = mem::SystemAlloc(bytes, kTextAlignment);
  if (!block)
    return false;
  mem::Zero(block, bytes);

  TextState &live = LiveText();
  live.block = block;
  live.messages = block;
  live.messageCount = static_cast<u32>(text.messages.size());
  live.options =
      block + live.messageCount * static_cast<u32>(sizeof(MessageRecord_t));
  live.optionCount = static_cast<u32>(text.options.size());

  u32 cursor = block + records;
  for (u32 i = 0; i < live.messageCount; ++i) {
    auto *record = mem::at<MessageRecord_t>(live.messages) + i;
    record->id = kTextIdFirst + i;
    const auto &rows = pages[i];
    record->line1 = PutString(cursor, rows[0]);
    if (!rows[1].empty() || !rows[2].empty())
      record->line2 = PutString(cursor, rows[1]);
    if (!rows[2].empty())
      record->line3 = PutString(cursor, rows[2]);
    record->speaker = speakerModel;
  }
  for (u32 i = 0; i < live.optionCount; ++i) {
    auto *record = mem::at<MessageRecord_t>(live.options) + i;
    record->id = kChoiceGroupId + i;
    record->line1 = PutString(cursor, text.options[i]);
  }
  if (speaker)
    live.plate = PutString(cursor, plate);
  return true;
}

void Script::CloseText() {
  TextState &live = LiveText();
  if (live.block)
    mem::SystemFree(live.block);
  live = TextState{};
}

u32 Script::WriteMessageRecord(u32 id, std::u16string_view page) {
  const std::array<std::u16string, kPageRows> rows = PageRows(page);
  u32 bytes = static_cast<u32>(sizeof(MessageRecord_t));
  for (const std::u16string &row : rows)
    bytes += StringBytes(row);
  const u32 block = mem::SystemAlloc(bytes, kTextAlignment);
  if (!block)
    return 0;
  mem::Zero(block, bytes);
  auto *record = mem::at<MessageRecord_t>(block);
  record->id = id;
  u32 cursor = block + static_cast<u32>(sizeof(MessageRecord_t));
  record->line1 = PutString(cursor, rows[0]);
  if (!rows[1].empty() || !rows[2].empty())
    record->line2 = PutString(cursor, rows[1]);
  if (!rows[2].empty())
    record->line3 = PutString(cursor, rows[2]);
  return block;
}

void Script::BuildName(char *out, size_t cap, u32 cat, u32 num) {
  if (cap == 0)
    return;
  out[0] = '\0';
  const u32 hi = num / 100u;
  const u32 lo = num % 100u;
  const auto area = static_cast<AreaCategory>(cat);
  switch (area) {
  case AreaCategory::Gr:
    std::snprintf(out, cap, "gr%02u_%02u", hi, lo);
    break;
  case AreaCategory::Bg:
    std::snprintf(out, cap, "bg%02u_%02u", hi, lo);
    break;
  case AreaCategory::Dg:
    std::snprintf(out, cap, "dg%02u_%02u", hi, lo);
    break;
  case AreaCategory::Wc:
    std::snprintf(out, cap, "wc%02u_%02u", hi, lo);
    break;
  case AreaCategory::Eb:
    std::snprintf(out, cap, "eb%02u_%02u", hi, lo);
    break;
  case AreaCategory::Sp:
    std::snprintf(out, cap, "sp%02u_%02u", hi, lo);
    break;
  case AreaCategory::Bt:
    std::snprintf(out, cap, "bt%02u_%02u", hi, lo);
    break;
  case AreaCategory::Bi:
    // The 'a' at out[4] is stepped by (num % 10000) / 100.
    std::snprintf(out, cap, "bi%02ua%02u", num / 10000u, lo);
    if (cap > 4 && out[4])
      out[4] = static_cast<char>(out[4] + (num % 10000u) / 100u);
    break;
  case AreaCategory::Wd:
    // The 'a' at out[3] is stepped by hi, skipping 'l'.
    std::snprintf(out, cap, "wd_a%02u", lo + 1u);
    if (cap > 3 && out[3]) {
      unsigned c = static_cast<unsigned char>(out[3]) + hi;
      if (c >= 'l')
        ++c;
      out[3] = static_cast<char>(c);
    }
    break;
  default:
    break;
  }
}

u32 ScaOp::Group() const {
  const auto *self = Self<ScaOp_t>();
  return self ? static_cast<u32>(self->group) : 0;
}

u32 Script::Category() const {
  const auto *self = Self<Script_t>();
  return self ? static_cast<u32>(self->category) : 0;
}

u32 Script::CombinedNum() const {
  const auto *self = Self<Script_t>();
  return self ? static_cast<u32>(self->combinedNum) : 0;
}

u32 Script::Area() const { return CombinedNum() / 100u; }

u32 Script::Sub() const { return CombinedNum() % 100u; }

ScaOp Script::CurrentOp() const {
  const auto *self = Self<Script_t>();
  return ScaOp(self ? static_cast<u32>(self->pc) : 0);
}

bool Script::Busy() const {
  const auto *self = Self<Script_t>();
  return self && static_cast<u32>(self->state) != 0;
}

std::optional<u32> Script::LocalVar(u32 index) const {
  const auto *self = Self<Script_t>();
  if (!self || index >= kLocalVarCount || !self->locals)
    return std::nullopt;
  const auto *word = mem::try_at<const be_u32>(
      static_cast<u32>(self->locals) + index * sizeof(be_u32));
  if (!word)
    return std::nullopt;
  return static_cast<u32>(*word);
}

bool Script::SetLocalVar(u32 index, u32 value) {
  const auto *self = Self<Script_t>();
  if (!self || index >= kLocalVarCount || !self->locals)
    return false;
  return mem::try_store<u32>(
      static_cast<u32>(self->locals) + index * sizeof(be_u32), value);
}

bool Script::SetNextStage(u32 category, u32 combinedNum) {
  auto *self = Self<Script_t>();
  if (!self)
    return false;
  self->nextCategory = category;
  self->nextCombinedNum = combinedNum;
  return true;
}

bool Script::EnterWarpedState() {
  auto *self = Self<Script_t>();
  if (!self)
    return false;
  self->state = kStateWarped;
  self->nextState = kStateIdle;
  return true;
}

u32 Script::EntryId() const {
  const auto *self = Self<Script_t>();
  return self ? SceneEntry(static_cast<u32>(self->entry)).Id() : 0;
}

u32 Script::Entry() const {
  const auto *self = Self<Script_t>();
  return self ? static_cast<u32>(self->entry) : 0;
}

u32 Script::Block() const {
  const auto *self = Self<Script_t>();
  return self ? static_cast<u32>(self->block) : 0;
}

u32 Script::BlockCodeStart() const {
  return SceneBlock(Block()).CodeStart();
}

u32 Script::BlockCodeSize() const {
  return SceneBlock(Block()).CodeSize();
}

u32 Script::BlockStart() const {
  const auto *self = Self<Script_t>();
  return self ? static_cast<u32>(self->blockStart) : 0;
}

u32 Script::BlockSize() const {
  const auto *self = Self<Script_t>();
  return self ? static_cast<u32>(self->blockSize) : 0;
}

bool Script::SetProgram(u32 start, u32 size, u32 currentOp) {
  auto *self = Self<Script_t>();
  if (!self)
    return false;
  self->blockStart = start;
  self->blockSize = size;
  self->pc = currentOp;
  return true;
}

bool Script::ClearPhase() {
  auto *self = Self<Script_t>();
  if (!self)
    return false;
  self->phase = 0u;
  return true;
}

engine::SceneFile Script::Scene() const {
  const auto *self = Self<Script_t>();
  return engine::SceneFile(self ? static_cast<u32>(self->scene) : 0);
}

SceneEntry Script::FindEntry(u32 id) const {
  SceneEntry entry = Scene().FirstEntry();
  for (u32 n = 0; entry && n < kMaxEntryWalk; ++n, entry = entry.Next())
    if (entry.Id() == id)
      return entry;
  return SceneEntry();
}

std::vector<u32> Script::EntryIds() const {
  std::vector<u32> ids;
  SceneEntry entry = Scene().FirstEntry();
  for (u32 n = 0; entry && n < kMaxEntryWalk; ++n, entry = entry.Next())
    ids.push_back(entry.Id());
  return ids;
}

std::optional<SceneEntryType> Script::EntryType(u32 id) const {
  const auto live = Resolve(*this, id);
  if (!live)
    return std::nullopt;
  return live->type;
}

std::optional<bool> Script::EntryVisible(u32 id) const {
  const auto live = Resolve(*this, id);
  if (!live)
    return std::nullopt;
  if (HiddenId(UID(), id) || PendingId(UID(), id))
    return false;
  switch (live->type) {
  case SceneEntryType::Spawn:
    return NpcTask(live->runtime).Visible();
  case SceneEntryType::Link:
    return (GimmickTask(live->runtime).Flags() & kTaskFlagHidden) == 0;
  default:
    return true;
  }
}

std::optional<Vec3> Script::EntryPosition(u32 id) const {
  const auto live = Resolve(*this, id);
  if (!live)
    return std::nullopt;
  if (PendingId(UID(), id))
    return live->entry.Position();
  switch (live->type) {
  case SceneEntryType::Spawn:
    return NpcTask(live->runtime).Position();
  case SceneEntryType::Link:
    if (const auto part = GimmickTask(live->runtime).Position())
      return part;
    return live->entry.Position();
  default:
    return live->entry.Position();
  }
}

std::optional<f32> Script::EntryFacing(u32 id) const {
  const auto live = Resolve(*this, id);
  if (!live)
    return std::nullopt;
  if (PendingId(UID(), id))
    return live->entry.Facing() * kRadiansToDegrees;
  switch (live->type) {
  case SceneEntryType::Spawn:
    return NpcTask(live->runtime).Yaw() * kRadiansToDegrees;
  case SceneEntryType::Link:
    if (const auto yaw = GimmickTask(live->runtime).Yaw())
      return *yaw * kRadiansToDegrees;
    return live->entry.Facing() * kRadiansToDegrees;
  case SceneEntryType::Box:
  case SceneEntryType::Warp:
    return live->entry.Facing() * kRadiansToDegrees;
  case SceneEntryType::Zone:
    return live->entry.Facing();
  default:
    return std::nullopt;
  }
}

std::optional<u32> Script::EntryModel(u32 id) const {
  const auto live = Resolve(*this, id);
  if (!live || live->type != SceneEntryType::Spawn)
    return std::nullopt;
  return NpcTask(live->runtime).Model();
}

std::optional<f32> Script::EntryRadius(u32 id) const {
  const auto live = Resolve(*this, id);
  if (!live || live->type != SceneEntryType::Zone)
    return std::nullopt;
  return live->entry.Radius();
}

std::optional<SceneMovement> Script::EntryMovement(u32 id) const {
  const auto live = Resolve(*this, id);
  if (!live || live->type != SceneEntryType::Spawn)
    return std::nullopt;
  const NpcTask npc(live->runtime);
  SceneMovement movement;
  if (HiddenId(UID(), id) || !npc.Visible() ||
      npc.MoveMode() == SceneMoveMode::Stand)
    return movement;
  if (npc.MoveMode() != SceneMoveMode::Wander ||
      npc.MoveArea() != SceneMoveArea::Circle)
    return std::nullopt;
  movement.mode = SceneMoveMode::Wander;
  movement.area = SceneMoveArea::Circle;
  movement.radius = live->entry.Radius();
  const f32 step = std::round((npc.WalkSpeed() - SceneMovement::kSpeedBase) /
                              SceneMovement::kSpeedPerStep);
  movement.speedStep = static_cast<u32>(
      std::clamp(step, 0.0f, static_cast<f32>(SceneMovement::kSpeedStepMax)));
  movement.pauseLevel = npc.PauseLevel();
  return movement;
}

EntryResult Script::HideEntry(u32 id) {
  auto live = Resolve(*this, id);
  if (!live)
    return EntryResult::kGone;
  if (HiddenId(UID(), id))
    return EntryResult::kUnchanged;
  switch (live->type) {
  case SceneEntryType::Spawn:
    if (PendingId(UID(), id)) {
      g_hidden[UID()].emplace(id, 0);
      return EntryResult::kDone;
    }
    SyncPlacement(NpcTask(live->runtime), live->entry);
    g_hidden[UID()].emplace(id, 0);
    CharApplyEntry(Address(), live->entry.Address());
    return EntryResult::kDone;
  case SceneEntryType::Box:
    g_hidden[UID()].emplace(id, 0);
    SetBoxDisabled(live->runtime, true);
    return EntryResult::kDone;
  case SceneEntryType::Zone:
    g_hidden[UID()].emplace(id, 0);
    return EntryResult::kDone;
  case SceneEntryType::Link: {
    GimmickTask chest(live->runtime);
    g_hidden[UID()].emplace(id, chest.Visible());
    chest.SetFlag(kTaskFlagHidden, true);
    return EntryResult::kDone;
  }
  default:
    return EntryResult::kWrongType;
  }
}

EntryResult Script::ShowEntry(u32 id) {
  auto live = Resolve(*this, id);
  if (!live)
    return EntryResult::kGone;
  const bool hidden = HiddenId(UID(), id);
  if (live->type == SceneEntryType::Spawn && PendingId(UID(), id)) {
    if (!hidden)
      return EntryResult::kUnchanged;
    Unhide(UID(), id);
    return EntryResult::kDone;
  }
  if (live->type == SceneEntryType::Spawn) {
    NpcTask npc(live->runtime);
    if (!hidden && npc.Visible())
      return EntryResult::kUnchanged;
    if (hidden)
      Unhide(UID(), id);
    SyncPlacement(npc, live->entry);
    npc.SetFlag(kTaskFlagHidden, false);
    CharApplyEntry(Address(), live->entry.Address());
    return Took(npc.Shown());
  }
  if (!hidden)
    return EntryResult::kUnchanged;
  switch (live->type) {
  case SceneEntryType::Box:
    Unhide(UID(), id);
    SetBoxDisabled(live->runtime, false);
    return EntryResult::kDone;
  case SceneEntryType::Zone:
    Unhide(UID(), id);
    return EntryResult::kDone;
  case SceneEntryType::Link: {
    GimmickTask chest(live->runtime);
    const u32 restore = g_hidden[UID()][id];
    Unhide(UID(), id);
    chest.SetFlag(kTaskFlagHidden, false);
    if (chest.Visible() != restore)
      chest.SetVisible(restore);
    return EntryResult::kDone;
  }
  default:
    return EntryResult::kWrongType;
  }
}

EntryResult Script::MoveEntry(u32 id, const Vec3 &position) {
  auto live = Resolve(*this, id);
  if (!live)
    return EntryResult::kGone;
  switch (live->type) {
  case SceneEntryType::Spawn: {
    if (PendingId(UID(), id))
      return Took(live->entry.SetPosition(position));
    NpcTask npc(live->runtime);
    if (npc.Carried())
      return EntryResult::kCarried;
    live->entry.SetPosition(position);
    return Took(npc.Teleport(position, !HiddenId(UID(), id)));
  }
  case SceneEntryType::Link: {
    GimmickTask chest(live->runtime);
    if (!chest.HasInstance())
      return EntryResult::kNoModel;
    live->entry.SetPosition(position);
    return Took(chest.SetPosition(position));
  }
  case SceneEntryType::Box:
  case SceneEntryType::Zone:
  case SceneEntryType::Warp:
    return Took(live->entry.SetPosition(position));
  default:
    return EntryResult::kWrongType;
  }
}

EntryResult Script::FaceEntry(u32 id, f32 degrees) {
  auto live = Resolve(*this, id);
  if (!live)
    return EntryResult::kGone;
  const f32 radians = degrees * kDegreesToRadians;
  switch (live->type) {
  case SceneEntryType::Spawn: {
    if (PendingId(UID(), id))
      return Took(live->entry.SetFacing(radians));
    NpcTask npc(live->runtime);
    if (npc.Carried())
      return EntryResult::kCarried;
    live->entry.SetFacing(radians);
    return Took(npc.SetYaw(radians));
  }
  case SceneEntryType::Link: {
    GimmickTask chest(live->runtime);
    if (!chest.HasInstance())
      return EntryResult::kNoModel;
    live->entry.SetFacing(radians);
    return Took(chest.SetYaw(radians));
  }
  default:
    return EntryResult::kWrongType;
  }
}

EntryResult Script::MovementEntry(u32 id, const SceneMovement &movement) {
  auto live = Resolve(*this, id);
  if (!live)
    return EntryResult::kGone;
  if (live->type != SceneEntryType::Spawn)
    return EntryResult::kWrongType;
  if (HiddenId(UID(), id))
    return EntryResult::kHidden;
  if (PendingId(UID(), id))
    return EntryResult::kSpawning;
  NpcTask npc(live->runtime);
  if (!npc.Steerable())
    return EntryResult::kNotSteerable;
  SceneBlock block(EvaluateConditions(Address(), live->entry.Address()));
  if (!block)
    return EntryResult::kGone;
  DropWalk(UID(), id, npc, live->entry);
  if (movement.mode != SceneMoveMode::Stand) {
    block.SetRenderFlags(movement.RenderFlags(block.RenderFlags()));
    block.SetInteractionRadius(movement.radius);
  }
  block.SetSpawnMode(movement.SpawnMode());
  SyncPlacement(npc, live->entry);
  CharApplyEntry(Address(), live->entry.Address());
  if (Busy() && EntryId() == id)
    npc.HoldForTalk();
  return EntryResult::kDone;
}

std::optional<bool> Script::EntryWandering(u32 id) const {
  const auto live = Resolve(*this, id);
  if (!live)
    return std::nullopt;
  if (live->type != SceneEntryType::Spawn || HiddenId(UID(), id))
    return false;
  return NpcTask(live->runtime).MoveMode() == SceneMoveMode::Wander;
}

bool Script::MoveCharacter(u32 entryId, const Vec3 &target, f32 yaw) {
  auto *self = Self<Script_t>();
  const u32 call = MoveCharacterCall();
  auto *words = mem::try_at<MoveCharacterCall_t>(call);
  if (!self || !words)
    return false;
  mem::Zero(call, static_cast<u32>(sizeof(MoveCharacterCall_t)));
  MoveCharacterRecord_t &record = words->record;
  record.header.opcode = static_cast<u32>(SceneOp::MoveCharacter);
  record.header.size = static_cast<u32>(sizeof(MoveCharacterRecord_t));
  record.targetType = static_cast<u32>(MoveTarget::Npc);
  record.moveType = static_cast<u32>(MoveType::ToPoint);
  record.x = target[0];
  record.y = target[1];
  record.z = target[2];
  record.yaw = yaw;
  record.entry = entryId;
  record.flags = kMoveFlagProbeWalls;
  words->recordAddress = call;

  // The handler asks for the player to be held as a conversation holds it,
  // which only the end of a script undoes.
  const u32 hold = static_cast<u32>(self->playerHoldPending);
  OpMoveCharacter(Address(),
                  call + static_cast<u32>(sizeof(MoveCharacterRecord_t)));
  self->playerHoldPending = hold;
  return NpcTask(FindEntry(entryId).Runtime()).Walking();
}

EntryResult Script::WalkEntry(u32 id, const Vec3 &target,
                              std::optional<f32> facing) {
  const auto live = Resolve(*this, id);
  if (!live)
    return EntryResult::kGone;
  if (live->type != SceneEntryType::Spawn)
    return EntryResult::kWrongType;
  if (HiddenId(UID(), id))
    return EntryResult::kHidden;
  if (PendingId(UID(), id))
    return EntryResult::kSpawning;
  const NpcTask npc(live->runtime);
  if (!npc.Steerable())
    return EntryResult::kNotSteerable;
  Walk walk;
  walk.target = target;
  if (facing)
    walk.yaw = *facing * kDegreesToRadians;
  if (!Busy() && !IssueWalk(*this, id, npc, walk))
    return EntryResult::kGone;
  g_walks[UID()][id] = walk;
  return EntryResult::kDone;
}

bool Script::EntryWalking(u32 id) const {
  const auto it = g_walks.find(UID());
  return it != g_walks.end() && it->second.contains(id);
}

void Script::PollWalks() {
  if (g_walks.empty())
    return;
  Script script = Game::Get().ScriptManTask().Script();
  const auto it = g_walks.find(script.UID());
  if (it == g_walks.end()) {
    g_walks.clear();
    return;
  }
  const bool busy = script.Busy();
  const u64 tick = TickCount();
  for (auto walk = it->second.begin(); walk != it->second.end();) {
    const auto live = Resolve(script, walk->first);
    bool done = !live || live->type != SceneEntryType::Spawn;
    if (!done) {
      NpcTask npc(live->runtime);
      Walk &state = walk->second;
      if (!state.issued) {
        done = !busy && !(npc.Steerable() &&
                          IssueWalk(script, walk->first, npc, state));
      } else if (busy || !npc.Walking() || tick >= state.deadline) {
        SettleWalk(npc, live->entry);
        done = true;
      } else if (!state.yaw && npc.Turning()) {
        npc.SetWalkYaw(npc.Yaw());
      }
    }
    walk = done ? it->second.erase(walk) : std::next(walk);
  }
  if (it->second.empty())
    g_walks.erase(it);
}

void Script::ClearWalks(const Script &script) {
  if (script.UID())
    g_walks.erase(script.UID());
}

void Script::ResetHostState() {
  g_hidden.clear();
  g_loaded.clear();
  g_added.clear();
  g_pending.clear();
  g_liveText = TextState{};
  g_labels.clear();
  g_moveCharacterCall = 0;
  g_walks.clear();
}

bool Script::HoldEntryForTalk(u32 id) {
  const auto live = Resolve(*this, id);
  if (!live || live->type != SceneEntryType::Spawn)
    return false;
  NpcTask npc(live->runtime);
  DropWalk(UID(), id, npc, live->entry);
  return npc.HoldForTalk();
}

bool Script::EntryHidden(const Script &script, u32 entry) {
  if (g_hidden.empty() && g_pending.empty())
    return false;
  const u32 id = mem::try_load<u32>(entry);
  return HiddenId(script.UID(), id) || PendingId(script.UID(), id);
}

void Script::ClearHidden(const Script &script) {
  if (script.UID())
    g_hidden.erase(script.UID());
}

bool Script::AddNPC(const DefinedEntry &e) {
  auto *self = Self<Script_t>();
  const engine::ScriptManTask root = Game::Get().ScriptManTask();
  if (!self || e.definition.kind != EntryKind::Npc || e.id == 0 ||
      e.definition.model == 0 || !g_loaded.contains(UID()) ||
      root.Script().UID() != UID() || root.SceneState() != kSceneStateIdle ||
      static_cast<u32>(self->cleanedUp) != 0 || FindEntry(e.id))
    return false;

  SceneFile scene = Scene();
  SceneEntry tail;
  u32 walked = 0;
  for (SceneEntry at = scene.FirstEntry(); at && walked < kMaxEntryWalk;
       ++walked, at = at.Next())
    tail = at;
  if (!scene || walked >= kMaxEntryWalk)
    return false;

  constexpr u32 kBytes = SceneImage::kLinkedNPCBytes;
  const u32 record = mem::TitleAlloc(kBytes);
  const std::vector<u8> bytes = SceneImage::WriteLinkedNPC(e, record);
  u8 *target = mem::try_at<u8>(record);
  if (!target || !mem::readable(record, kBytes) ||
      bytes.size() != kBytes) {
    mem::TitleFree(record);
    return false;
  }
  std::memcpy(target, bytes.data(), bytes.size());

  const NpcTask npc = NpcTask::Create(record, e.id, e.definition.model);
  if (!npc) {
    mem::TitleFree(record);
    return false;
  }
  SceneEntry(record).SetRuntime(npc.Address());
  if (tail)
    tail.SetNext(record);
  else
    scene.SetFirstEntry(record);
  self->entryCount = static_cast<u32>(self->entryCount) + 1;
  g_added[UID()].push_back(record);
  g_pending[UID()].insert(e.id);
  return true;
}

void Script::PollAdded() {
  if (g_pending.empty())
    return;
  const Script script = Game::Get().ScriptManTask().Script();
  const auto it = g_pending.find(script.UID());
  if (it == g_pending.end())
    return;
  std::unordered_set<u32> &pending = it->second;
  for (auto id = pending.begin(); id != pending.end();) {
    const SceneEntry entry = script.FindEntry(*id);
    const NpcTask npc(entry.Runtime());
    if (!entry || !npc.BuiltFrom(entry.Address())) {
      id = pending.erase(id);
      continue;
    }
    if (!npc.Initialized()) {
      ++id;
      continue;
    }
    id = pending.erase(id);
    CharApplyEntry(script.Address(), entry.Address());
  }
  if (pending.empty())
    g_pending.erase(it);
}

bool Script::EntryPending(const Script &script, u32 entry) {
  if (g_pending.empty())
    return false;
  return PendingId(script.UID(), mem::try_load<u32>(entry));
}

void Script::MarkLoaded(const Script &script) {
  if (script.UID())
    g_loaded.insert(script.UID());
}

void Script::ReapplyHidden() const {
  const auto it = g_hidden.find(UID());
  if (it == g_hidden.end())
    return;
  for (const auto &entry : it->second) {
    const auto live = Resolve(*this, entry.first);
    if (live && live->type == SceneEntryType::Link)
      GimmickTask(live->runtime).SetFlag(kTaskFlagHidden, true);
  }
}

engine::MapTask Script::Map() const {
  const auto *self = Self<Script_t>();
  return engine::MapTask(self ? static_cast<u32>(self->mapTask) : 0);
}

bool Script::SetScene(u32 address) {
  auto *self = Self<Script_t>();
  if (!self)
    return false;
  self->scene = address;
  return true;
}

std::vector<SceneTeam> Script::Teams() const {
  std::vector<SceneTeam> teams;
  const auto *self = Self<Script_t>();
  const auto *emit = mem::try_at<const EneEmit_t>(
      self ? static_cast<u32>(self->eneEmit) : 0);
  if (!emit || static_cast<u32>(emit->team.loadState) != kTeamsLoaded)
    return teams;
  const auto *header =
      mem::try_at<const TeamFileHeader_t>(static_cast<u32>(emit->team.teams));
  if (!header)
    return teams;

  const u32 count = header->teamCount;
  u32 at = header->firstTeam;
  while (teams.size() < count && teams.size() < kMaxTeamWalk) {
    const auto *record = mem::try_at<const TeamRecord_t>(at);
    if (!record)
      break;
    SceneTeam team;
    team.weight = record->weight;
    u32 member = record->firstMember;
    while (team.enemies.size() < kMaxTeamEnemyWalk) {
      const auto *enemy = mem::try_at<const TeamMemberRecord_t>(member);
      if (!enemy)
        break;
      team.enemies.push_back({static_cast<u32>(enemy->enemy),
                              static_cast<u32>(enemy->slot),
                              static_cast<u32>(enemy->unknown04)});
      member = enemy->nextMember;
    }
    teams.push_back(std::move(team));
    at = record->nextTeam;
  }
  return teams;
}

bool Script::SetTeams(std::span<const u8> file) {
  const auto *self = Self<Script_t>();
  const u32 emitAddress = self ? static_cast<u32>(self->eneEmit) : 0;
  auto *emit = mem::try_at<EneEmit_t>(emitAddress);
  if (!emit || static_cast<u32>(emit->team.loadState) != kTeamsLoaded ||
      file.size() < sizeof(TeamFileHeader_t))
    return false;

  const u32 size = static_cast<u32>(file.size());
  const u32 fresh = mem::TitleAlloc(size);
  u8 *target = mem::try_at<u8>(fresh);
  if (!target || !mem::readable(fresh, size)) {
    mem::TitleFree(fresh);
    return false;
  }
  std::memcpy(target, file.data(), file.size());

  const u32 old = emit->team.teams;
  emit->team.teams = fresh;
  LinkTeams(emitAddress + static_cast<u32>(offsetof(EneEmit_t, team)));
  mem::TitleFree(old);
  return true;
}

bool Script::EnemyReady(u32 id) const {
  const SceneEntry entry = FindEntry(id);
  if (!entry || entry.Type() != SceneEntryType::Enemy)
    return false;
  const auto *party = mem::try_at<const EnePtyTask_t>(entry.Runtime());
  return party && static_cast<u32>(party->firstEnemy) != 0;
}

std::string Script::ScenePath() const {
  const auto *self = Self<Script_t>();
  if (!self)
    return {};
  size_t len = 0;
  while (len < kScenePathCap && self->scenePath[len])
    ++len;
  return std::string(self->scenePath, len);
}

std::string Script::SceneStem() const {
  std::string path = ScenePath();
  const size_t slash = path.find_last_of("\\/");
  if (slash != std::string::npos)
    path.erase(0, slash + 1);
  const size_t dot = path.rfind('.');
  if (dot != std::string::npos)
    path.erase(dot);
  return path;
}

std::string Script::SceneFolder() const {
  const std::string path = ScenePath();
  const size_t file = path.find_last_of("\\/");
  if (file == std::string::npos || file == 0)
    return {};
  const size_t parent = path.find_last_of("\\/", file - 1);
  if (parent == std::string::npos)
    return {};
  return path.substr(parent + 1, file - parent - 1);
}

u32 Script::SearchPointCount() const {
  const auto *self = Self<Script_t>();
  return self ? static_cast<u32>(self->searchPointCount) : 0;
}

engine::SearchPoint Script::SearchPointAt(u32 index) const {
  const auto *self = Self<Script_t>();
  if (!self || index >= static_cast<u32>(self->searchPointCount))
    return engine::SearchPoint();
  const u32 first = static_cast<u32>(self->searchPoints);
  if (!first)
    return engine::SearchPoint();
  return engine::SearchPoint(
      first + index * static_cast<u32>(sizeof(engine::SearchPoint_t)));
}

std::string Script::Name() const {
  if (!Address())
    return {};
  return Name(Category(), CombinedNum());
}

std::string Script::Name(u32 category, u32 combinedNum) {
  char buf[kStageNameCap];
  BuildName(buf, sizeof(buf), category, combinedNum);
  return buf;
}

std::vector<std::string> Script::Names(AreaCategory category) {
  std::vector<std::string> out;
  const u32 cat = static_cast<u32>(category);
  const StageVector *vec = StageVectorAt(cat);
  if (!vec)
    return out;
  std::unordered_set<std::string> seen;
  for (size_t i = 0; i < vec->size(); ++i) {
    const auto *rec = vec->TryAt(i);
    if (!rec)
      continue;
    std::string name = Name(cat, static_cast<u32>(rec->combinedNum));
    if (!name.empty() && seen.insert(name).second)
      out.push_back(std::move(name));
  }
  return out;
}

std::string Script::DisplayName() const {
  return Address() ? DisplayName(Category(), CombinedNum()) : std::string{};
}

std::string Script::DisplayName(u32 category, u32 combinedNum) {
  return StageDisplayName(category, combinedNum);
}

} // namespace bd::engine

// The top of the dispatch loop, with the instruction record in r8 and the
// script task in r31. Every pass of a block and every later frame of an
// instruction that takes time comes through here.
REX_MIDASM_HOOK(bdScriptOpDispatchHook,
                (u32 script, u32 record)) {
  bd::engine::OnScriptOpDispatch(script, record);
}
REX_MIDASM_AT(bdScriptOpDispatchHook, 0x821ADD48, before, r31, r8);

REX_DETOUR(bdScriptExecute, u32, (u32 script, u32 mode)) {
  u32 result = 0;
  if (bd::engine::LuaRunner::Get().Execute(bd::engine::Script(script), mode,
                                           result))
    return result;
  result = original(script, mode);
  bd::engine::AfterScriptExecute();
  return result;
}

namespace bd::engine {

u32 Script::ExecuteStock(u32 script, u32 mode) {
  const u32 result = bdScriptExecute_rex_detour::original(script, mode);
  AfterScriptExecute();
  return result;
}

} // namespace bd::engine

// A block ending while Lua still has instructions to run must not tear the
// dialog down. The one call of this is inside bdScriptExecute, and what
// follows it there is safe to repeat.
REX_EXTERN(__imp__bdScriptPostExecute);
REX_HOOK_RAW(bdScriptPostExecute) {
  if (bd::engine::LuaRunner::Get().HoldsTeardown(
          bd::engine::Script(ctx.r3.u32))) {
    ctx.r3.u64 = 0;
    return;
  }
  __imp__bdScriptPostExecute(ctx, base);
}

// Where the scene buffer is freed, for the unload and for a Script destroyed
// without one such as a return to the title. A stage that is still on the same
// address afterward would otherwise keep entities and functions that belong to
// the buffer that is gone.
REX_DETOUR(bdScriptResourceFree, u32, (u32 script)) {
  const bd::engine::Script task(script);
  bd::engine::LuaEntries::Get().OnSceneFreed(task);
  bd::engine::Script::ClearHidden(task);
  bd::engine::Script::ClearWalks(task);
  bd::engine::FreeLabels(task);
  const u32 result = original(script);
  bd::engine::FreeAdded(task);
  return result;
}

// bdScriptEntityUpdateAll applies every NPC entry at the end of a
// conversation, which would place an NPC AddNPC added before its model is
// loaded.
REX_EXTERN(__imp__bdScriptCharApplyEntry);
REX_HOOK_RAW(bdScriptCharApplyEntry) {
  if (bd::engine::Script::EntryPending(bd::engine::Script(ctx.r3.u32),
                                       ctx.r4.u32))
    return;
  __imp__bdScriptCharApplyEntry(ctx, base);
}

REX_MIDASM_HOOK(bdSceneImageSwapHook,
                (u32 script, u32 binarySlot)) {
  bd::engine::SwapSceneImage(script, binarySlot);
}
REX_MIDASM_AT(bdSceneImageSwapHook, 0x821A9060, before, r23, r31);

// Takes every entry Lua hid out of each search and refresh by reporting no
// block for it, which the callers read as an inactive entry. One branch while
// nothing is hidden.
REX_EXTERN(__imp__bdScriptEvaluateConditions);
REX_HOOK_RAW(bdScriptEvaluateConditions) {
  if (bd::engine::Script::EntryHidden(bd::engine::Script(ctx.r3.u32),
                                      ctx.r4.u32)) {
    ctx.r3.u64 = 0;
    return;
  }
  __imp__bdScriptEvaluateConditions(ctx, base);
}

// The refresh and the global show and hide both rewrite bit kTaskFlagHidden on
// every link task, so a hidden chest takes it back after either.
REX_EXTERN(__imp__bdScriptEntityUpdateAll);
REX_HOOK_RAW(bdScriptEntityUpdateAll) {
  const u32 script = ctx.r3.u32;
  __imp__bdScriptEntityUpdateAll(ctx, base);
  bd::engine::Script(script).ReapplyHidden();
}

REX_EXTERN(__imp__ScriptManTask__SetFieldSuspended);
REX_HOOK_RAW(ScriptManTask__SetFieldSuspended) {
  const bd::engine::ScriptManTask root(ctx.r3.u32);
  __imp__ScriptManTask__SetFieldSuspended(ctx, base);
  root.Script().ReapplyHidden();
}

// The name NpcTask::Draw prints over the head of the NPC the player can talk
// to, which it reads from the model record of the NPC's character.
REX_MIDASM_HOOK(bdNpcHeadNameHook, (PPCRegister &name, u32 npc)) {
  const bd::engine::Script script =
      bd::engine::Game::Get().ScriptManTask().Script();
  const u32 entry = bd::engine::NpcTask(npc).Entry();
  if (const u32 label = bd::engine::EntryLabel(script, entry))
    name.u64 = label;
}
REX_MIDASM_AT(bdNpcHeadNameHook, 0x82220324, after, r6, r31);

REX_HOOK(bdScriptFindMessage, bd::engine::bdScriptFindMessage_hook);
REX_HOOK(bdCharaDisplayName, bd::engine::CharacterName_hook);
