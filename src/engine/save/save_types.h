/**
 * @file    engine/save/save_types.h
 * @brief   Engine memory layouts (be<>) for the X360 content/save structs the
 *          save hooks read and write.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <cstddef>

#include <rex/kernel/memory_view.h>
#include <rex/kernel/types/content.h>
#include <rex/types.h>

#include "engine/chara/chara.h"

namespace bd::engine {

// The config tail of a save block, so the struct starts at SaveBlock_t::config
// rather than at the block itself.
struct SaveConfigBlock_t {
  /* 0x00 */ be_i32 msgSpeed;
  /* 0x04 */ be_i32 msgSize;
  /* 0x08 */ be_i32 ruby;
  /* 0x0C */ be_i32 subtitles;
  /* 0x10 */ be_i32 battleHints;
  /* 0x14 */ be_i32 skipEvents;
  /* 0x18 */ be_i32 targetFirst;
  /* 0x1C */ be_i32 camera;
  /* 0x20 */ be_f32 musicVolume;
  /* 0x24 */ be_f32 seVolume;
  /* 0x28 */ be_f32 voiceVolume;
  /* 0x2C */ be_i32 opaque;
  /* 0x30 */ be_f32 brightness;
  /* 0x34 */ be_f32 screenPosX;
  /* 0x38 */ be_f32 screenPosY;
};
REX_STATIC_ASSERT_SIZE(SaveConfigBlock_t, 0x3C);
static_assert(offsetof(SaveConfigBlock_t, targetFirst) == 0x18);
static_assert(offsetof(SaveConfigBlock_t, camera) == 0x1C);
static_assert(offsetof(SaveConfigBlock_t, opaque) == 0x2C);
static_assert(offsetof(SaveConfigBlock_t, brightness) == 0x30);

struct SaveTime_t {
  /* 0x00 */ be_u16 year;
  /* 0x02 */ be_u16 month;
  /* 0x04 */ be_u16 dayOfWeek;
  /* 0x06 */ be_u16 day;
  /* 0x08 */ be_u16 hour;
  /* 0x0A */ be_u16 minute;
  /* 0x0C */ be_u16 second;
  /* 0x0E */ be_u16 milliseconds;
};
REX_STATIC_ASSERT_SIZE(SaveTime_t, 0x10);
static_assert(offsetof(SaveTime_t, day) == 0x06);
static_assert(offsetof(SaveTime_t, second) == 0x0C);

inline constexpr u32 kSaveMemberCount = 5;

struct ClassRecordSave_t {
  /* 0x000 */ u8 unk_0x000[0x64];
  /* 0x064 */ CharaSkillSlot_t slots[kCharaSkillSlotCount];
  /* 0x154 */ be_u32 slotCount;
};
REX_STATIC_ASSERT_SIZE(ClassRecordSave_t, 0x158);
static_assert(offsetof(ClassRecordSave_t, slots) == 0x064);
static_assert(offsetof(ClassRecordSave_t, slotCount) == 0x154);

// bdPlayerSaveRestore reads member m for slot id 10 * (m + 1).
struct PartyMemberSave_t {
  /* 0x000 */ u8 unk_0x000[0x78];
  /* 0x078 */ be_u32 equipment[kCharaEquipCount];
  /* 0x094 */ u8 unk_0x094[0xB8 - 0x94];
  /* 0x0B8 */ ClassRecordSave_t classes[kCharaClassCount];
};
REX_STATIC_ASSERT_SIZE(PartyMemberSave_t, 0xCD0);
static_assert(offsetof(PartyMemberSave_t, equipment) == 0x078);
static_assert(offsetof(PartyMemberSave_t, classes) == 0x0B8);

inline constexpr u32 kSaveItemSlotCount = 512;
inline constexpr u32 kSaveObtainedWords = 16;

// bdSaveBlockCapturePlayRecord copies the zako defeat counts, zako id N at
// index N - 1.
inline constexpr u32 kSaveZakoDefeatWords = 512;

struct SaveItemSlot_t {
  /* 0x00 */ be_u32 id;
  /* 0x04 */ be_u32 count;
};
REX_STATIC_ASSERT_SIZE(SaveItemSlot_t, 0x08);

