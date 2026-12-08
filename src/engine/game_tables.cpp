/**
 * @file    engine/game_tables.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 * @license   BSD 3-Clause License
 */
#include "engine/game_tables.h"

#include <cstddef>

#include "core/guest_global.h"
#include "core/memory_helpers.h"

namespace bd::engine {

namespace addr {
REX_GUEST_GLOBAL(be_u32, kItemTable, 0x82DC9A98);       // ITEM::TABLE array
REX_GUEST_GLOBAL(be_u32, kItemTableCount, 0x82DC9AA0);  // record count
REX_GUEST_GLOBAL(be_u32, kSkillTable, 0x82DC9AF0);      // SKILL::TABLE array
REX_GUEST_GLOBAL(be_u32, kSkillTableCount, 0x82DC9AF4); // record count
} // namespace addr

namespace {

// Sizes and the id field, from the linear scans in ITEM__TABLE__FindById (the
// item table) and SKILL__TABLE__FindById (the skill table). name is a pointer
// to a wide string.
struct ItemRecord_t {
  /* 0x00 */ u8 _pad00[0x08];
  /* 0x08 */ be_u32 name;
  /* 0x0C */ u8 _pad0C[0x14 - 0x0C];
  /* 0x14 */ be_u32 id;
  /* 0x18 */ u8 _pad18[0x50 - 0x18];
};
static_assert(offsetof(ItemRecord_t, name) == 0x08);
static_assert(offsetof(ItemRecord_t, id) == 0x14);
static_assert(sizeof(ItemRecord_t) == 0x50);

struct SkillRecord_t {
  /* 0x00 */ u8 _pad00[0x08];
  /* 0x08 */ be_u32 name;
  /* 0x0C */ u8 _pad0C[0x14 - 0x0C];
  /* 0x14 */ be_u32 id;
  /* 0x18 */ u8 _pad18[0x64 - 0x18];
};
static_assert(offsetof(SkillRecord_t, name) == 0x08);
static_assert(offsetof(SkillRecord_t, id) == 0x14);
static_assert(sizeof(SkillRecord_t) == 0x64);

// A record count read while the engine is still filling the table can be
// garbage. The shipped tables are on the order of a thousand rows.
constexpr u32 kTableScanCap = 8192;

// The pointer comes out of a table we do not own, so a bad entry must yield an
// empty name rather than a walk off the end of engine memory.
constexpr u32 kMaxNameChars = 128;

template <typename Record, u32 RootAddress, u32 CountAddress>
u32 FindRecord(rex::kernel::GuestGlobal<be_u32, RootAddress> rootGlobal,
               rex::kernel::GuestGlobal<be_u32, CountAddress> countGlobal, u32 id) {
  const u32 root = mem::global_load(rootGlobal);
  const u32 count = mem::global_load(countGlobal);
  if (!root || !count || count > kTableScanCap)
    return 0;
  for (u32 i = 0; i < count; ++i) {
    const u32 rec = root + i * u32(sizeof(Record));
    const auto *p = mem::try_at<const Record>(rec);
    if (!p)
      return 0;
    if (static_cast<u32>(p->id) == id)
      return rec;
  }
  return 0;
}

template <typename Record> std::string NameAt(u32 record) {
  const auto *p = mem::try_at<const Record>(record);
  return GameTables::Name(p ? u32(p->name) : 0);
}

} // namespace

std::string GameTables::Name(u32 stringVA) {
  if (!stringVA)
    return {};
  std::string out;
  for (u32 i = 0; i < kMaxNameChars; ++i) {
    const auto *ch = mem::try_at<const be_u16>(stringVA + i * 2);
    if (!ch)
      break;
    const u16 c = *ch;
    if (!c)
      break;
    // Transliterating rather than dropping keeps a garbled read visible instead
    // of silently empty.
    out += (c < 0x80) ? static_cast<char>(c) : '?';
  }
  return out;
}

GameTables &GameTables::Get() {
  static GameTables instance;
  return instance;
}

u32 GameTables::ItemRecord(u32 id) const {
  return FindRecord<ItemRecord_t>(addr::kItemTable, addr::kItemTableCount, id);
}

u32 GameTables::SkillRecord(u32 id) const {
  return FindRecord<SkillRecord_t>(addr::kSkillTable, addr::kSkillTableCount,
                                   id);
}

std::string GameTables::ItemName(u32 id) const {
  const u32 rec = ItemRecord(id);
  return rec ? NameAt<ItemRecord_t>(rec) : std::string{};
}

std::string GameTables::SkillName(u32 id) const {
  const u32 rec = SkillRecord(id);
  return rec ? NameAt<SkillRecord_t>(rec) : std::string{};
}

} // namespace bd::engine
