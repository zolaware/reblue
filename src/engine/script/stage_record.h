/**
 * @file    engine/script/stage_record.h
 * @brief   The stage table bdMapDataInit fills from namelist_map, and the stage
 *          names bdStageNameBuild builds from a category and a combinedNum.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include <rex/kernel/types/memory.h>
#include <rex/types.h>

#include "engine/object.h"

namespace bd::engine {

// Script area category, named for the stage-name prefix each one selects.
enum class AreaCategory : u32 {
  Gr = 0,
  Bg = 1,
  Bi = 2,
  Dg = 3,
  Wd = 4,
  Wc = 5,
  Eb = 6,
  Sp = 7,
  Bt = 8,
};

enum class StemResult : u8 { Ok, Malformed, Unsupported };

inline constexpr u32 kStageNameChars = 64;
inline constexpr u32 kStageClassCount = 9;
inline constexpr u32 kStageItemCount = 7;
inline constexpr size_t kStageStemCap = 32;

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
  /* 0x1A0 */ char stem[kStageStemCap];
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

// One row of the stage table.
class StageRecord : public Object {
public:
  StageRecord() = default;
  explicit StageRecord(u32 address) : Object(address) {}

  // The row of the stage, as bdStageRecordFindByNumber finds it. Empty until
  // bdMapDataInit fills the table, and for a stage with no row.
  static StageRecord Find(u32 category, u32 combinedNum);

  // What the game calls this stage on screen, e.g. "Ancient Hospital Ruins -
  // 1F".
  std::string DisplayName() const;

  // Built the way bdStageNameBuild does, e.g. "bg03_01". Empty when the
  // category has no known prefix.
  static std::string Name(u32 category, u32 combinedNum);

  // Empty until bdMapDataInit fills the stage table.
  static std::vector<std::string> Names(AreaCategory category);

  // Mirrors bdStageNameBuild: the stem from a category and a combinedNum,
  // empty for a category with no stem.
  static void BuildName(char *out, size_t cap, u32 cat, u32 num);

  // The inverse of BuildName for a field stem such as bg99_03 or bi01a02.
  // Unsupported names a cube, world, event or battle stage, which has a stem
  // but no field scene to load.
  static StemResult ParseName(std::string_view stem, AreaCategory &category,
                              u32 &combinedNum);
};

} // namespace bd::engine