// The fields bdSaveBlockRestoreConfig and the session start read from a block.
// fltVoice is what it copies into g_cfgFltVoice, the audio hints global.
struct SaveBlock_t {
  /* 0x0000 */ u8 unk_0x0000[0x04];
  /* 0x0004 */ be_u32 size;
  /* 0x0008 */ SaveTime_t time;
  /* 0x0018 */ u8 unk_0x0018[0x44 - 0x18];
  /* 0x0044 */ PartyMemberSave_t members[kSaveMemberCount];
  /* 0x4054 */ u8 unk_0x4054[0x40AC - 0x4054];
  /* 0x40AC */ SaveItemSlot_t items[kSaveItemSlotCount];
  /* 0x50AC */ u8 unk_0x50AC[0x9F60 - 0x50AC];
  /* 0x9F60 */ be_i32 fltVoice;
  /* 0x9F64 */ u8 unk_0x9F64[0xA4B8 - 0x9F64];
  /* 0xA4B8 */ be_u32 mapCategory;
  /* 0xA4BC */ be_u32 mapCombinedNum;
  /* 0xA4C0 */ be_u32 mapSpawn;
  /* 0xA4C4 */ u8 unk_0xA4C4[0xA4C8 - 0xA4C4];
  /* 0xA4C8 */ be_u32 obtainedItems[kSaveObtainedWords];
  /* 0xA508 */ be_u32 zakoDefeats[kSaveZakoDefeatWords];
  /* 0xAD08 */ u8 unk_0xAD08[0xAF4C - 0xAD08];
  /* 0xAF4C */ SaveConfigBlock_t config;
  /* 0xAF88 */ u8 _padAF88[0xB1AC - 0xAF88];
  /* 0xB1AC */ be_i32 ctlNormalType;
  /* 0xB1B0 */ be_i32 ctlMechattType;
};
static_assert(offsetof(SaveBlock_t, size) == 0x04);
static_assert(offsetof(SaveBlock_t, time) == 0x08);
static_assert(offsetof(SaveBlock_t, members) == 0x44);
static_assert(offsetof(SaveBlock_t, items) == 0x40AC);
static_assert(offsetof(SaveBlock_t, fltVoice) == 0x9F60);
static_assert(offsetof(SaveBlock_t, obtainedItems) == 0xA4C8);
static_assert(offsetof(SaveBlock_t, zakoDefeats) == 0xA508);
static_assert(offsetof(SaveBlock_t, mapCategory) == 0xA4B8);
static_assert(offsetof(SaveBlock_t, mapCombinedNum) == 0xA4BC);
static_assert(offsetof(SaveBlock_t, mapSpawn) == 0xA4C0);
static_assert(offsetof(SaveBlock_t, config) == 0xAF4C);
static_assert(offsetof(SaveBlock_t, ctlNormalType) == 0xB1AC);
static_assert(offsetof(SaveBlock_t, ctlMechattType) == 0xB1B0);

namespace addr {
REX_GUEST_GLOBAL(be_u32, kContentTask, 0x82DC9A80);
} // namespace addr

// ContentTask. OnDeviceSelected fills entries[]/count, and
// CheckForAnySavedGame reads the primaryUser/selectedUser guard. Two save
// blocks follow. The restore reads the second only when blockSelector is set,
// and bdSaveBlockCapture always writes the second. bdSaveGameLoad sets
// restoreFromBlock, TitleTask zeroes it and blockSelector, and both
// bdSaveGameLoad and bdSaveGameWrite store the slot they used on success.
struct ContentTask {
  /* 0x00000 */ u8 _pad00000[0xB4];
  /* 0x000B4 */ be_u32 primaryUser;
  /* 0x000B8 */ u8 _pad000B8[0x04];
  /* 0x000BC */ be_u32 selectedUser;
  /* 0x000C0 */ u8 _pad000C0[0xDC - 0xC0];
  /* 0x000DC */ be_u32 deviceId;
  /* 0x000E0 */ u8 _pad000E0[0x118 - 0xE0];
  /* 0x00118 */ rex::kernel::XCONTENT_DATA entries[30];
  /* 0x02530 */ be_u32 count;
  /* 0x02534 */ u8 _pad02534[0x04];
  /* 0x02538 */ SaveBlock_t readBlock;
  /* 0x0D6EC */ u8 _pad0D6EC[0xD7A8 - 0x2538 - sizeof(SaveBlock_t)];
  /* 0x0D7A8 */ SaveBlock_t writeBlock;
  /* 0x1895C */ u8 _pad1895C[0x18A18 - 0xD7A8 - sizeof(SaveBlock_t)];
  /* 0x18A18 */ be_i32 restoreFromBlock;
  /* 0x18A1C */ be_i32 loadedFromTitle;
  /* 0x18A20 */ be_i32 blockSelector;
  /* 0x18A24 */ be_i32 recaptureRestartPoint;
  /* 0x18A28 */ u8 unk_0x18A28[0x18A30 - 0x18A28];
  /* 0x18A30 */ be_i32 slot;
  /* 0x18A34 */ be_u32 slotDevice;
  /* 0x18A38 */ u8 unk_0x18A38[0x18B2C - 0x18A38];
  /* 0x18B2C */ be_i32 gameNew2;
};
static_assert(offsetof(ContentTask, primaryUser) == 0xB4);
static_assert(offsetof(ContentTask, selectedUser) == 0xBC);
static_assert(offsetof(ContentTask, deviceId) == 0xDC);
static_assert(offsetof(ContentTask, entries) == 0x118);
static_assert(offsetof(ContentTask, count) == 0x2530);
static_assert(offsetof(ContentTask, readBlock) == 0x2538);
static_assert(offsetof(ContentTask, writeBlock) == 0xD7A8);
static_assert(offsetof(ContentTask, restoreFromBlock) == 0x18A18);
static_assert(offsetof(ContentTask, loadedFromTitle) == 0x18A1C);
static_assert(offsetof(ContentTask, blockSelector) == 0x18A20);
static_assert(offsetof(ContentTask, recaptureRestartPoint) == 0x18A24);
static_assert(offsetof(ContentTask, gameNew2) == 0x18B2C);
static_assert(offsetof(ContentTask, slot) == 0x18A30);
static_assert(offsetof(ContentTask, slotDevice) == 0x18A34);

// The save and load screen task. bdSaveGameWrite sets writeFailed to 1 on a
// failed write and to 0 on a written one.
struct SaveDataTask {
  /* 0x0000 */ u8 unk_0x0000[0x2110];
  /* 0x2110 */ be_i32 writeFailed;
};
static_assert(offsetof(SaveDataTask, writeFailed) == 0x2110);

} // namespace bd::engine
