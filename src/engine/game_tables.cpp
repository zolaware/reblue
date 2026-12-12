/**
 * @file    engine/game_tables.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 * @license   BSD 3-Clause License
 */
#include "engine/game_tables.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <format>
#include <limits>
#include <map>
#include <optional>
#include <random>
#include <set>
#include <span>
#include <unordered_map>

#include <rex/kernel/types/memory.h>
#include <rex/memory/endian.h>
#include <rex/platform/file.h>
#include <rex/ppc/context.h>
#include <rex/ppc/hook.h>
#include <rex/ppc/midasm.h>
#include <rex/string/text.h>

#include "core/cvar_table.h"
#include "core/guest_global.h"
#include "core/logging.h"
#include "core/memory_helpers.h"
#include "engine/events.h"
#include "engine/menus/camp_main_task.h"
#include "engine/player.h"
#include "engine/script_man_task.h"
#include "vfs/vfs.h"

REX_IMPORT(__imp__std__vector_NamelistChrRow_t__Insert, NamelistChrInsert,
           void(u32, u64, u32, u32));
REX_IMPORT(__imp__std__vector_IdChrModelRow_t__Insert, IdChrModelInsert,
           void(u32, u64, u32, u32));
REX_IMPORT(__imp__std__vector_CharaModelPack_t__PushBack,
           CharaModelPackPushBack, void(u32, u32));

namespace bd::engine {

namespace addr {
REX_GUEST_GLOBAL(be_u32, kItemTable, 0x82DC9A98);       // ITEM::TABLE array
REX_GUEST_GLOBAL(be_u32, kItemTableCount, 0x82DC9AA0);  // record count
REX_GUEST_GLOBAL(be_u32, kSkillTable, 0x82DC9AF0);      // SKILL::TABLE array
REX_GUEST_GLOBAL(be_u32, kSkillTableCount, 0x82DC9AF4); // record count
REX_GUEST_GLOBAL(be_u32, kCharacterRows, 0x827798B0);   // id_chr_table rows, first
REX_GUEST_GLOBAL(be_u32, kCharacterRowsEnd, 0x827798B4); // one past the last
REX_GUEST_GLOBAL(be_u32, kItemTableFill, 0x82DC9AA4);
REX_GUEST_GLOBAL(be_u32, kSkillTableFill, 0x82DC9AF8);
REX_GUEST_GLOBAL(be_u32, kEffectPool, 0x82DC9530);     // 28 byte effect slots
REX_GUEST_GLOBAL(be_u32, kEffectPoolFill, 0x82DC9B00); // slots filled so far
REX_GUEST_GLOBAL(be_u32, kIdChrModelRows, 0x827798A0);
REX_GUEST_GLOBAL(be_u32, kIdChrModelRowsEnd, 0x827798A4);
REX_GUEST_GLOBAL(be_u32, kNamelistChrRows, 0x82779890);
REX_GUEST_GLOBAL(be_u32, kNamelistChrRowsEnd, 0x82779894);
REX_GUEST_GLOBAL(be_u32, kCharaModelPacks, 0x827798C0);
REX_GUEST_GLOBAL(be_u32, kCharaModelPacksEnd, 0x827798C4);
inline constexpr u32 kBGMTable = 0x82057B90;
} // namespace addr

namespace {

constexpr const char *kNewRow = "For a new row";

size_t KeyLength(const char (&key)[kChrIdChars]) {
  return static_cast<size_t>(std::find(key, key + sizeof(key), '\0') - key);
}

// The pointer comes out of a table we do not own, so a bad entry must yield an
// empty name rather than a walk off the end of engine memory.
constexpr u32 kMaxNameChars = 128;
constexpr u32 kTextCap = 1024;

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

template <typename Row, u32 FirstAddress, u32 EndAddress>
MirrorRange VectorRows(rex::kernel::GuestGlobal<be_u32, FirstAddress> first,
                       rex::kernel::GuestGlobal<be_u32, EndAddress> end) {
  const u32 begin = mem::global_load(first);
  const u32 last = mem::global_load(end);
  if (!begin || last < begin)
    return {};
  return {begin, (last - begin) / static_cast<u32>(sizeof(Row))};
}

MirrorRange ItemRows() {
  return FilledRows(addr::kItemTable, addr::kItemTableFill);
}

MirrorRange SkillRows() {
  return FilledRows(addr::kSkillTable, addr::kSkillTableFill);
}

MirrorRange EffectRows() {
  return FilledRows(addr::kEffectPool, addr::kEffectPoolFill);
}

MirrorRange IdChrTableRows() {
  return VectorRows<IdChrTableRow_t>(addr::kCharacterRows,
                                     addr::kCharacterRowsEnd);
}

MirrorRange IdChrModelRows() {
  return VectorRows<IdChrModelRow_t>(addr::kIdChrModelRows,
                                     addr::kIdChrModelRowsEnd);
}

MirrorRange NamelistChrRows() {
  return VectorRows<NamelistChrRow_t>(addr::kNamelistChrRows,
                                      addr::kNamelistChrRowsEnd);
}

MirrorRange BGMRows() { return {addr::kBGMTable, kBGMTableCount}; }

constexpr std::string_view kSkillTableFile = "database\\sktb_new.u16";
constexpr std::string_view kSkillMotionFile = "database\\battle\\btl_motion.csv";
constexpr std::string_view kSkillEffectFile = "database\\battle\\skill_eff.csv";
constexpr std::string_view kSkillSoundFile = "database\\battle\\skill_se.csv";
constexpr std::string_view kEffectTableFile = "database\\skef_new.u16";
constexpr std::string_view kItemTableFile = "database\\ittb.u16";
constexpr std::string_view kItemEffectFile = "database\\itef.u16";
constexpr std::array<std::string_view, 2> kEffectFiles{kEffectTableFile,
                                                       kItemEffectFile};
constexpr std::string_view kItemConvFile = "database\\camp\\itm_conv.csv";
constexpr u32 kItemConvIdCell = 0;
constexpr u32 kItemConvNumberCell = 1;
constexpr u32 kItemConvCategoryCell = 2;
constexpr std::string_view kSkillWordStem = "skwd_new";
constexpr std::string_view kItemWordStem = "itwd";
// ImpItemSkill__ctor opens the word file of the game's language.
constexpr std::string_view kItemWordFile = "database\\itwd_xx.u16";
constexpr std::string_view kItemPatch = "lua:items:db";
constexpr std::string_view kItemPictureMount = "lua:items:pictures";
// bdEquipItemStatUpdate 0x822E43C0 shows item_rec\itm_%03d.dds of the item id.
constexpr std::string_view kItemPictureFile = "item_rec\\itm_{:03}.dds";
// bdAllocRenderBuffer 0x82285740 loads a file without DDS at byte 0 from 2048.
constexpr u64 kPictureDataAt = 2048;
constexpr u64 kPictureDDSHeader = 128;
constexpr std::string_view kShopPatch = "lua:shops:db";
// The shop parser 0x8219AFD0 reads a row as id,price, with the trailing comma.
constexpr u32 kShopIdCell = 0;
constexpr std::string_view kShopFilesMount = "lua:shops:files";
constexpr std::string_view kUpdatePatch = "lua:updates:db";
// The shop parser 0x8219AFD0 skips the first row, the header of every file.
constexpr u32 kShopHeaderFile = 1;
constexpr std::string_view kEffectFolderDir = "effect\\battle";
constexpr std::string_view kCueListFile =
    "!necessity\\bd_system\\sound\\selist.csv";
constexpr u32 kCueNameCell = 1;
constexpr u32 kEffectNumberMax = 999;
constexpr std::string_view kEffectNamePrefix = "reblue effect ";
constexpr std::string_view kScriptGuard = "gs01c";
constexpr std::string_view kScriptPlate = "pl01c";
constexpr std::string_view kMotionScriptDir = "database\\battle\\motscr";
constexpr u32 kSharedScriptMember = 0;
constexpr std::string_view kSectionEnd = "<eof>";
constexpr std::string_view kEffSeqCommand = "SET_EFFSEQ";
constexpr std::string_view kEffectCommand = "SET_EFFECT";
constexpr u32 kScriptEffectCell = 3;
constexpr u32 kScriptSubCell = 5;
constexpr std::string_view kScriptEffectPrefix = "BEF_";
constexpr std::string_view kEffectDefaultSub = "c";
constexpr std::string_view kEffSeqExtension = ".efp";
constexpr std::string_view kEffectExtension = ".eff";
constexpr std::string_view kIfCommand = "IF";
constexpr std::string_view kElseIfCommand = "ELSE_IF";
constexpr std::string_view kElseCommand = "ELSE";
constexpr std::string_view kEndIfCommand = "END_IF";
constexpr std::string_view kRandBeginCommand = "RAND_BEGIN";
constexpr std::string_view kRandEndCommand = "RAND_END";
constexpr u32 kConditionCell = 3;
constexpr u32 kConditionValueCell = 4;
constexpr std::string_view kSkillCondition = "SKILL";
constexpr std::array<std::string_view, 7> kOpenConditions{
    "CHARGE",   "RANDOM",      "USEXSCA",    "CRITICAL",
    "CATEGORY", "ITEM_OBJECT", "SILUET_SHOW"};
constexpr std::string_view kWrittenScript = "sk05";
constexpr std::string_view kWrittenScriptPatch = "lua:scripts:motscr";
constexpr std::string_view kScriptNoLines =
    "a script written in Lua holds at least one line";
constexpr std::string_view kD2AnimeDir = "battle\\d2anime";
constexpr std::string_view kD2AnimeText = "bt_d2_";
constexpr std::string_view kLineBreak = "\r\n";
constexpr i64 kScriptEffectFill = -1;
constexpr i64 kScriptHitEffectNone = -1;
// SET_SE 0x821EEEF0 and SET_DAMAGE 0x821EE738 read a cue cell of -1 as no cue.
constexpr i64 kScriptCueNone = -1;
constexpr i64 kD2AnimeMax = 9999;
// A parsed line is 64 bytes and SET_EFFSEQ copies its sub to +24.
constexpr size_t kScriptSubMax = 11;
constexpr f64 kScriptNumberMax = 1e9;
constexpr size_t kScriptListedMembersMax = 8;

// The cell readers of BtlMotionScript__RegisterLineParsers 0x821EDB78.
enum class ScriptCellType : u8 {
  kWhole,
  kNumber,
  kParts,
  kMember,
  kEffect,
  kHitEffect,
  kSub,
  kCue,
  kD2Anime,
};

struct ScriptCell {
  ScriptCellType type = ScriptCellType::kWhole;
  const EnumSet *set = nullptr;
  std::span<const ScriptPlace> places;
  std::string_view listExample;
};

// bdBattleCsvReadEntry 0x821EDEF0 reads the frame and the cell after it.
struct ScriptCommandCells {
  ScriptCommand command;
  size_t least = 0;
  std::span<const ScriptCell> cells;
};

// The place tables at 0x8206FC30, 0x8206FCD8, 0x8206FD58 and 0x82070008.
constexpr std::array kMotionPlaces{
    ScriptPlace::kNone,    ScriptPlace::kTarget,    ScriptPlace::kOrigin,
    ScriptPlace::kForward, ScriptPlace::kBack,      ScriptPlace::kReference,
    ScriptPlace::kCenter};
constexpr std::array kEffectPlaces{ScriptPlace::kOwner, ScriptPlace::kSiluet,
                                   ScriptPlace::kTarget, ScriptPlace::kWorld,
                                   ScriptPlace::kSummon};
constexpr std::array kCuePlaces{ScriptPlace::kNone, ScriptPlace::kOwner,
                                ScriptPlace::kSiluet, ScriptPlace::kTarget};
constexpr std::array kFadePlaces{ScriptPlace::kOwner,   ScriptPlace::kTarget,
                                 ScriptPlace::kEnemy,   ScriptPlace::kEnemyEx,
                                 ScriptPlace::kParty,   ScriptPlace::kAll,
                                 ScriptPlace::kAllEx};

constexpr ScriptCell kWholeCell{ScriptCellType::kWhole};
constexpr ScriptCell kNumberCell{ScriptCellType::kNumber};
constexpr ScriptCell kPartsCell{ScriptCellType::kParts};
constexpr ScriptCell kMotionCell{ScriptCellType::kMember, &kMotionSet};
constexpr ScriptCell kMotionPlaceCell{ScriptCellType::kMember,
                                      &kScriptPlaceSet, kMotionPlaces};
constexpr ScriptCell kMotionPlacePartsCell{ScriptCellType::kMember,
                                           &kScriptPlaceSet, kMotionPlaces,
                                           "{SCRIPT_PLACE_ORIGIN, 10, 0}"};
constexpr ScriptCell kEffectPlaceCell{ScriptCellType::kMember,
                                      &kScriptPlaceSet, kEffectPlaces};
constexpr ScriptCell kCuePlaceCell{ScriptCellType::kMember, &kScriptPlaceSet,
                                   kCuePlaces};
constexpr ScriptCell kFadePlaceCell{ScriptCellType::kMember, &kScriptPlaceSet,
                                    kFadePlaces};
constexpr ScriptCell kHitCell{ScriptCellType::kMember, &kScriptHitSet, {},
                              "{SCRIPT_HIT_RANDOM, 30}"};
constexpr ScriptCell kQuakeCell{ScriptCellType::kMember, &kScriptQuakeSet};
constexpr ScriptCell kPostEffectCell{ScriptCellType::kMember,
                                     &kScriptPostEffectSet};
// SET_CAMERA 0x821ED290 finds its names in the camera records of BTL_XSCA.
constexpr ScriptCell kCameraCell{ScriptCellType::kMember, &kScriptCameraSet};
// SET_FACE 0x821ED4A0 finds its name in the face table at 0x82779220.
constexpr ScriptCell kFaceCell{ScriptCellType::kMember, &kFaceSet};
// SET_EXTEND and SET_NODE_THROW hash a model node name through 0x8227D960.
constexpr ScriptCell kNodeCell{ScriptCellType::kMember, &kScriptNodeSet};
constexpr ScriptCell kVibrationCell{ScriptCellType::kMember,
                                    &kScriptVibrationSet};
constexpr ScriptCell kEffectCell{ScriptCellType::kEffect};
constexpr ScriptCell kHitEffectCell{ScriptCellType::kHitEffect};
constexpr ScriptCell kSubCell{ScriptCellType::kSub};
constexpr ScriptCell kCueCell{ScriptCellType::kCue};
constexpr ScriptCell kD2AnimeCell{ScriptCellType::kD2Anime};

constexpr std::array kEntryCells{kWholeCell};
constexpr std::array kWholeCells{kWholeCell, kWholeCell};
constexpr std::array kSetMotionCells{kWholeCell,  kMotionCell,
                                     kMotionPlacePartsCell, kNumberCell,
                                     kWholeCell,  kWholeCell};
constexpr std::array kSiluetMotionCells{kWholeCell, kMotionCell,
                                        kMotionPlaceCell, kNumberCell,
                                        kWholeCell};
constexpr std::array kSetMoveCells{kWholeCell, kMotionPlaceCell, kNumberCell,
                                   kWholeCell};
constexpr std::array kPlaceCells{kWholeCell, kMotionPlaceCell};
constexpr std::array kSetExtendCells{kWholeCell, kMotionPlaceCell, kNodeCell,
                                     kNodeCell,  kNodeCell,        kNodeCell,
                                     kNumberCell, kNumberCell};
constexpr std::array kNodeThrowCells{kWholeCell, kNodeCell, kNumberCell};
constexpr std::array kSiluetExtendCells{kWholeCell, kMotionPlaceCell,
                                        kPartsCell, kNumberCell};
constexpr std::array kSetDamageCells{kWholeCell, kHitCell, kHitEffectCell,
                                     kSubCell,   kCueCell, kPartsCell};
constexpr std::array kSetCameraCells{kWholeCell, kCameraCell, kWholeCell,
                                     kWholeCell, kCameraCell};
constexpr std::array kEffectLineCells{kWholeCell, kEffectCell, kEffectPlaceCell,
                                      kSubCell,   kWholeCell,  kWholeCell,
                                      kHitCell,   kWholeCell};
constexpr std::array kSetSECells{kWholeCell, kCueCell, kCuePlaceCell,
                                 kWholeCell, kHitCell};
constexpr std::array kSetFadeCells{kWholeCell, kWholeCell, kFadePlaceCell};
constexpr std::array kCameraQuakeCells{kWholeCell, kQuakeCell, kNumberCell,
                                       kNumberCell, kNumberCell};
constexpr std::array kSceneSlowCells{kWholeCell, kWholeCell, kNumberCell,
                                     kPartsCell};
constexpr std::array kSetFaceCells{kWholeCell, kFaceCell};
constexpr std::array kSetLipCells{kWholeCell, kMotionCell};
constexpr std::array kSceneLightCells{kWholeCell, kNumberCell, kPartsCell};
constexpr std::array kSetD2AnimeCells{kWholeCell, kD2AnimeCell};
constexpr std::array kPostEffectCells{kWholeCell,  kPostEffectCell, kPartsCell,
                                      kWholeCell,  kNumberCell,     kNumberCell};
constexpr std::array kMapChangeCells{kWholeCell, kWholeCell, kNumberCell,
                                     kNumberCell};
constexpr std::array kSMMotionCells{kWholeCell, kMotionCell, kMotionPlaceCell,
                                    kNumberCell, kWholeCell};
constexpr std::array kSetColorCells{kWholeCell, kPartsCell, kWholeCell,
                                    kWholeCell, kWholeCell, kWholeCell};
constexpr std::array kSetVibrationCells{kWholeCell, kVibrationCell};
constexpr std::array kNumberCells{kWholeCell, kNumberCell};

// bdCsvReadFieldA reads a cell past the end of a line as empty.
constexpr std::array<ScriptCommandCells, 35> kScriptCommandCells{{
    {ScriptCommand::kSetMotion, 3, kSetMotionCells},
    {ScriptCommand::kSetSiluetMotion, 3, kSiluetMotionCells},
    {ScriptCommand::kSetSiluetEnable, 2, kWholeCells},
    {ScriptCommand::kSetMove, 4, kSetMoveCells},
    {ScriptCommand::kSetRotate, 2, kPlaceCells},
    {ScriptCommand::kSetExtend, 6, kSetExtendCells},
    {ScriptCommand::kSetNodeThrow, 3, kNodeThrowCells},
    {ScriptCommand::kSetSiluetRotate, 2, kPlaceCells},
    {ScriptCommand::kSetSiluetExtend, 2, kSiluetExtendCells},
    {ScriptCommand::kSetDamage, 0, kSetDamageCells},
    {ScriptCommand::kSetCamera, 2, kSetCameraCells},
    {ScriptCommand::kSetCameraMode, 2, kWholeCells},
    {ScriptCommand::kSetEffect, 3, kEffectLineCells},
    {ScriptCommand::kSetEffSeq, 3, kEffectLineCells},
    {ScriptCommand::kSetSE, 2, kSetSECells},
    {ScriptCommand::kSetFade, 1, kSetFadeCells},
    {ScriptCommand::kSetCameraQuake, 5, kCameraQuakeCells},
    {ScriptCommand::kSetScenePause, 2, kWholeCells},
    {ScriptCommand::kSetSceneSlow, 4, kSceneSlowCells},
    {ScriptCommand::kSetFace, 2, kSetFaceCells},
    {ScriptCommand::kSetLip, 2, kSetLipCells},
    {ScriptCommand::kSetSceneLight, 3, kSceneLightCells},
    {ScriptCommand::kSetD2Anime, 2, kSetD2AnimeCells},
    {ScriptCommand::kSetPostEffect, 5, kPostEffectCells},
    {ScriptCommand::kSetEnd, 0, kEntryCells},
    {ScriptCommand::kSetMapChange, 3, kMapChangeCells},
    {ScriptCommand::kSetSiluetChange, 2, kWholeCells},
    {ScriptCommand::kSetSMMotion, 3, kSMMotionCells},
    {ScriptCommand::kSetSkillEnd, 1, kEntryCells},
    {ScriptCommand::kSetSceneFade, 1, kEntryCells},
    {ScriptCommand::kSetColor, 6, kSetColorCells},
    {ScriptCommand::kSetSiluetColor, 6, kSetColorCells},
    {ScriptCommand::kSetVibration, 2, kSetVibrationCells},
    {ScriptCommand::kSetSEVolume, 2, kNumberCells},
    {ScriptCommand::kSetModeChange, 2, kWholeCells},
}};

constexpr size_t kEffectLineNumber = 1;
constexpr size_t kEffectLineSub = 3;
constexpr size_t kDamageEffectNumber = 2;
constexpr size_t kDamageSub = 3;
constexpr size_t kDamageCue = 4;
constexpr size_t kSECue = 1;
constexpr size_t kD2AnimeNumber = 1;

// The subtype column starts a skill on the opposing side or on the owner's.
constexpr std::string_view kSubtypeOpposingSide = "0";
constexpr std::string_view kSubtypeOwnSide = "2";

// The columns no field sets, written as the stock technique Flare Sword
// writes them.
constexpr std::array<std::pair<u32, std::string_view>, 5> kSkillFixedCells{{
    {10, "0"},
    {12, "50"},
    {14, "100"},
    {16, "1"},
    {19, "0"},
}};

constexpr std::array<std::string_view, 10> kWordLanguages = {
    "jp", "us", "de", "fr", "es", "it", "kr", "tw", "cn", "po",
};

constexpr std::string_view kWordBreakers = ",\t\"\r\n";

u32 Cell(SkillColumn column) { return static_cast<u32>(column); }

// The file the engine reads for a table: the download pack's when one serves
// it, the shipped one otherwise.
vfs::Key ServedKey(std::string_view file) {
  const vfs::Key key = vfs::Key::FromRelative(file).Localized();
  const std::optional<vfs::Key> alias = key.DownloadAlias();
  return alias && vfs::VFS::Get().Files().Base(*alias) ? *alias : key;
}

std::string ShopFile(u32 shop) {
  return std::format("database\\shop\\shoptbl{:03}.u16", shop);
}

std::string ShopRow(u32 item, std::optional<u32> price) {
  return std::format("{},{},", item,
                     price && *price ? std::to_string(*price) : std::string());
}

std::optional<std::string> PictureRefused(const ItemDefinition &d,
                                          std::string_view key) {
  if (rex::string::utf8_lower_ascii(
          rex::string::PathToUTF8(d.pictureFile.extension())) != ".dds")
    return std::format("gives item '{}' the picture '{}', and a picture is a "
                       ".dds file",
                       key, d.picture);
  std::error_code ec;
  const u64 size = std::filesystem::file_size(d.pictureFile, ec);
  const auto head = rex::platform::ReadHostFile(d.pictureFile, 0, 4);
  if (ec || !head || head->size() != 4)
    return std::format("cannot read the picture '{}' of item '{}'", d.picture,
                       key);
  if ((*head)[0] == 'D' && (*head)[1] == 'D' && (*head)[2] == 'S') {
    if (size >= kPictureDDSHeader)
      return std::nullopt;
  } else {
    const u64 data = rex::memory::load_and_swap<u32>(head->data());
    if (data != 0 && size >= kPictureDataAt + data)
      return std::nullopt;
  }
  return std::format("gives item '{}' the picture '{}', which is neither a DDS "
                     "file nor a texture of the item_rec form, a big endian "
                     "data size at byte 0 and that much data from byte 2048",
                     key, d.picture);
}

std::vector<std::string> RowsOf(const std::vector<u8> &bytes) {
  std::vector<std::string> rows;
  std::string text;
  const bool big = bytes.size() >= 2 && bytes[0] == 0xFE && bytes[1] == 0xFF;
  const bool little = bytes.size() >= 2 && bytes[0] == 0xFF && bytes[1] == 0xFE;
  if (big || little) {
    std::u16string wide;
    wide.resize((bytes.size() - 2) / 2);
    const auto *units = reinterpret_cast<const char16_t *>(bytes.data() + 2);
    if (big)
      rex::memory::copy_and_swap(wide.data(), units, wide.size());
    else
      std::memcpy(wide.data(), units, wide.size() * sizeof(char16_t));
    text = rex::string::ToUTF8(wide);
  } else {
    text = rex::string::ShiftJISToUTF8(std::string_view(
        reinterpret_cast<const char *>(bytes.data()), bytes.size()));
  }

  const std::string_view all = text;
  for (size_t at = 0; at < all.size();) {
    const size_t nl = all.find('\n', at);
    const std::string_view line = rex::string::Trim(all.substr(
        at, nl == std::string_view::npos ? std::string_view::npos : nl - at));
    if (!line.empty())
      rows.emplace_back(line);
    if (nl == std::string_view::npos)
      break;
    at = nl + 1;
  }
  return rows;
}

std::vector<std::string> FileRows(const vfs::Key &key) {
  const std::optional<vfs::ReadResult> file =
      vfs::VFS::Get().Files().Base(key);
  return file ? RowsOf(file->bytes) : std::vector<std::string>();
}

std::vector<std::string> ServedRows(const vfs::Key &key) {
  const vfs::FileSystem &files = vfs::VFS::Get().Files();
  std::optional<vfs::ReadResult> file = files.Read(key);
  if (!file)
    file = files.Base(key);
  return file ? RowsOf(file->bytes) : std::vector<std::string>();
}

// ImpItemSkill__Init counts the rows whose first cell is not empty.
size_t LoadedRowCount(const std::vector<std::string> &rows) {
  return static_cast<size_t>(
      std::count_if(rows.begin(), rows.end(), [](const std::string &row) {
        return row.front() != ',' && row.front() != '\t';
      }));
}

std::vector<std::string> Cells(std::string_view row, char separator = ',') {
  std::vector<std::string> cells;
  for (size_t at = 0;;) {
    const size_t comma = row.find(separator, at);
    cells.emplace_back(row.substr(
        at,
        comma == std::string_view::npos ? std::string_view::npos : comma - at));
    if (comma == std::string_view::npos)
      break;
    at = comma + 1;
  }
  return cells;
}

std::string Joined(const std::vector<std::string> &cells,
                   char separator = ',') {
  std::string row;
  for (size_t i = 0; i < cells.size(); ++i) {
    if (i)
      row += separator;
    row += cells[i];
  }
  return row;
}

// The word file cell reader 0x82212B80 keeps a comma inside double quotes.
std::string QuotedCell(std::string_view text, char separator) {
  if (text.find_first_of(std::string{',', '"', separator}) ==
      std::string_view::npos)
    return std::string(text);
  std::string cell = "\"";
  for (const char c : text) {
    if (c == '"')
      cell += '"';
    cell += c;
  }
  return cell + "\"";
}

std::string WordRow(const std::vector<std::string> &cells, char separator) {
  std::vector<std::string> quoted;
  quoted.reserve(cells.size());
  for (const std::string &cell : cells)
    quoted.push_back(QuotedCell(cell, separator));
  return Joined(quoted, separator);
}

// The Japanese tables separate cells with tabs, the others with commas.
char Separator(const std::vector<std::string> &rows) {
  if (rows.empty())
    return ',';
  const size_t at = rows.front().find_first_of(",\t");
  return at != std::string::npos && rows.front()[at] == '\t' ? '\t' : ',';
}

std::vector<std::vector<std::string>>
RowCells(const std::vector<std::string> &rows) {
  const char separator = Separator(rows);
  std::vector<std::vector<std::string>> cells;
  cells.reserve(rows.size());
  for (const std::string &row : rows)
    cells.push_back(Cells(row, separator));
  return cells;
}

std::optional<u32> Number(std::string_view cell) {
  u32 value = 0;
  const char *end = cell.data() + cell.size();
  const auto [stop, error] = std::from_chars(cell.data(), end, value);
  if (error != std::errc() || stop != end)
    return std::nullopt;
  return value;
}

// A cue name goes into a comma separated row.
bool IsWord(std::string_view text) {
  return !text.empty() &&
         std::all_of(text.begin(), text.end(), [](char c) {
           return std::isalnum(static_cast<unsigned char>(c)) || c == '_';
         });
}

std::string EffectFile(u32 number, std::string_view sub,
                       std::string_view extension = kEffSeqExtension) {
  return std::format("{}\\bef_{:03}\\bef_{:03}{}{}", kEffectFolderDir, number,
                     number, sub, extension);
}

bool IsSubLetter(std::string_view text) {
  return text.size() == 1 && std::islower(static_cast<unsigned char>(text[0]));
}

std::string MotionScriptFile(u32 member) {
  return std::format("motscr_pc{:02}.csv", member);
}

std::string SectionHeader(u32 member, std::string_view script) {
  return std::format("<pc{:02}_{}.csv>", member, script);
}

std::string MotionScriptText(u32 member) {
  const vfs::Key key = vfs::Key::FromRelative(
      std::format("{}\\{}", kMotionScriptDir, MotionScriptFile(member)));
  const vfs::FileSystem &files = vfs::VFS::Get().Files();
  std::optional<vfs::ReadResult> file = files.Read(key);
  if (!file)
    file = files.Read(key, vfs::Tier::Fallback);
  if (!file)
    return {};
  return std::string(reinterpret_cast<const char *>(file->bytes.data()),
                     file->bytes.size());
}

std::optional<std::string> SectionOf(std::string_view text, u32 member,
                                     std::string_view script) {
  const std::string header = SectionHeader(member, script);
  const size_t at = text.find(header);
  if (at == std::string_view::npos)
    return std::nullopt;
  const size_t start = at + header.size();
  const size_t end = text.find(kSectionEnd, start);
  return std::string(text.substr(
      start, end == std::string_view::npos ? std::string_view::npos
                                           : end - start));
}

struct MemberSection {
  std::string_view chara;
  u32 member = 0;
  std::optional<std::string> text;
};

// A party member plays its own file's section, else the one of motscr_pc00.
std::vector<MemberSection> PartySections(std::string_view script) {
  const std::optional<std::string> shared = SectionOf(
      MotionScriptText(kSharedScriptMember), kSharedScriptMember, script);
  std::vector<MemberSection> sections;
  for (const EnumEntry &chara : kCharaSet.entries) {
    const u32 member = chara.value / kSlotIdStep;
    std::optional<std::string> own =
        SectionOf(MotionScriptText(member), member, script);
    sections.push_back({chara.name, member, own ? std::move(own) : shared});
  }
  return sections;
}

std::optional<std::string> MissingSection(std::string_view script) {
  for (const MemberSection &section : PartySections(script)) {
    if (section.text)
      continue;
    return std::format("script '{}' has no section for {}, {} holds no {} and "
                       "{} holds no {}",
                       script, section.chara, MotionScriptFile(section.member),
                       SectionHeader(section.member, script),
                       MotionScriptFile(kSharedScriptMember),
                       SectionHeader(kSharedScriptMember, script));
  }
  return std::nullopt;
}

// A SET_EFFSEQ or SET_EFFECT line with effect -1, filled from the skill's row.
struct FilledEffect {
  std::string_view chara;
  std::string command;
  std::string sub;
  bool seq = true;
};

enum class Branch : u8 { kNo, kMaybe, kYes };

// An unknown condition name tests false in the engine.
Branch ConditionOf(const std::vector<std::string> &cells,
                   std::optional<u32> testedSkill) {
  const std::string_view name = cells.size() > kConditionCell
                                    ? std::string_view(cells[kConditionCell])
                                    : std::string_view();
  if (name == kSkillCondition) {
    const std::string_view text =
        cells.size() > kConditionValueCell
            ? std::string_view(cells[kConditionValueCell])
            : std::string_view();
    i64 value = 0;
    if (std::from_chars(text.data(), text.data() + text.size(), value).ec !=
        std::errc())
      value = 0;
    return testedSkill &&
                   static_cast<i32>(*testedSkill) == static_cast<i32>(value)
               ? Branch::kYes
               : Branch::kNo;
  }
  return std::find(kOpenConditions.begin(), kOpenConditions.end(), name) !=
                 kOpenConditions.end()
             ? Branch::kMaybe
             : Branch::kNo;
}

struct Chain {
  bool parent = true;
  Branch taken = Branch::kNo;
  bool active = true;
};

// IF chains as BuildTimeline 0x821F2A18 builds them, RAND lines in any branch.
std::vector<FilledEffect> FilledEffects(std::string_view script,
                                        std::optional<u32> testedSkill) {
  std::vector<FilledEffect> lines;
  for (const MemberSection &section : PartySections(script)) {
    if (!section.text)
      continue;
    const std::string_view text = *section.text;
    std::vector<Chain> chains;
    bool inRand = false;
    for (size_t at = 0; at < text.size();) {
      const size_t nl = text.find('\n', at);
      const std::string_view line = rex::string::Trim(text.substr(
          at, nl == std::string_view::npos ? std::string_view::npos : nl - at));
      at = nl == std::string_view::npos ? text.size() : nl + 1;
      const std::vector<std::string> cells = Cells(line);
      const std::string_view command = cells[0];
      if (command == kRandBeginCommand || command == kRandEndCommand) {
        inRand = command == kRandBeginCommand;
        continue;
      }
      if (command == kIfCommand) {
        const bool parent = chains.empty() || chains.back().active;
        const Branch branch = ConditionOf(cells, testedSkill);
        chains.push_back({parent, branch, parent && branch != Branch::kNo});
        continue;
      }
      if (command == kElseIfCommand || command == kElseCommand) {
        if (chains.empty())
          continue;
        Chain &chain = chains.back();
        const Branch branch = command == kElseCommand
                                  ? Branch::kYes
                                  : ConditionOf(cells, testedSkill);
        chain.active = chain.parent && chain.taken != Branch::kYes &&
                       branch != Branch::kNo;
        if (chain.taken == Branch::kNo || branch == Branch::kYes)
          chain.taken = branch;
        continue;
      }
      if (command == kEndIfCommand) {
        if (!chains.empty())
          chains.pop_back();
        continue;
      }
      if (!inRand && !chains.empty() && !chains.back().active)
        continue;
      if (cells.size() <= kScriptEffectCell)
        continue;
      const bool seq = cells[0] == kEffSeqCommand;
      if (!seq && cells[0] != kEffectCommand)
        continue;
      if (cells[kScriptEffectCell].starts_with(kScriptEffectPrefix))
        continue;
      std::string sub =
          cells.size() > kScriptSubCell ? cells[kScriptSubCell] : std::string();
      if (!seq && sub.empty())
        sub = kEffectDefaultSub;
      lines.push_back({section.chara, cells[0], std::move(sub), seq});
    }
  }
  return lines;
}

// For effect 0 SET_EFFSEQ loads bef_226.efp and SET_EFFECT bef_226c.eff.
std::string FilledFile(const FilledEffect &line, u32 effId) {
  const std::string_view extension =
      line.seq ? kEffSeqExtension : kEffectExtension;
  if (!effId)
    return EffectFile(kPresentationEffectFallback,
                      line.seq ? std::string_view() : kEffectDefaultSub,
                      extension);
  return EffectFile(effId, line.sub, extension);
}

const ScriptCommandCells *CommandCells(u32 code) {
  for (const ScriptCommandCells &cells : kScriptCommandCells)
    if (static_cast<u32>(cells.command) == code)
      return &cells;
  return nullptr;
}

bool IsMemberOf(const ScriptValue &value, const EnumSet &set) {
  return value.type == ScriptValueType::kMember && value.set == set.name &&
         set.Named(value.text);
}

bool IsWord32(i64 value) {
  return value >= std::numeric_limits<i32>::min() &&
         value <= std::numeric_limits<i32>::max();
}

std::string NumberText(f64 value) {
  std::string text = std::format("{:.6f}", value);
  while (text.back() == '0')
    text.pop_back();
  if (text.back() == '.')
    text.pop_back();
  return text == "-0" ? std::string("0") : text;
}

std::string MembersText(const ScriptCell &cell) {
  std::vector<const EnumEntry *> members;
  if (cell.places.empty())
    for (const EnumEntry &entry : cell.set->entries)
      members.push_back(&entry);
  else
    for (const ScriptPlace place : cell.places)
      if (const EnumEntry *entry = cell.set->Holding(static_cast<u32>(place)))
        members.push_back(entry);
  if (members.size() > kScriptListedMembersMax)
    return "a member of " + cell.set->Prefix();
  std::string out = "one of ";
  for (size_t i = 0; i < members.size(); ++i) {
    if (i)
      out += i + 1 == members.size() ? " or " : ", ";
    out += cell.set->Constant(members[i]->name);
  }
  return out;
}

const EnumEntry *TakenMember(const ScriptCell &cell, const ScriptValue &value) {
  if (!IsMemberOf(value, *cell.set))
    return nullptr;
  const EnumEntry *entry = cell.set->Named(value.text);
  if (!cell.places.empty() &&
      std::find(cell.places.begin(), cell.places.end(),
                static_cast<ScriptPlace>(entry->value)) == cell.places.end())
    return nullptr;
  return entry;
}

std::optional<std::string> PartText(const ScriptValue &value) {
  if (value.type == ScriptValueType::kWhole &&
      std::abs(static_cast<f64>(value.whole)) <= kScriptNumberMax)
    return std::to_string(value.whole);
  if (value.type == ScriptValueType::kNumber &&
      std::abs(value.number) <= kScriptNumberMax)
    return NumberText(value.number);
  return std::nullopt;
}

// The parts readers split a cell at its colons.
std::optional<std::string> PartsText(std::span<const ScriptValue> parts) {
  std::string out;
  for (size_t i = 0; i < parts.size(); ++i) {
    const std::optional<std::string> part = PartText(parts[i]);
    if (!part)
      return std::nullopt;
    out += (i ? ":" : "") + *part;
  }
  return out;
}

std::optional<std::string> CellText(const ScriptCell &cell,
                                    const ScriptValue &value,
                                    std::string &out) {
  const bool whole = value.type == ScriptValueType::kWhole;
  const bool text = value.type == ScriptValueType::kText;
  const bool list = value.type == ScriptValueType::kList &&
                    value.list.size() > 1;
  switch (cell.type) {
  case ScriptCellType::kWhole:
    if (whole && IsWord32(value.whole)) {
      out = std::to_string(value.whole);
      return std::nullopt;
    }
    return "a whole number from -2147483648 to 2147483647";
  case ScriptCellType::kNumber:
    if (const std::optional<std::string> number = PartText(value)) {
      out = *number;
      return std::nullopt;
    }
    return "a number from -1000000000 to 1000000000";
  case ScriptCellType::kParts:
    if (whole && IsWord32(value.whole)) {
      out = std::to_string(value.whole);
      return std::nullopt;
    }
    if (list)
      if (const std::optional<std::string> parts = PartsText(value.list)) {
        out = *parts;
        return std::nullopt;
      }
    return "a whole number, or a list of numbers such as {7, 8, 9, 10}";
  case ScriptCellType::kMember: {
    if (const EnumEntry *entry = TakenMember(cell, value)) {
      out = entry->name;
      return std::nullopt;
    }
    if (!cell.listExample.empty() && list)
      if (const EnumEntry *entry = TakenMember(cell, value.list[0]))
        if (const std::optional<std::string> parts =
                PartsText(std::span(value.list).subspan(1))) {
          out = std::format("{}:{}", entry->name, *parts);
          return std::nullopt;
        }
    const std::string members = MembersText(cell);
    if (cell.listExample.empty())
      return members;
    return std::format("{}, or a list of one of them and numbers such as {}",
                       members, cell.listExample);
  }
  case ScriptCellType::kEffect:
    if (whole && value.whole == kScriptEffectFill) {
      out = std::to_string(value.whole);
      return std::nullopt;
    }
    if (whole && value.whole >= 0 && value.whole <= kEffectNumberMax) {
      out = std::format("{}{:03}", kScriptEffectPrefix, value.whole);
      return std::nullopt;
    }
    return std::format("an effect number from 0 to {}, or -1 for the number "
                       "eff_id fills",
                       kEffectNumberMax);
  case ScriptCellType::kHitEffect:
    if (whole && value.whole == kScriptHitEffectNone) {
      out.clear();
      return std::nullopt;
    }
    if (whole && value.whole >= 1 && value.whole <= kEffectNumberMax) {
      out = std::format("{}{:03}", kScriptEffectPrefix, value.whole);
      return std::nullopt;
    }
    return std::format("an effect number from 1 to {}, or -1 for none",
                       kEffectNumberMax);
  case ScriptCellType::kSub:
    if (text && value.text.size() <= kScriptSubMax &&
        (value.text.empty() || IsWord(value.text))) {
      out = value.text;
      return std::nullopt;
    }
    return std::format("text of at most {} letters, digits and underscores",
                       kScriptSubMax);
  case ScriptCellType::kCue:
    if (whole && value.whole == kScriptCueNone) {
      out = std::to_string(value.whole);
      return std::nullopt;
    }
    if (text && IsWord(value.text)) {
      out = value.text;
      return std::nullopt;
    }
    return "a cue name, or -1 for none";
  case ScriptCellType::kD2Anime:
    if (whole && value.whole >= 0 && value.whole <= kD2AnimeMax) {
      out = std::format("{}{:04}", kD2AnimeText, value.whole);
      return std::nullopt;
    }
    return std::format("a d2anime number from 0 to {}", kD2AnimeMax);
  }
  return "a value the cell does not take";
}

// 0x821F3418 starts a line of frame -N where the line N back ends.
std::optional<i64> FrameText(const ScriptValue &value, std::string &out) {
  if (value.type == ScriptValueType::kWhole && IsWord32(value.whole)) {
    out = std::to_string(value.whole);
    return value.whole;
  }
  if (value.type != ScriptValueType::kList || value.list.size() != 2)
    return std::nullopt;
  for (const ScriptValue &part : value.list)
    if (part.type != ScriptValueType::kWhole || !IsWord32(part.whole))
      return std::nullopt;
  out = std::format("{}:{}", value.list[0].whole, value.list[1].whole);
  return value.list[0].whole;
}

// BuildSlotScripts 0x821E4388 plays the first header strstr finds.
std::optional<std::string> WrittenScriptShadowed() {
  std::vector<u32> members{kSharedScriptMember};
  for (const EnumEntry &chara : kCharaSet.entries)
    members.push_back(chara.value / kSlotIdStep);
  const vfs::FileSystem &files = vfs::VFS::Get().Files();
  for (const u32 member : members) {
    const std::optional<vfs::ReadResult> file =
        files.Base(vfs::Key::FromRelative(std::format(
            "{}\\{}", kMotionScriptDir, MotionScriptFile(member))));
    if (!file)
      continue;
    const std::string header = SectionHeader(member, kWrittenScript);
    const std::string_view text(
        reinterpret_cast<const char *>(file->bytes.data()), file->bytes.size());
    if (text.find(header) != std::string_view::npos)
      return std::format("{} holds {}, which plays in place of the scripts "
                         "written in Lua",
                         MotionScriptFile(member), header);
  }
  return std::nullopt;
}

// The cells of an effect row from the type on, as the file writes them. The
// skill list cell is empty when it holds no skill.
std::string EffectBody(const EffectDefinition &definition) {
  std::string body;
  const u32 first = static_cast<u32>(EffectCell::kType);
  for (u32 i = first; i < kEffectCellCount; ++i) {
    if (i != first)
      body += ',';
    if (i == static_cast<u32>(EffectCell::kSkill) && definition.cells[i] == 0)
      continue;
    body += std::to_string(definition.cells[i]);
  }
  return body;
}

std::string PatchName(std::string_view owner) {
  return std::format("lua:{}:db", owner);
}

std::optional<std::string> IdChrTableDisplayName(const MirrorRecord &row) {
  return GameTables::DisplayName(row.Key());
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
constexpr MirrorCollection kSkillTable{"skill", kSkillTableType, SkillRows,
                                       "id", "name"};
constexpr MirrorCollection kEffectTable{
    "effect", kEffectTableType, EffectRows, "pool_key", "",
    -static_cast<i32>(kEffectKeyBase)};
constexpr MirrorCollection kIdChrTable{"id_chr_table", kIdChrTableType,
                                       IdChrTableRows, "chr_id",
                                       "official_name", 0,
                                       {"display_name",
                                        IdChrTableDisplayName}};
constexpr MirrorCollection kIdChrModel{"id_chr_model", kIdChrModelType,
                                       IdChrModelRows, "model_id",
                                       "model_name"};
constexpr MirrorCollection kNamelistChr{"namelist_chr", kNamelistChrType,
                                        NamelistChrRows, "id", "name"};
constexpr MirrorCollection kBGMTable{"bgm", kBGMType, BGMRows, "", "cue"};

} // namespace

const char *ToString(EffectCell cell) {
  switch (cell) {
  case EffectCell::kType:
    return "type";
  case EffectCell::kParam:
    return "param";
  case EffectCell::kValue:
    return "value";
  case EffectCell::kDuration:
    return "duration";
  case EffectCell::kRate:
    return "rate";
  case EffectCell::kMode:
    return "mode";
  case EffectCell::kSkill:
    return "skill";
  case EffectCell::kAttributes:
    return "attributes";
  case EffectCell::kAttackKind:
    return "attack_kind";
  }
  return "cell";
}

namespace {

constexpr u32 kFileTypeAddEnemies = 6;
constexpr u32 kFileTypeReviveFallen = 7;
constexpr u32 kFileTypeSwapOutEnemies = 11;

// ImpItemSkill__TranslateSkillRow 0x821C7FC0 reads other subtype cells as 0.
struct SkillSubtypeRule {
  bool settable = true; // false where the engine overwrites the subtype
  u32 high = 3;
  u32 offset = 0; // the cell holds the subtype plus offset
};

SkillSubtypeRule SkillSubtypes(u32 fileType) {
  constexpr u32 kFileTypeThree = 3;
  constexpr u32 kFileTypeFour = 4;
  switch (fileType) {
  case kFileTypeThree: // cells 2 to 9 read as subtypes 0 to 7
    return {.high = 7, .offset = 2};
  case kFileTypeFour:
    return {.high = 8};
  case kFileTypeAddEnemies: // the cell is kept as it is
  case kFileTypeReviveFallen:
    return {.high = kSkillIdMax};
  case static_cast<u32>(SkillCommand::kDialogueLine):
  case kFileTypeSwapOutEnemies:
    return {.settable = false};
  default:
    return {};
  }
}

constexpr u32 kWordNameCell = 0;
constexpr u32 kWordDescCell = 3;
constexpr u32 kEffectIdCell = 0;
constexpr u32 kPresentationIdCell = 0;
constexpr u32 kMotionScriptCell = 1;
constexpr u32 kEffectsEffCell = 1;
constexpr u32 kEffectsChargeIdCell = 2;
constexpr u32 kEffectsChargeSubCell = 3;
constexpr u32 kEffectsReflectIdCell = 4;
constexpr u32 kEffectsReflectSubCell = 5;
constexpr u32 kPresentationEffectCells = 6;
constexpr u32 kSoundCueFirstCell = 1;

std::vector<vfs::Key> KeyVariants(std::string_view file) {
  const vfs::Key key = vfs::Key::FromRelative(file);
  std::vector<vfs::Key> keys{key};
  if (const std::optional<vfs::Key> alias = key.DownloadAlias())
    keys.push_back(*alias);
  return keys;
}

// The word rows quote a description that holds a comma, so a split that
// ignores quotes would cut it.
std::vector<std::string> QuotedCells(std::string_view row, char separator) {
  std::vector<std::string> cells(1);
  bool quoted = false;
  for (const char c : row) {
    if (c == '"')
      quoted = !quoted;
    if (c == separator && !quoted) {
      cells.emplace_back();
      continue;
    }
    cells.back() += c;
  }
  return cells;
}

// The position of the row among the rows that are not blank, and its cells.
struct FoundRow {
  size_t index = 0;
  std::vector<std::string> cells;
};

std::optional<FoundRow> RowWithId(const std::vector<std::string> &rows,
                                  u32 column, u32 id) {
  const char separator = Separator(rows);
  for (size_t i = 0; i < rows.size(); ++i) {
    std::vector<std::string> cells = Cells(rows[i], separator);
    if (cells.size() > column && Number(cells[column]) == id)
      return FoundRow{i, std::move(cells)};
  }
  return std::nullopt;
}

SkillRefusal Refused(std::string_view field, std::string message) {
  return {std::string(field), std::move(message)};
}

constexpr u32 kWordRecordCell = 2;

void WordEdits(vfs::DbEdits &edits, std::string_view stem, size_t variant,
               size_t index,
               std::span<const std::pair<u32, std::string>> cells) {
  for (const std::string_view language : kWordLanguages) {
    std::vector<vfs::Key> wordKeys{KeyVariants(
        std::format("database\\{}_{}.u16", stem, language))[variant]};
    if (variant == 0)
      wordKeys.push_back(vfs::Key::FromRelative(
          std::format("script\\message\\{}_{}.u16", stem, language)));
    for (const vfs::Key &wordKey : wordKeys) {
      const std::vector<std::string> words = FileRows(wordKey);
      if (index >= words.size())
        continue;
      const char separator = Separator(words);
      std::vector<std::string> fields = QuotedCells(words[index], separator);
      fields.resize(std::max<size_t>(fields.size(), kWordDescCell + 1));
      for (const auto &[cell, text] : cells)
        fields[cell] = QuotedCell(text, separator);
      edits[wordKey].push_back({0, {}, index, Joined(fields, separator)});
    }
  }
}

template <typename Into, typename Value>
void CopyGiven(const std::set<std::string, std::less<>> &given,
               std::string_view field, Into &into, const Value &value) {
  if (given.contains(field))
    into = value;
}

template <typename Update>
std::map<u32, std::vector<const Update *>>
ByRow(const std::map<std::string, std::vector<Update>, std::less<>> &updates) {
  std::map<u32, std::vector<const Update *>> rows;
  for (const auto &[owner, list] : updates)
    for (const Update &update : list)
      rows[update.id].push_back(&update);
  for (auto &[id, list] : rows)
    std::sort(list.begin(), list.end(), [](const Update *a, const Update *b) {
      return a->order < b->order;
    });
  return rows;
}

template <typename Update>
void LogUpdate(
    const std::map<std::string, std::vector<Update>, std::less<>> &updates,
    std::string_view owner, const Update &update, std::string_view table,
    std::string_view built) {
  for (const auto &[other, list] : updates) {
    if (other == owner)
      continue;
    for (const Update &theirs : list) {
      if (theirs.id != update.id)
        continue;
      for (const std::string &field : update.fields)
        if (std::find(theirs.fields.begin(), theirs.fields.end(), field) !=
            theirs.fields.end())
          REXBD_WARN("lua [{}] {} {} field '{}' was updated by the mod '{}' "
                     "too, the mod '{}' wins",
                     owner, table, update.id, field, other, owner);
    }
  }
  std::string changed;
  for (const std::string &field : update.fields) {
    if (!changed.empty())
      changed += ", ";
    changed += field;
  }
  REXBD_DEBUG("lua [{}] {} {} updated: {}", owner, table, update.id, changed);
  if (!built.empty())
    REXBD_WARN("lua [{}] {} {} was updated after {} was built, it takes "
               "effect at the next load from the title",
               owner, table, update.id, built);
}

std::string Signature(const SkillDefinition &d, const std::string &effects) {
  const SkillPresentation &p = d.presentation;
  std::string out;
  for (const std::string &field : d.given)
    out += field + ',';
  out += std::format("|{}|{}|{}|{}|{}|{}|{}|{}|{}|{}|{}|{}|{}|{}|{}|", d.name,
                     d.desc, d.command, d.subtype, d.usable, d.targetSide,
                     d.targetShape, d.reach, d.flags, d.mp, d.chargeTime,
                     d.charge, d.chargeArea, d.areaMode, effects);
  for (const std::string &key : p.given)
    out += key + ',';
  out += std::format("|{}|{}|{}|{}|{}|{}|", p.script, p.effId.value_or(0),
                     p.chargeId.value_or(0), p.chargeSub, p.reflectId,
                     p.reflectSub);
  for (const std::string &cue : p.cues)
    out += cue + ',';
  return out;
}

// ImpItemSkill__TranslateItemRow reads any other subtype as 0.
constexpr std::array<u32, 3> kItemSubtypesUse{0, 1, 2};
constexpr std::array<u32, 6> kItemSubtypesEquipment{0, 1, 2, 4, 5, 6};
constexpr std::array<u32, 7> kItemSubtypesKey{0, 1, 2, 4, 5, 6, 7};

std::span<const u32> ItemSubtypes(u32 engineType) {
  if (engineType == kItemEngineTypeEquipment)
    return kItemSubtypesEquipment;
  if (engineType == kItemEngineTypeKey)
    return kItemSubtypesKey;
  return kItemSubtypesUse;
}

std::string NumbersText(std::span<const u32> numbers) {
  std::string out;
  for (size_t i = 0; i < numbers.size(); ++i) {
    if (i)
      out += i + 1 == numbers.size() ? " or " : ", ";
    out += std::to_string(numbers[i]);
  }
  return out;
}

// bdItemGetCategory 0x822E2430 derives the tab from type and subtype.
ItemCategory DerivedCategory(u32 engineType, u32 subtype) {
  if (engineType <= 2) {
    if (subtype == 2)
      return ItemCategory::kCure;
    if (subtype == 0)
      return ItemCategory::kAttack;
    if (subtype == 1 || subtype == 3)
      return ItemCategory::kSupport;
  }
  if (engineType == kItemEngineTypeSpellbook)
    return subtype == kItemSubtypeSpellbook ? ItemCategory::kMagicbook
                                            : ItemCategory::kGrow;
  if (engineType == kItemEngineTypeEquipment)
    return ItemCategory::kEquip;
  return ItemCategory::kImportant;
}

std::span<const LuaField> CueField() {
  static constexpr std::array<LuaField, 1> field{{
      {.name = "se", .type = FieldType::kText,
       .text = "The name of a cue in the game's sound list."},
  }};
  return field;
}

constexpr std::string_view kEnemyZakoFile = "database\\enemy_zako_new.u16";
constexpr std::string_view kEnemyBossFile = "database\\enemy_boss_new.u16";
constexpr std::array<std::string_view, 2> kPreEnemyFiles{
    "database\\pre_enemy_zako.u16", "database\\pre_enemy_zako_act.u16"};
constexpr std::string_view kBattleModelFile =
    "database\\battle\\btl_model_info.csv";
constexpr u32 kBattleModelIdCell = 1;
constexpr std::string_view kEnemyDicFile = "database\\camp\\ene_dic_{}.u16";
constexpr std::string_view kEnemyDicMessageFile =
    "script\\message\\ene_dic_{}.u16";
constexpr std::string_view kEnemyDicModelFile =
    "database\\camp\\ene_dic_mdl.csv";
constexpr u32 kEnemyDicIdCell = 0;
constexpr u32 kEnemyDicNumberCell = 1;
constexpr u32 kEnemyDicTextCell = 10;
constexpr std::string_view kTextBreakers = "\t\"\r\n";
constexpr std::string_view kEnemyPatch = "lua:enemies:db";
constexpr std::string_view kEnemyFilesMount = "lua:enemies:files";

// The vector objects bdCharacterDataInit fills, each a word ahead of its
// first row pointer.
constexpr u32 kNamelistChrVector = 0x8277988C;
constexpr u32 kIdChrModelVector = 0x8277989C;
constexpr u32 kCharaModelPackVector = 0x827798BC;

// A file the engine reads per enemy by its number. script marks the motion
// script, whose sections are named by the number. download marks a file read
// through bdResolveDownloadPath.
struct EnemyFile {
  std::string_view path;
  bool download = false;
  bool script = false;
};

constexpr std::array<EnemyFile, 5> kEnemyFiles{{
    {"database\\model\\chara\\ene\\model_em{:03}.mdl"},
    {"database\\motcmd\\ene\\mtc_em{:03}.csv"},
    {"database\\battle\\motscr\\motscr_em{:03}.csv", false, true},
    {"database\\eneai\\em\\aix_em{:03}.csv", true},
    {"battle\\icon_enemy\\ic_em{:03}.dds"},
}};

std::string EnemyFilePath(std::string_view path, u32 id) {
  return std::vformat(path, std::make_format_args(id));
}

std::string ZakoId(u32 id) { return std::format("em{:03}", id); }

// bdCrc32: CRC-32 of the id text, polynomial 0x04C11DB7 from the top bit.
u32 ChrIdCrc(std::string_view id) {
  u32 crc = 0xFFFFFFFF;
  for (const char c : id) {
    crc ^= static_cast<u32>(static_cast<u8>(c)) << 24;
    for (int bit = 0; bit < 8; ++bit)
      crc = (crc & 0x80000000u) ? (crc << 1) ^ 0x04C11DB7u : crc << 1;
  }
  return ~crc;
}

template <size_t N>
bool SameText(const char (&text)[N], std::string_view wanted) {
  return std::string_view(text, strnlen(text, N)) == wanted;
}

template <size_t N> void PutText(char (&text)[N], std::string_view value) {
  std::memset(text, 0, N);
  std::memcpy(text, value.data(), std::min(value.size(), N - 1));
}

// The address of the first live row of a vector the test holds, or zero.
template <typename Row, typename Test>
u32 FindLiveRow(u32 first, u32 last, Test test) {
  constexpr u32 size = static_cast<u32>(sizeof(Row));
  if (!first || last < first ||
      (last - first) / size > MirrorCollection::kRowCap)
    return 0;
  for (u32 va = first; va + size <= last; va += size) {
    const Row *row = mem::try_at<const Row>(va);
    if (!row)
      return 0;
    if (test(*row))
      return va;
  }
  return 0;
}

// Writes the row over the live row at va, or when va is zero puts it at the
// end of the vector through insert, which copies it from a heap block.
template <typename Row, typename Insert>
bool PutLiveRow(u32 va, const Row &row, u32 vector, Insert insert) {
  if (va) {
    Row *live = mem::try_at<Row>(va);
    if (!live)
      return false;
    *live = row;
    return true;
  }
  const u32 block = mem::TitleAlloc(static_cast<u32>(sizeof(Row)));
  Row *copy = block ? mem::try_at<Row>(block) : nullptr;
  if (!copy)
    return false;
  *copy = row;
  insert(vector, block);
  mem::TitleFree(block);
  return true;
}

// The end position of a vector, as the iterator its insert takes.
template <typename Row> u64 VectorEnd(u32 vector) {
  const auto *rows = mem::try_at<const rex::kernel::GuestStdVector<
      Row, rex::kernel::GuestStdVectorLayout::kWithAllocator>>(vector);
  const u32 end = rows ? rows->last.GetAddress() : 0;
  return (static_cast<u64>(vector) << 32) | end;
}

// The motion script sections are named <emNNN_name.csv> at line starts.
std::vector<u8> RenamedScript(const std::vector<u8> &bytes, u32 base,
                              u32 id) {
  const std::string from = "<" + ZakoId(base) + "_";
  const std::string to = "<" + ZakoId(id) + "_";
  std::string text(bytes.begin(), bytes.end());
  for (size_t at = text.find(from); at != std::string::npos;
       at = text.find(from, at + to.size())) {
    if (at == 0 || text[at - 1] == '\n')
      text.replace(at, from.size(), to);
  }
  return std::vector<u8>(text.begin(), text.end());
}

std::span<const LuaField> EnemyResistFields() {
  static const std::vector<LuaField> fields = [] {
    std::vector<LuaField> out;
    for (const std::string_view name : kEnemyResistNames)
      if (!name.empty())
        out.push_back({.name = name, .type = FieldType::kWhole,
                       .low = -kInt32Max, .high = kInt32Max,
                       .text = "The enemy's resistance to the element or "
                               "status the field names."});
    return out;
  }();
  return fields;
}

std::span<const LuaField> EnemyRewardFields() {
  static const std::array<LuaField, 2> fields{{
      {.name = "item", .type = FieldType::kAny, .required = true,
       .text = "The item. An ITEM_ member, a db.item row, the table "
               "db.item:Add returns or an item id. In the drops list, 1000 "
               "to 1005 name a category instead of an item."},
      {.name = "rate", .type = FieldType::kWhole, .low = 0, .high = kInt32Max,
       .required = true,
       .text = "The weight of the entry. 0 or more."},
  }};
  return fields;
}

} // namespace

std::string GameTables::Name(u32 stringVA) {
  rex::kernel::GuestMemory *memory = mem::memory();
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

std::optional<std::string> GameTables::DisplayName(std::string_view id) {
  const MirrorRange rows = NamelistChrRows();
  if (id.empty() || !rows.first || rows.count > MirrorCollection::kRowCap)
    return std::nullopt;
  for (u32 i = 0; i < rows.count; ++i) {
    const u32 va = rows.first + i * static_cast<u32>(sizeof(NamelistChrRow_t));
    const auto *row = mem::try_at<const NamelistChrRow_t>(va);
    if (!row)
      return std::nullopt;
    if (std::string_view(row->id, KeyLength(row->id)) != id)
      continue;
    std::optional<std::string> text = MirrorCollection::WideText(
        va + static_cast<u32>(offsetof(NamelistChrRow_t, name)),
        kChrNameChars);
    if (text && text->empty())
      return std::nullopt;
    return text;
  }
  return std::nullopt;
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

const std::set<u32> &GameTables::ServedEffects() {
  if (servedEffects_.empty())
    for (const std::vector<std::string> &cells :
         RowCells(FileRows(ServedKey(kEffectTableFile))))
      if (const std::optional<u32> id = Number(cells.front()))
        servedEffects_.insert(*id);
  return servedEffects_;
}

const std::set<u32> &GameTables::ServedItemEffects() {
  if (servedItemEffects_.empty())
    for (const std::vector<std::string> &cells :
         RowCells(FileRows(ServedKey(kItemEffectFile))))
      if (const std::optional<u32> id = Number(cells.front()))
        servedItemEffects_.insert(*id);
  return servedItemEffects_;
}

bool GameTables::EffectExists(u32 id) {
  if (ServedEffects().contains(id))
    return true;
  for (const auto &[owner, effects] : addedEffects_)
    for (const AddedEffect &effect : effects)
      if (effect.id == id)
        return true;
  return false;
}

bool GameTables::ItemEffectExists(u32 id) {
  return ServedItemEffects().contains(id);
}

bool GameTables::IsLuaEffect(u32 id) const {
  for (const auto &[owner, effects] : addedEffects_)
    for (const AddedEffect &effect : effects)
      if (effect.id == id)
        return effect.lua;
  return false;
}

std::optional<u32>
GameTables::UnknownEffect(std::span<const u32> effects,
                          std::span<const u32> pendingEffects, bool itemEffects,
                          std::string &cell) {
  for (const u32 effect : effects) {
    if (!EffectExists(effect) &&
        std::find(pendingEffects.begin(), pendingEffects.end(), effect) ==
            pendingEffects.end() &&
        !(itemEffects && ItemEffectExists(effect)))
      return effect;
    if (!cell.empty())
      cell += ':';
    cell += std::to_string(effect);
  }
  return std::nullopt;
}

template <typename Update>
const Update *GameTables::StoreUpdate(UpdatesByOwner<Update> &updates,
                                      std::string_view owner, Update update) {
  std::vector<Update> &list = updates[std::string(owner)];
  const auto existing =
      std::find_if(list.begin(), list.end(), [&update](const Update &held) {
        return held.id == update.id;
      });
  if (existing != list.end()) {
    update.order = existing->order;
    if (*existing == update)
      return nullptr;
  }
  update.order = ++updateOrder_;
  const size_t at =
      existing != list.end() ? static_cast<size_t>(existing - list.begin())
                             : list.size();
  if (existing != list.end())
    *existing = std::move(update);
  else
    list.push_back(std::move(update));
  MountUpdates();
  return &list[at];
}

bool GameTables::ItemIsStock(u32 id) {
  return id != 0 && id <= FileRows(ServedKey(kItemTableFile)).size();
}

std::optional<std::string>
GameTables::AddItem(std::string_view owner, const ItemDefinition &definition) {
  std::optional<std::string> refused = DefineItem(owner, definition, true);
  if (!refused)
    ++definitions_;
  return refused;
}

std::optional<std::string>
GameTables::CheckItem(const ItemDefinition &definition) {
  return DefineItem({}, definition, false);
}

std::optional<std::string>
GameTables::DefineItem(std::string_view owner,
                       const ItemDefinition &definition, bool commit) {
  if (!definition.row.key.empty())
    return DefineNewItem(owner, definition, commit);
  const ItemDefinition &d = definition;
  const u32 id = d.id;
  const std::vector<std::string> table = FileRows(ServedKey(kItemTableFile));
  if (table.empty())
    return std::string("cannot read the item table file");
  if (id == 0 || id > table.size())
    return std::format("has no stock item {}", id);
  if (d.given.empty())
    return std::string("needs a field to change beside id");
  if (d.given.contains("name") && d.name.empty())
    return std::format("cannot give item {} an empty name", id);
  const auto breaks = [](const std::string &text) {
    return text.find_first_of(kTextBreakers) != std::string::npos;
  };
  const std::string_view broken = breaks(d.name)     ? "name"
                                  : breaks(d.record) ? "record"
                                  : breaks(d.desc)   ? "description"
                                                     : "";
  if (!broken.empty())
    return std::format("cannot write a tab, a double quote or a line break "
                       "in {}",
                       broken);
  if (d.given.contains("category") &&
      !RowWithId(FileRows(ServedKey(kItemConvFile)), kItemConvIdCell, id))
    return std::string("cannot set the category of an item the menus do not "
                       "list");

  std::string effects;
  if (d.given.contains("effects")) {
    const std::vector<std::string> cells =
        Cells(table[id - 1], Separator(table));
    const auto column = [&cells](ItemColumn at) {
      const u32 i = static_cast<u32>(at);
      return i < cells.size() ? Number(cells[i]) : std::optional<u32>();
    };
    if (column(ItemColumn::kFileType) == kItemFileTypeSpellbook &&
        column(ItemColumn::kSubtype) == kItemSubtypeSpellbook)
      return std::string("cannot change the spell of a spellbook");
    if (!d.effects.empty() && ServedEffects().empty())
      return std::string("cannot read the effect table file");
    if (const std::optional<u32> unknown =
            UnknownEffect(d.effects, {}, true, effects))
      return std::format("names effect {}, which is not a row of an effect "
                         "table or one a mod defined",
                         *unknown);
    if (column(ItemColumn::kFileType) == kItemFileTypeEquipment)
      for (const u32 effect : d.effects)
        if (IsLuaEffect(effect))
          return std::format("cannot give effect {} to equipment item {}. An "
                             "effect written in Lua runs only from a skill "
                             "or a used item",
                             effect, id);
  }
  if (!commit)
    return std::nullopt;

  UpdatedItem updated;
  updated.id = id;
  updated.fields.assign(d.given.begin(), d.given.end());
  updated.definition = d;
  updated.effects = effects;
  if (const UpdatedItem *stored =
          StoreUpdate(updatedItems_, owner, std::move(updated)))
    LogUpdate(updatedItems_, owner, *stored, "item",
              mem::global_load(addr::kItemTable) ? "the item table" : "");
  return std::nullopt;
}

std::optional<std::string>
GameTables::DefineNewItem(std::string_view owner,
                          const ItemDefinition &definition, bool commit) {
  const ItemDefinition &d = definition;
  const std::string key = d.row.Text();
  const std::vector<std::string> table = FileRows(ServedKey(kItemTableFile));
  if (table.empty())
    return std::string("cannot read the item table file");
  if (d.name.empty())
    return std::format("cannot give item '{}' an empty name", key);
  const auto breaks = [](const std::string &text) {
    return text.find_first_of(kTextBreakers) != std::string::npos;
  };
  const std::string_view broken = breaks(d.name)     ? "name"
                                  : breaks(d.record) ? "record"
                                  : breaks(d.desc)   ? "description"
                                                     : "";
  if (!broken.empty())
    return std::format("cannot write a tab, a double quote or a line break "
                       "in {}",
                       broken);
  if (d.engineType > kItemEngineTypeMax)
    return std::format("gives item '{}' engine type {}, and an item takes "
                       "engine type 0 to {}",
                       key, d.engineType, kItemEngineTypeMax);
  const std::span<const u32> subtypes = ItemSubtypes(d.engineType);
  if (std::find(subtypes.begin(), subtypes.end(), d.subtype) ==
      subtypes.end())
    return std::format("gives item '{}' subtype {}, and engine type {} takes "
                       "subtype {}",
                       key, d.subtype, d.engineType, NumbersText(subtypes));

  const bool spellbook = d.engineType == kItemEngineTypeSpellbook &&
                         d.subtype == kItemSubtypeSpellbook;
  if (spellbook) {
    if (!d.given.contains("spell"))
      return std::format("needs spell for item '{}', which is a spellbook",
                         key);
    if (d.spell == 0 || d.spell > kItemSpellMax)
      return std::format("gives item '{}' spell {}, and a spellbook teaches "
                         "only stock spells 1 to {}",
                         key, d.spell, kItemSpellMax);
    if (d.given.contains("effects"))
      return std::format("cannot give effects to item '{}', a spellbook "
                         "teaches its spell and takes no effects",
                         key);
  } else if (d.given.contains("spell")) {
    return std::format("cannot give spell to item '{}', only a spellbook of "
                       "engine type {} and subtype {} takes it",
                       key, kItemEngineTypeSpellbook, kItemSubtypeSpellbook);
  }

  if (!d.effects.empty() && ServedEffects().empty())
    return std::string("cannot read the effect table file");
  std::string effects;
  if (const std::optional<u32> unknown =
          UnknownEffect(d.effects, {}, true, effects))
    return std::format("names effect {}, which is not a row of an effect "
                       "table or one a mod defined",
                       *unknown);
  if (d.engineType == kItemEngineTypeEquipment)
    for (const u32 effect : d.effects)
      if (IsLuaEffect(effect))
        return std::format("cannot give effect {} to equipment item '{}'. An "
                           "effect written in Lua runs only from a skill or "
                           "a used item",
                           effect, key);
  if (d.given.contains("picture"))
    if (std::optional<std::string> refused = PictureRefused(d, key))
      return refused;
  if (d.given.contains("notebook_number"))
    if (std::optional<std::string> refused = NotebookNumberRefused(d, key))
      return refused;
  if (!commit)
    return std::nullopt;

  std::vector<std::string> cells(kItemColumnCount);
  const auto set = [&cells](ItemColumn column, std::string text) {
    cells[static_cast<u32>(column)] = std::move(text);
  };
  set(ItemColumn::kFileType, std::to_string(kItemFileTypeOf[d.engineType]));
  set(ItemColumn::kSubtype, std::to_string(d.subtype));
  set(ItemColumn::kUsable, std::to_string(d.usable));
  set(ItemColumn::kReach, std::to_string(d.reach));
  set(ItemColumn::kTargetShape, std::to_string(d.targetShape));
  set(ItemColumn::kTargetSide, std::to_string(d.targetSide));
  set(ItemColumn::kFlags, std::to_string(d.flags));
  set(ItemColumn::kEffects, effects);
  set(ItemColumn::kPrice, std::to_string(d.price));
  set(ItemColumn::kSpell, spellbook ? std::to_string(d.spell) : std::string());
  set(ItemColumn::kIcon, std::to_string(d.icon));

  AddedItem added;
  added.row = d.row;
  added.owner = std::string(owner);
  added.table = std::move(cells);
  added.words = {d.name, {}, d.record, d.desc};
  added.category =
      d.given.contains("category")
          ? d.category
          : static_cast<u32>(DerivedCategory(d.engineType, d.subtype));
  if (d.given.contains("picture"))
    added.picture = d.pictureFile;
  if (d.given.contains("notebook_number"))
    added.notebookNumber = d.notebookNumber;

  ItemIdsFixed();
  const std::vector<AddedItem> before = addedItems_;
  const u32 firstBefore = itemFirst_;
  if (!itemIdsFixed_)
    itemFirst_ = static_cast<u32>(table.size()) + 1;
  const auto existing =
      std::find_if(addedItems_.begin(), addedItems_.end(),
                   [&d](const AddedItem &item) { return item.row == d.row; });
  if (existing != addedItems_.end() && *existing == added &&
      itemFirst_ == firstBefore)
    return std::nullopt;
  if (existing != addedItems_.end()) {
    *existing = std::move(added);
  } else {
    addedItems_.push_back(std::move(added));
    if (!itemIdsFixed_)
      std::sort(addedItems_.begin(), addedItems_.end(),
                [](const AddedItem &a, const AddedItem &b) {
                  return a.row < b.row;
                });
  }
  if (std::optional<std::string> refused = MountItems()) {
    addedItems_ = before;
    itemFirst_ = firstBefore;
    MountItems();
    return refused;
  }
  if (!shopEdits_.empty() || !addedShops_.empty())
    MountShops();
  if (!addedEnemies_.empty())
    MountEnemies();
  if (mem::global_load(addr::kItemTable))
    REXBD_WARN("lua [{}] item '{}' was defined after the item table was "
               "built, it takes effect at the next load from the title",
               owner, key);
  return std::nullopt;
}

bool GameTables::ItemIdsFixed() {
  if (!itemIdsFixed_ && itemFirst_ && mem::global_load(addr::kItemTable) &&
      mem::global_load(addr::kItemTableFill) >= itemFirst_)
    itemIdsFixed_ = true;
  return itemIdsFixed_;
}

std::optional<std::string>
GameTables::NotebookNumberRefused(const ItemDefinition &d,
                                  std::string_view key) {
  const u32 number = d.notebookNumber;
  if (number >= kItemConvCodeFirst && number < kItemConvModDisplayFirst)
    return std::format("gives item '{}' notebook number {}, and the item list "
                       "gives {} to {} to stock items",
                       key, number, kItemConvCodeFirst,
                       kItemConvModDisplayFirst - 1);
  const vfs::Key conv = ServedKey(kItemConvFile);
  const std::vector<std::string> rows = FileRows(conv);
  const char separator = Separator(rows);
  for (const std::string &row : rows) {
    if (row.starts_with('#'))
      continue;
    const std::vector<std::string> cells = Cells(row, separator);
    if (cells.size() > kItemConvNumberCell &&
        Number(cells[kItemConvNumberCell]) == number)
      return std::format("gives item '{}' notebook number {}, and item {} of "
                         "{} holds it",
                         key, number, cells[kItemConvIdCell], conv.str());
  }
  for (const AddedItem &item : addedItems_)
    if (item.defined && item.row != d.row && item.notebookNumber == number)
      return std::format("gives item '{}' notebook number {}, and item '{}' "
                         "holds it",
                         key, number, item.row.Text());
  return std::nullopt;
}

void GameTables::MountPictures() {
  vfs::FileSystem &files = vfs::VFS::Get().Files();
  auto mount = std::make_shared<vfs::LooseMount>();
  for (size_t i = 0; i < addedItems_.size(); ++i) {
    if (!addedItems_[i].defined || addedItems_[i].picture.empty())
      continue;
    const u32 id = itemFirst_ + static_cast<u32>(i);
    mount->Set(vfs::Key::FromRelative(
                   std::vformat(kItemPictureFile, std::make_format_args(id))),
               addedItems_[i].picture);
  }
  if (mount->KeyCount() == 0) {
    files.Remove(kItemPictureMount);
    return;
  }
  files.Add(std::string(kItemPictureMount), vfs::kPriorityGenerated,
            std::move(mount));
}

std::optional<std::string> GameTables::MountItems() {
  MountPictures();
  vfs::FileSystem &files = vfs::VFS::Get().Files();
  if (addedItems_.empty()) {
    files.Remove(kItemPatch);
    return std::nullopt;
  }

  vfs::DbBlocks blocks;
  const auto add = [this, &blocks](const vfs::Key &key,
                                   std::vector<std::string> AddedItem::*cells) {
    const char separator = Separator(FileRows(key));
    std::string text;
    for (const AddedItem &item : addedItems_)
      text += WordRow(item.*cells, separator) + std::string(kLineBreak);
    blocks[key].push_back(std::move(text));
  };
  for (const vfs::Key &key : KeyVariants(kItemTableFile))
    add(key, &AddedItem::table);
  for (const std::string_view language : kWordLanguages) {
    for (const vfs::Key &key : KeyVariants(
             std::format("database\\{}_{}.u16", kItemWordStem, language)))
      add(key, &AddedItem::words);
    add(vfs::Key::FromRelative(std::format("script\\message\\{}_{}.u16",
                                           kItemWordStem, language)),
        &AddedItem::words);
  }
  files.AddPatch(std::string(kItemPatch), vfs::kPriorityMod, {}, {},
                 std::move(blocks));

  const vfs::Key tableKey = ServedKey(kItemTableFile);
  const vfs::Key wordKey = ServedKey(kItemWordFile);
  const size_t tableRows = LoadedRowCount(ServedRows(tableKey));
  const size_t wordRows = LoadedRowCount(ServedRows(wordKey));
  if (wordRows == 0) {
    REXBD_WARN("game_tables cannot read {} to check its rows against {}",
               wordKey.str(), tableKey.str());
    return std::nullopt;
  }
  if (tableRows != wordRows)
    return std::format("leaves {} rows in {} and {} rows in {}, and the two "
                       "files must hold the same number of rows",
                       tableRows, tableKey.str(), wordRows, wordKey.str());
  return std::nullopt;
}

std::optional<std::string> GameTables::EditShop(std::string_view owner,
                                                u32 shop, u32 item,
                                                std::optional<u32> price,
                                                bool remove) {
  if (std::optional<std::string> refused = ShopRefused(shop))
    return refused;
  const ModRowKey *row = ItemRow(item);
  const bool added = row && DefinedItemId(*row) == item;
  if (!ItemIsStock(item) && !added)
    return std::format("takes a stock item or one db.item:Add added, and {} "
                       "is neither",
                       item);
  std::erase_if(shopEdits_, [&](const ShopEdit &edit) {
    return edit.owner == owner && edit.shop == shop && edit.item == item;
  });
  shopEdits_.push_back({std::string(owner), shop, item, price, remove});
  MountShops();
  return std::nullopt;
}

std::optional<std::string> GameTables::ShopRefused(u32 shop) const {
  if (AddedShopOf(shop))
    return std::nullopt;
  const std::string file = ShopFile(shop);
  if (shop == 0 || shop > kShopMax ||
      !vfs::VFS::Get().Files().Base(vfs::Key::FromRelative(file)))
    return std::format("takes a stock shop or one shop.Add added, and {} "
                       "does not exist",
                       file);
  return std::nullopt;
}

const GameTables::AddedShop *GameTables::AddedShopOf(u32 number) const {
  for (const AddedShop &shop : addedShops_)
    if (shop.number == number)
      return &shop;
  return nullptr;
}

std::optional<std::string> GameTables::AddShop(std::string_view owner,
                                               const ModRowKey &row,
                                               std::vector<ShopGood> goods,
                                               u32 &number) {
  const std::string header = ShopFile(kShopHeaderFile);
  if (!vfs::VFS::Get().Files().Base(vfs::Key::FromRelative(header)))
    return std::format("cannot read {}, the file a new shop copies its "
                       "header row from",
                       header);
  for (size_t i = 0; i < goods.size(); ++i) {
    ShopGood &good = goods[i];
    if (const ModRowKey *added = ItemRow(good.item))
      good.added = *added;
    if (good.added ? DefinedItemId(*good.added) != good.item
                   : !ItemIsStock(good.item))
      return std::format("takes a stock item or one db.item:Add added, and "
                         "{} is neither",
                         good.item);
    for (size_t j = 0; j < i; ++j)
      if (goods[j].item == good.item)
        return std::format("lists item {} twice", good.item);
  }

  const auto kept = shopNumbers_.find(row);
  if (kept != shopNumbers_.end()) {
    number = kept->second;
  } else {
    std::set<u32> taken;
    for (const auto &[key, held] : shopNumbers_)
      taken.insert(held);
    number = 0;
    for (u32 n = kShopAddedFirst; n <= kShopAddedLast && !number; ++n)
      if (!taken.contains(n))
        number = n;
    if (!number)
      return std::format("has no free shop number, the {} numbers from {} to "
                         "{} are in use",
                         kShopAddedLast - kShopAddedFirst + 1, kShopAddedFirst,
                         kShopAddedLast);
    shopNumbers_[row] = number;
    REXBD_DEBUG("game_tables shop '{}' takes number {} this run", row.Text(),
                number);
  }
  std::erase_if(addedShops_,
                [&row](const AddedShop &shop) { return shop.row == row; });
  addedShops_.push_back({row, std::string(owner), number, std::move(goods)});
  MountShops();
  return std::nullopt;
}

void GameTables::MountShops() {
  vfs::FileSystem &files = vfs::VFS::Get().Files();
  const auto stale = [this](const ShopEdit &edit) {
    const ModRowKey *added = ItemRow(edit.item);
    return !edit.remove && added && DefinedItemId(*added) != edit.item;
  };
  vfs::DbEdits edits;
  for (const ShopEdit &edit : shopEdits_) {
    if (stale(edit) || edit.shop >= kShopAddedFirst)
      continue;
    const std::string match = std::to_string(edit.item);
    const std::string row =
        edit.remove ? std::string() : ShopRow(edit.item, edit.price);
    edits[vfs::Key::FromRelative(ShopFile(edit.shop))].push_back(
        {kShopIdCell, match, std::nullopt, row, edit.remove});
  }
  if (edits.empty())
    files.Remove(kShopPatch);
  else
    files.AddPatch(std::string(kShopPatch), vfs::kPriorityMod, {},
                   std::move(edits));

  const std::optional<vfs::ReadResult> header = files.Base(
      vfs::Key::FromRelative(ShopFile(kShopHeaderFile)));
  const vfs::TableText table =
      vfs::TableText::Decode(header ? header->bytes : std::vector<u8>());
  const std::vector<std::string_view> headerRows = table.Rows();
  if (addedShops_.empty() || headerRows.empty()) {
    files.Remove(kShopFilesMount);
    return;
  }
  const std::string_view headerRow = headerRows.front();
  auto mount = std::make_shared<vfs::GeneratedMount>();
  for (const AddedShop &shop : addedShops_) {
    std::vector<std::pair<u32, std::optional<u32>>> rows;
    for (const ShopGood &good : shop.goods)
      if (!good.added || DefinedItemId(*good.added))
        rows.emplace_back(good.added ? *DefinedItemId(*good.added) : good.item,
                          good.price);
    for (const ShopEdit &edit : shopEdits_) {
      if (edit.shop != shop.number || stale(edit))
        continue;
      const auto held = [&edit](const std::pair<u32, std::optional<u32>> &r) {
        return r.first == edit.item;
      };
      if (edit.remove) {
        std::erase_if(rows, held);
        continue;
      }
      const auto found = std::find_if(rows.begin(), rows.end(), held);
      if (found != rows.end())
        found->second = edit.price;
      else
        rows.emplace_back(edit.item, edit.price);
    }
    std::string text = std::string(headerRow) + std::string(kLineBreak);
    for (const auto &[item, price] : rows)
      text += ShopRow(item, price) + std::string(kLineBreak);
    std::vector<u8> bytes = table.Encode(text);
    for (const vfs::Key &key : KeyVariants(ShopFile(shop.number)))
      mount->Set(key, [bytes] { return bytes; });
  }
  files.Add(std::string(kShopFilesMount), vfs::kPriorityGenerated,
            std::move(mount));
}

const ModRowKey *GameTables::ItemRow(u32 id) const {
  if (!itemFirst_ || id < itemFirst_ || id - itemFirst_ >= addedItems_.size())
    return nullptr;
  return &addedItems_[id - itemFirst_].row;
}

std::optional<u32> GameTables::FindItemId(const ModRowKey &row) const {
  for (size_t i = 0; i < addedItems_.size(); ++i)
    if (addedItems_[i].row == row)
      return itemFirst_ + static_cast<u32>(i);
  return std::nullopt;
}

std::optional<u32> GameTables::DefinedItemId(const ModRowKey &row) const {
  for (size_t i = 0; i < addedItems_.size(); ++i)
    if (addedItems_[i].defined && addedItems_[i].row == row)
      return itemFirst_ + static_cast<u32>(i);
  return std::nullopt;
}

std::vector<ItemListEntry> GameTables::ItemListEntries() const {
  std::set<u32> given;
  for (const AddedItem &item : addedItems_)
    if (item.defined && item.notebookNumber)
      given.insert(item.notebookNumber);
  std::vector<ItemListEntry> entries;
  u32 next = kItemConvModDisplayFirst;
  for (size_t i = 0; i < addedItems_.size(); ++i) {
    const AddedItem &item = addedItems_[i];
    if (!item.defined)
      continue;
    u32 number = item.notebookNumber;
    if (!number) {
      while (given.contains(next))
        ++next;
      number = next++;
    }
    entries.push_back(
        {itemFirst_ + static_cast<u32>(i), number, item.category});
  }
  return entries;
}

bool GameTables::EnemyIsStock(u32 id, bool boss) {
  if (!boss && id >= kEnemyAddedFirst && id <= kEnemyAddedLast)
    return false;
  return RowWithId(FileRows(ServedKey(boss ? kEnemyBossFile : kEnemyZakoFile)),
                   static_cast<u32>(EnemyColumn::kNumber), id)
      .has_value();
}

std::optional<std::string>
GameTables::AddEnemy(std::string_view owner,
                     const EnemyDefinition &definition) {
  std::optional<std::string> refused = DefineEnemy(owner, definition, true);
  if (!refused)
    ++definitions_;
  return refused;
}

std::optional<std::string>
GameTables::CheckEnemy(const EnemyDefinition &definition) {
  return DefineEnemy({}, definition, false);
}

std::optional<std::string>
GameTables::EnemyFieldsRefused(const EnemyDefinition &d,
                               const std::string &enemy) const {
  if (d.given.contains("name")) {
    if (d.name.empty())
      return std::format("cannot give enemy {} an empty name", enemy);
    if (d.name.find_first_of(kWordBreakers) != std::string::npos)
      return std::string("cannot write a comma, a tab, a double quote or a "
                         "line break in name");
    const size_t units = rex::string::ToUTF16(d.name).size();
    if (units > kEnemyNameUnits)
      return std::format("gives enemy {} a name of {} UTF-16 units, and a "
                         "name holds at most {}",
                         enemy, units, kEnemyNameUnits);
  }
  if (d.bestiary.find_first_of(kTextBreakers) != std::string::npos)
    return std::string("cannot write a tab, a double quote or a line break "
                       "in bestiary");
  const std::array<std::pair<std::string_view, const std::vector<EnemyReward> *>,
                   2>
      lists{{{"drops", &d.drops}, {"steals", &d.steals}}};
  for (const auto &[list, rewards] : lists) {
    if (rewards->size() > kEnemyRewardSlots)
      return std::format("gives enemy {} {} {}, and an enemy holds at most {}",
                         enemy, rewards->size(), list, kEnemyRewardSlots);
    for (const EnemyReward &reward : *rewards)
      if (reward.added && !FindItemId(*reward.added))
        return std::format("names item '{}' in {}, which no mod added",
                           reward.added->Text(), list);
  }
  return std::nullopt;
}

std::optional<std::string>
GameTables::DefineEnemy(std::string_view owner,
                        const EnemyDefinition &definition, bool commit) {
  if (!definition.row.key.empty())
    return DefineNewEnemy(owner, definition, commit);
  const EnemyDefinition &d = definition;
  const u32 number = d.boss ? d.id - kEnemyBossIdBase : d.id;
  if ((d.boss && d.id < kEnemyBossIdBase) || !EnemyIsStock(number, d.boss))
    return std::format("has no stock {} {}", d.boss ? "boss" : "zako", d.id);
  if (d.given.empty())
    return std::string("needs a field to change beside id");
  if (std::optional<std::string> refused =
          EnemyFieldsRefused(d, std::to_string(d.id)))
    return refused;
  if (!commit)
    return std::nullopt;

  UpdatedEnemy updated;
  updated.id = d.id;
  updated.fields.assign(d.given.begin(), d.given.end());
  updated.definition = d;
  if (const UpdatedEnemy *stored =
          StoreUpdate(updatedEnemies_, owner, std::move(updated)))
    LogUpdate(updatedEnemies_, owner, *stored, d.boss ? "boss" : "zako",
              ScriptManTask::EnemyZako().Size() ? "the enemy table" : "");
  return std::nullopt;
}

std::optional<std::string>
GameTables::DefineNewEnemy(std::string_view owner,
                           const EnemyDefinition &definition, bool commit) {
  const EnemyDefinition &d = definition;
  const std::string key = d.row.Text();
  if (FileRows(ServedKey(kEnemyZakoFile)).empty())
    return std::string("cannot read the zako table file");
  if (!EnemyIsStock(d.base, false))
    return std::format("takes a stock zako as base, and {} is not one",
                       d.base);
  if (std::optional<std::string> refused =
          EnemyFieldsRefused(d, "'" + key + "'"))
    return refused;
  const auto existing = std::find_if(
      addedEnemies_.begin(), addedEnemies_.end(),
      [&d](const AddedEnemy &enemy) { return enemy.definition.row == d.row; });
  constexpr size_t kVariantMax = kEnemyAddedLast - kEnemyAddedFirst + 1;
  if (existing == addedEnemies_.end() && addedEnemies_.size() >= kVariantMax)
    return std::format("cannot add enemy '{}', the zako ids {} to {} are all "
                       "taken",
                       key, kEnemyAddedFirst, kEnemyAddedLast);
  if (!commit)
    return std::nullopt;

  AddedEnemy added{std::string(owner), true, d};
  const bool isNew = existing == addedEnemies_.end();
  if (!isNew && *existing == added)
    return std::nullopt;
  if (!isNew) {
    *existing = std::move(added);
  } else {
    addedEnemies_.push_back(std::move(added));
    if (!enemyIdsFixed_)
      std::sort(addedEnemies_.begin(), addedEnemies_.end(),
                [](const AddedEnemy &a, const AddedEnemy &b) {
                  return a.definition.row < b.definition.row;
                });
  }
  MountEnemies();
  WriteEnemyRows(false);
  if (enemyIdsFixed_ && isNew)
    REXBD_WARN("lua [{}] enemy '{}' was defined after the enemy tables were "
               "built, it takes effect at the next load from the title",
               owner, key);
  return std::nullopt;
}

void GameTables::EnemyCells(std::vector<std::string> &cells,
                            const EnemyDefinition &d) const {
  const auto itemId = [this](const EnemyReward &reward) -> std::string {
    const std::optional<u32> id =
        reward.added ? FindItemId(*reward.added) : std::optional(reward.item);
    return id && *id ? std::to_string(*id) : std::string();
  };
  const auto rewards = [&](EnemyColumn first,
                           const std::vector<EnemyReward> &list) {
    for (u32 slot = 0; slot < kEnemyRewardSlots; ++slot) {
      const u32 at = static_cast<u32>(first) + slot * 2;
      cells[at] = slot < list.size() ? itemId(list[slot]) : std::string();
      cells[at + 1] =
          slot < list.size() ? std::to_string(list[slot].rate) : std::string();
    }
  };
  cells.resize(std::max<size_t>(cells.size(), kEnemyColumnCount));
  if (d.given.contains("name"))
    cells[static_cast<u32>(EnemyColumn::kName)] = d.name;
  for (const auto &[column, value] : d.cells)
    cells[column] = std::to_string(value);
  if (d.given.contains("drops"))
    rewards(EnemyColumn::kDropFirst, d.drops);
  if (d.given.contains("steals"))
    rewards(EnemyColumn::kStealFirst, d.steals);
}

void GameTables::MountEnemies() {
  vfs::FileSystem &files = vfs::VFS::Get().Files();
  if (addedEnemies_.empty()) {
    files.Remove(kEnemyPatch);
    files.Remove(kEnemyFilesMount);
    return;
  }

  vfs::DbInserts inserts;
  vfs::DbBlocks blocks;
  for (const vfs::Key &key : KeyVariants(kEnemyZakoFile)) {
    const std::vector<std::string> rows = FileRows(key);
    const char separator = Separator(rows);
    std::string text;
    for (size_t i = 0; i < addedEnemies_.size(); ++i) {
      const EnemyDefinition &d = addedEnemies_[i].definition;
      std::optional<FoundRow> base =
          RowWithId(rows, static_cast<u32>(EnemyColumn::kNumber), d.base);
      if (!base)
        continue;
      std::vector<std::string> &cells = base->cells;
      EnemyCells(cells, d);
      cells[static_cast<u32>(EnemyColumn::kNumber)] =
          std::format("{:03}", kEnemyAddedFirst + i);
      text += Joined(cells, separator) + std::string(kLineBreak);
    }
    if (!text.empty())
      inserts[key].push_back(std::move(text));
  }
  for (const std::string_view file : kPreEnemyFiles)
    for (const vfs::Key &key : KeyVariants(file)) {
      const std::vector<std::string> rows = FileRows(key);
      const char separator = Separator(rows);
      std::string text;
      for (size_t i = 0; i < addedEnemies_.size(); ++i) {
        std::optional<FoundRow> base = RowWithId(
            rows, 0, addedEnemies_[i].definition.base);
        if (!base)
          continue;
        base->cells[0] = std::format("{:03}", kEnemyAddedFirst + i);
        text += Joined(base->cells, separator) + std::string(kLineBreak);
      }
      if (!text.empty())
        inserts[key].push_back(std::move(text));
    }
  for (const vfs::Key &key : KeyVariants(kBattleModelFile)) {
    const std::vector<std::string> rows = FileRows(key);
    const char separator = Separator(rows);
    std::string text;
    for (size_t i = 0; i < addedEnemies_.size(); ++i) {
      const std::string base = ZakoId(addedEnemies_[i].definition.base);
      for (const std::string &row : rows) {
        std::vector<std::string> cells = Cells(row, separator);
        if (cells.size() <= kBattleModelIdCell ||
            cells[kBattleModelIdCell] != base)
          continue;
        cells[kBattleModelIdCell] =
            ZakoId(kEnemyAddedFirst + static_cast<u32>(i));
        text += Joined(cells, separator) + std::string(kLineBreak);
        break;
      }
    }
    if (!text.empty())
      blocks[key].push_back(std::move(text));
  }

  // The bestiary rows go after the stock rows, numbered past the highest
  // stock number. The parser skips rows that start with '#'.
  const auto dictionary = [this, &blocks](const vfs::Key &key, bool words) {
    const std::vector<std::string> rows = FileRows(key);
    const char separator = Separator(rows);
    u32 number = 0;
    for (const std::string &row : rows) {
      if (row.starts_with('#'))
        continue;
      const std::vector<std::string> cells = QuotedCells(row, separator);
      if (cells.size() > kEnemyDicNumberCell)
        number = std::max(number,
                          Number(cells[kEnemyDicNumberCell]).value_or(0));
    }
    std::string text;
    for (size_t i = 0; i < addedEnemies_.size(); ++i) {
      const EnemyDefinition &d = addedEnemies_[i].definition;
      for (const std::string &row : rows) {
        if (row.starts_with('#'))
          continue;
        std::vector<std::string> cells = QuotedCells(row, separator);
        if (Number(cells[kEnemyDicIdCell]) != d.base)
          continue;
        cells[kEnemyDicIdCell] = std::to_string(kEnemyAddedFirst + i);
        if (words) {
          cells.resize(std::max<size_t>(cells.size(), kEnemyDicTextCell + 1));
          cells[kEnemyDicNumberCell] = std::to_string(number + 1 + i);
          if (d.given.contains("bestiary"))
            cells[kEnemyDicTextCell] =
                d.bestiary.find(separator) != std::string::npos
                    ? "\"" + d.bestiary + "\""
                    : d.bestiary;
        }
        text += Joined(cells, separator) + std::string(kLineBreak);
        break;
      }
    }
    if (!text.empty())
      blocks[key].push_back(std::move(text));
  };
  for (const std::string_view language : kWordLanguages) {
    const std::string file =
        std::vformat(kEnemyDicFile, std::make_format_args(language));
    for (const vfs::Key &key : KeyVariants(file))
      dictionary(key, true);
    dictionary(vfs::Key::FromRelative(std::vformat(
                   kEnemyDicMessageFile, std::make_format_args(language))),
               true);
  }
  for (const vfs::Key &key : KeyVariants(kEnemyDicModelFile))
    dictionary(key, false);

  files.AddPatch(std::string(kEnemyPatch), vfs::kPriorityMod, {}, {},
                 std::move(blocks), std::move(inserts));

  auto mount = std::make_shared<vfs::GeneratedMount>();
  for (size_t i = 0; i < addedEnemies_.size(); ++i) {
    const u32 id = kEnemyAddedFirst + static_cast<u32>(i);
    const u32 base = addedEnemies_[i].definition.base;
    for (const EnemyFile &file : kEnemyFiles) {
      const std::string from = EnemyFilePath(file.path, base);
      const std::string to = EnemyFilePath(file.path, id);
      std::vector<vfs::Key> sources{vfs::Key::FromRelative(from)};
      std::vector<vfs::Key> targets{vfs::Key::FromRelative(to)};
      if (file.download) {
        sources = KeyVariants(from);
        targets = KeyVariants(to);
      }
      for (size_t k = 0; k < sources.size(); ++k) {
        std::optional<vfs::ReadResult> read = files.Base(sources[k]);
        if (!read)
          continue;
        std::vector<u8> bytes = file.script
                                    ? RenamedScript(read->bytes, base, id)
                                    : std::move(read->bytes);
        mount->Set(targets[k], [bytes = std::move(bytes)] { return bytes; });
      }
    }
  }
  files.Add(std::string(kEnemyFilesMount), vfs::kPriorityGenerated,
            std::move(mount));
}

void GameTables::BuildEnemies() {
  if (!enemyIdsFixed_ && !addedEnemies_.empty()) {
    enemyIdsFixed_ = true;
    REXBD_DEBUG("game_tables zako variants take ids {} to {} this run",
                kEnemyAddedFirst,
                kEnemyAddedFirst + addedEnemies_.size() - 1);
  }
  WriteEnemyRows(true);
}

void GameTables::WriteEnemyRows(bool append) {
  for (size_t i = 0; i < addedEnemies_.size(); ++i) {
    const u32 id = kEnemyAddedFirst + static_cast<u32>(i);
    if (!append && !liveEnemies_.contains(id))
      continue;
    const EnemyDefinition &d = addedEnemies_[i].definition;
    const std::string variant = ZakoId(id);
    const std::string base = ZakoId(d.base);

    const u32 namesFirst = mem::global_load(addr::kNamelistChrRows);
    const u32 namesLast = mem::global_load(addr::kNamelistChrRowsEnd);
    const u32 baseName = FindLiveRow<NamelistChrRow_t>(
        namesFirst, namesLast,
        [&base](const NamelistChrRow_t &row) { return SameText(row.id, base); });
    if (const NamelistChrRow_t *from =
            baseName ? mem::try_at<const NamelistChrRow_t>(baseName)
                     : nullptr) {
      NamelistChrRow_t row = *from;
      PutText(row.id, variant);
      row.crc = ChrIdCrc(variant);
      if (d.given.contains("name")) {
        const std::u16string wide = rex::string::ToUTF16(d.name);
        for (be_u16 &unit : row.name)
          unit = u16{0};
        for (size_t c = 0; c < wide.size() && c + 1 < kChrNameChars; ++c)
          row.name[c] = static_cast<u16>(wide[c]);
      }
      const u32 at = FindLiveRow<NamelistChrRow_t>(
          namesFirst, namesLast, [&variant](const NamelistChrRow_t &r) {
            return SameText(r.id, variant);
          });
      PutLiveRow(at, row, kNamelistChrVector, [](u32 vector, u32 block) {
        NamelistChrInsert(vector, VectorEnd<NamelistChrRow_t>(vector), 1,
                          block);
      });
    }

    const u32 modelsFirst = mem::global_load(addr::kIdChrModelRows);
    const u32 modelsLast = mem::global_load(addr::kIdChrModelRowsEnd);
    const u32 baseModel = FindLiveRow<IdChrModelRow_t>(
        modelsFirst, modelsLast, [&base](const IdChrModelRow_t &row) {
          return SameText(row.modelId, base);
        });
    if (const IdChrModelRow_t *from =
            baseModel ? mem::try_at<const IdChrModelRow_t>(baseModel)
                      : nullptr) {
      IdChrModelRow_t row = *from;
      PutText(row.modelId, variant);
      const u32 at = FindLiveRow<IdChrModelRow_t>(
          modelsFirst, modelsLast, [&variant](const IdChrModelRow_t &r) {
            return SameText(r.modelId, variant);
          });
      PutLiveRow(at, row, kIdChrModelVector, [](u32 vector, u32 block) {
        IdChrModelInsert(vector, VectorEnd<IdChrModelRow_t>(vector), 1,
                         block);
      });
    }

    const u32 packsFirst = mem::global_load(addr::kCharaModelPacks);
    const u32 packsLast = mem::global_load(addr::kCharaModelPacksEnd);
    const std::string baseModelFile = "model_" + base + ".mdl";
    const std::string variantModelFile = "model_" + variant + ".mdl";
    const u32 basePack = FindLiveRow<CharaModelPack_t>(
        packsFirst, packsLast, [&baseModelFile](const CharaModelPack_t &row) {
          return SameText(row.model, baseModelFile);
        });
    const CharaModelPack_t *fromPack =
        basePack ? mem::try_at<const CharaModelPack_t>(basePack) : nullptr;
    CharaModelPack_t pack{};
    PutText(pack.model, variantModelFile);
    if (fromPack)
      std::memcpy(pack.ipk, fromPack->ipk, sizeof(pack.ipk));
    else
      PutText(pack.ipk, base + ".ipk");
    const u32 at = FindLiveRow<CharaModelPack_t>(
        packsFirst, packsLast, [&variantModelFile](const CharaModelPack_t &r) {
          return SameText(r.model, variantModelFile);
        });
    PutLiveRow(at, pack, kCharaModelPackVector, [](u32 vector, u32 block) {
      CharaModelPackPushBack(vector, block);
    });
    liveEnemies_.insert(id);
  }
}

const ModRowKey *GameTables::EnemyRow(u32 id) const {
  if (id < kEnemyAddedFirst || id - kEnemyAddedFirst >= addedEnemies_.size())
    return nullptr;
  return &addedEnemies_[id - kEnemyAddedFirst].definition.row;
}

std::optional<u32> GameTables::FindEnemyId(const ModRowKey &row) const {
  for (size_t i = 0; i < addedEnemies_.size(); ++i)
    if (addedEnemies_[i].definition.row == row)
      return kEnemyAddedFirst + static_cast<u32>(i);
  return std::nullopt;
}

std::optional<u32> GameTables::DefinedEnemyId(const ModRowKey &row) const {
  for (size_t i = 0; i < addedEnemies_.size(); ++i)
    if (addedEnemies_[i].defined && addedEnemies_[i].definition.row == row)
      return kEnemyAddedFirst + static_cast<u32>(i);
  return std::nullopt;
}

std::optional<u32> GameTables::EnemyBase(u32 id) const {
  if (id < kEnemyAddedFirst || id - kEnemyAddedFirst >= addedEnemies_.size())
    return std::nullopt;
  return addedEnemies_[id - kEnemyAddedFirst].definition.base;
}

bool GameTables::LoadCues() {
  if (cues_.empty())
    for (const std::string &row :
         FileRows(vfs::Key::FromRelative(kCueListFile))) {
      if (row.starts_with('#'))
        continue;
      const std::vector<std::string> cells = Cells(row);
      if (cells.size() > kCueNameCell && !cells[kCueNameCell].empty())
        cues_.insert(rex::string::utf8_lower_ascii(cells[kCueNameCell]));
    }
  return !cues_.empty();
}

std::vector<std::string> GameTables::CueNames() {
  LoadCues();
  return {cues_.begin(), cues_.end()};
}

std::vector<u32> GameTables::EffectNumbers(std::string_view sub) {
  std::vector<u32> numbers;
  for (u32 n = 1; n <= kEffectNumberMax; ++n) {
    bool known = true;
    if (!MissingNeed({"", EffectFile(n, sub), false}, known))
      numbers.push_back(n);
  }
  return numbers;
}

std::vector<u32>
GameTables::ScriptEffectNumbers(std::string_view script,
                                std::optional<u32> testedSkill) {
  std::set<std::pair<std::string, bool>> kinds;
  for (const FilledEffect &line : FilledEffects(script, testedSkill))
    kinds.insert({line.sub, line.seq});
  std::vector<u32> numbers;
  for (u32 n = 1; n <= kEffectNumberMax; ++n) {
    const bool loads =
        std::all_of(kinds.begin(), kinds.end(), [&](const auto &kind) {
          bool known = true;
          return !MissingNeed(
              {"",
               EffectFile(n, kind.first,
                          kind.second ? kEffSeqExtension : kEffectExtension),
               false},
              known);
        });
    if (loads)
      numbers.push_back(n);
  }
  return numbers;
}

std::string GameTables::StockScript(u32 id) {
  const std::optional<FoundRow> motion = RowWithId(
      FileRows(ServedKey(kSkillMotionFile)), kPresentationIdCell, id);
  if (!motion || motion->cells.size() <= kMotionScriptCell ||
      !kScriptLabelSet.Named(motion->cells[kMotionScriptCell]))
    return {};
  return motion->cells[kMotionScriptCell];
}

SkillScript GameTables::PlayedScript(u32 id) {
  SkillScript played;
  for (const auto &[owner, skills] : addedSkills_)
    for (const AddedSkill &skill : skills) {
      if (skill.id != id)
        continue;
      if (skill.lines) {
        played.lines = skill.lines;
        return played;
      }
      const std::vector<std::string> motion = Cells(skill.motion);
      if (motion.size() > kMotionScriptCell)
        played.label = motion[kMotionScriptCell];
      return played;
    }
  u64 order = 0;
  for (const auto &[owner, updates] : updatedSkills_)
    for (const UpdatedSkill &update : updates) {
      if (update.id != id ||
          !update.definition.presentation.given.contains("script") ||
          (!played.label.empty() && update.order < order))
        continue;
      order = update.order;
      played.label = update.definition.presentation.script;
    }
  if (!played.label.empty())
    return played;
  const u64 revision = vfs::VFS::Get().Files().Revision();
  if (revision != stockLabelsRevision_) {
    stockLabels_.clear();
    for (const std::string &row : FileRows(ServedKey(kSkillMotionFile))) {
      const std::vector<std::string> cells = Cells(row);
      const std::optional<u32> rowId = Number(cells[kPresentationIdCell]);
      if (!rowId)
        continue;
      const bool named = cells.size() > kMotionScriptCell &&
                         kScriptLabelSet.Named(cells[kMotionScriptCell]);
      stockLabels_.emplace(*rowId,
                           named ? cells[kMotionScriptCell] : std::string());
    }
    stockLabelsRevision_ = revision;
  }
  if (const auto found = stockLabels_.find(id); found != stockLabels_.end())
    played.label = found->second;
  return played;
}

std::vector<GameTables::PresentationNeed>
GameTables::ScriptNeeds(std::string_view script, u32 effId, u32 testedSkill) {
  std::vector<PresentationNeed> needs;
  for (const FilledEffect &line : FilledEffects(script, testedSkill)) {
    std::string file = FilledFile(line, effId);
    if (std::any_of(needs.begin(), needs.end(),
                    [&file](const PresentationNeed &need) {
                      return need.name == file;
                    }))
      continue;
    needs.push_back({"eff_id", std::move(file), false,
                     std::format(" for a {} line of script '{}' for {}",
                                 line.command, script, line.chara)});
  }
  return needs;
}

std::optional<std::string>
GameTables::WriteScripts(const MemberScripts &scripts, u32 effId,
                         std::map<u32, std::vector<std::string>> &rows,
                         std::vector<PresentationNeed> &needs) {
  if (scripts.empty())
    return std::string(kScriptNoLines);
  std::map<u32, std::vector<std::string>> written;
  for (const auto &[slot, lines] : scripts) {
    if (const std::optional<std::string> refused =
            WriteScript(lines, effId, written[slot], needs)) {
      const EnumEntry *chara = kCharaSet.Holding(slot);
      if (slot == kScriptEveryMember || !chara)
        return refused;
      return std::format("for {}, {}", kCharaSet.Constant(chara->name),
                         *refused);
    }
  }
  for (const EnumEntry &chara : kCharaSet.entries) {
    const auto own = written.find(chara.value);
    rows[chara.value] =
        own != written.end() ? own->second : written.begin()->second;
  }
  return std::nullopt;
}

std::optional<std::string>
GameTables::WriteScript(const std::vector<ScriptLine> &lines, u32 effId,
                        std::vector<std::string> &rows,
                        std::vector<PresentationNeed> &needs) {
  if (lines.empty())
    return std::string(kScriptNoLines);
  const auto need = [&needs](PresentationNeed added) {
    if (std::none_of(needs.begin(), needs.end(),
                     [&added](const PresentationNeed &held) {
                       return held.name == added.name && held.cue == added.cue;
                     }))
      needs.push_back(std::move(added));
  };
  const std::string commands = kScriptCommandSet.Prefix();
  ScriptCommand last = ScriptCommand::kSetEnd;
  std::string lastName;
  for (size_t i = 0; i < lines.size(); ++i) {
    const ScriptLine &line = lines[i];
    const size_t number = i + 1;
    std::string frame;
    const std::optional<i64> start =
        line.empty() ? std::nullopt : FrameText(line[0], frame);
    if (!start)
      return std::format("script line {} starts with its frame, a whole "
                         "number or a list of two whole numbers such as "
                         "{{-1, -26}}",
                         number);
    if (*start < 0 && static_cast<u64>(-*start) > i)
      return std::format("script line {} has frame {}, which counts back past "
                         "the first line of the script",
                         number, *start);
    const EnumEntry *entry = line.size() > 1 && IsMemberOf(line[1],
                                                           kScriptCommandSet)
                                 ? kScriptCommandSet.Named(line[1].text)
                                 : nullptr;
    const ScriptCommandCells *spec = entry ? CommandCells(entry->value) : nullptr;
    if (!spec)
      return std::format("script line {} holds a member of {} after its frame",
                         number, commands);
    const std::string command = kScriptCommandSet.Constant(entry->name);
    const size_t given = line.size() - 2;
    if (given < spec->least || given > spec->cells.size())
      return spec->least == spec->cells.size()
                 ? std::format("script line {} is {}, which takes {} values "
                               "after the command, not {}",
                               number, command, spec->least, given)
                 : std::format("script line {} is {}, which takes {} to {} "
                               "values after the command, not {}",
                               number, command, spec->least,
                               spec->cells.size(), given);

    std::vector<std::string> cells{std::string(entry->name), frame};
    for (size_t c = 0; c < spec->cells.size(); ++c) {
      std::string cell;
      if (c < given)
        if (const std::optional<std::string> takes =
                CellText(spec->cells[c], line[c + 2], cell))
          return std::format("script line {} is {}, and its value {} is {}",
                             number, command, c + 3, *takes);
      cells.push_back(std::move(cell));
    }

    const std::string usedBy =
        std::format(" for script line {}, a {} line", number, command);
    const auto cue = [&](size_t at) {
      if (at < given && line[at + 2].type == ScriptValueType::kText)
        need({"script", cells[at + 2], true,
              std::format(" on script line {}", number)});
    };
    const auto value = [&](size_t at) {
      return at < given ? line[at + 2].whole : 0;
    };
    last = static_cast<ScriptCommand>(entry->value);
    switch (last) {
    case ScriptCommand::kSetEffect:
    case ScriptCommand::kSetEffSeq: {
      const bool seq = last == ScriptCommand::kSetEffSeq;
      FilledEffect filled{"", std::string(entry->name),
                          cells[kEffectLineSub + 2], seq};
      if (!seq && filled.sub.empty())
        filled.sub = kEffectDefaultSub;
      const i64 own = value(kEffectLineNumber);
      if (own == kScriptEffectFill)
        need({"eff_id", FilledFile(filled, effId), false, usedBy});
      else
        need({"script", FilledFile(filled, static_cast<u32>(own)), false,
              usedBy});
      break;
    }
    case ScriptCommand::kSetDamage:
      if (const i64 own = value(kDamageEffectNumber); own > 0)
        need({"script",
              EffectFile(static_cast<u32>(own), cells[kDamageSub + 2]), false,
              usedBy});
      cue(kDamageCue);
      break;
    case ScriptCommand::kSetSE:
      cue(kSECue);
      break;
    case ScriptCommand::kSetD2Anime: {
      const std::string &name = cells[kD2AnimeNumber + 2];
      need({"script", std::format("{}\\{}\\{}.csv", kD2AnimeDir, name, name),
            false, usedBy});
      break;
    }
    default:
      break;
    }
    rows.push_back(Joined(cells));
    lastName = command;
  }
  if (last != ScriptCommand::kSetEnd)
    return std::format("the last line of the script is {}, and a script ends "
                       "with {}",
                       lastName, kScriptCommandSet.Constant("SET_END"));
  return std::nullopt;
}

std::optional<std::string>
GameTables::MissingNeed(const PresentationNeed &need, bool &known) {
  known = true;
  if (need.cue) {
    if (!LoadCues()) {
      known = false;
      return std::nullopt;
    }
    if (cues_.contains(rex::string::utf8_lower_ascii(need.name)))
      return std::nullopt;
    return std::format("{} '{}'{} is not a cue of the sound list", need.field,
                       need.name, need.usedBy);
  }
  // The engine's own load asks the overlay mounts and then the shipped packs
  // by the full path, and the shipped packs hold the effect files inside
  // pack/effect archives that a directory listing does not show.
  const vfs::Key key = vfs::Key::FromRelative(need.name);
  const vfs::FileSystem &files = vfs::VFS::Get().Files();
  if (files.Stat(key) || files.Stat(key, vfs::Tier::Fallback))
    return std::nullopt;
  return std::format("{} needs '{}'{}, which no mount or shipped pack holds",
                     need.field, need.name, need.usedBy);
}

std::optional<std::string>
GameTables::AddSkill(std::string_view owner,
                     const SkillDefinition &definition) {
  const std::optional<SkillRefusal> refused =
      DefineSkill(owner, definition, true, {});
  if (refused)
    return refused->message;
  ++definitions_;
  return std::nullopt;
}

std::optional<SkillRefusal>
GameTables::CheckSkill(std::string_view owner,
                       const SkillDefinition &definition,
                       std::span<const u32> pendingEffects) {
  return DefineSkill(owner, definition, false, pendingEffects);
}

std::optional<SkillRefusal>
GameTables::DefineSkill(std::string_view owner,
                        const SkillDefinition &definition, bool commit,
                        std::span<const u32> pendingEffects) {
  const SkillDefinition &d = definition;
  const u32 id = d.id;
  if (id == 0 || id > kSkillIdMax)
    return Refused("id", std::format("skill id {} is outside 1 to {}", id,
                                     kSkillIdMax));
  if (id >= kBuiltinSkillFirst && id <= kBuiltinSkillLast)
    return Refused("id", std::format("skill id {} is one of the built-in rows "
                                     "{} to {}",
                                     id, kBuiltinSkillFirst,
                                     kBuiltinSkillLast));
  if (SkillIsStock(id))
    return UpdateSkill(owner, d, commit, pendingEffects);
  for (const auto &[other, skills] : addedSkills_) {
    if (other == owner)
      continue;
    for (const AddedSkill &skill : skills)
      if (skill.id == id)
        return Refused("id",
                       std::format("skill id {} is already added by the mod "
                                   "'{}'",
                                   id, other));
  }
  if (d.command == static_cast<u32>(SkillCommand::kSpell))
    return Refused("command", "spell techniques are not supported yet");

  const std::vector<std::string> table = FileRows(ServedKey(kSkillTableFile));
  if (table.empty())
    return Refused("id", "the skill table file could not be read");

  if (d.name.empty())
    return Refused("name", std::format("skill {} needs a name", id));
  if (d.name.find_first_of(kTextBreakers) != std::string::npos ||
      d.desc.find_first_of(kTextBreakers) != std::string::npos)
    return Refused(d.name.find_first_of(kTextBreakers) != std::string::npos
                       ? "name"
                       : "description",
                   std::format("the name and description of skill {} cannot "
                               "hold a tab, a double quote or a line break",
                               id));

  if (d.effects.size() > kSkillEffectMax)
    return Refused("effects",
                   std::format("a skill takes at most {} effects, not {}",
                               kSkillEffectMax, d.effects.size()));
  if (!d.effects.empty() && ServedEffects().empty())
    return Refused("effects", "the effect table file could not be read");
  std::string effects;
  if (const std::optional<u32> unknown =
          UnknownEffect(d.effects, pendingEffects, false, effects))
    return Refused("effects",
                   std::format("effect {} is neither a row of the effect "
                               "table nor one a mod defined",
                               *unknown));

  const SkillPresentation &p = d.presentation;
  const bool hasScriptOf = p.given.contains("script_of");
  const std::string_view scriptField =
      hasScriptOf ? "presentation.script_of" : "presentation.script";
  std::string script = p.lines ? std::string(kWrittenScript) : p.script;
  if (p.lines && hasScriptOf)
    return Refused(scriptField, "'script' and 'script_of' of presentation "
                                "cannot go together");
  if (!p.lines && script == kWrittenScript)
    return Refused(scriptField,
                   std::format("script '{}' holds the scripts written in Lua, "
                               "give a list of lines in its place",
                               script));
  std::map<u32, std::vector<std::string>> scriptRows;
  std::vector<PresentationNeed> needs;
  if (p.lines) {
    if (const std::optional<std::string> shadowed = WrittenScriptShadowed())
      return Refused(scriptField, *shadowed);
    if (const std::optional<std::string> refused =
            WriteScripts(*p.lines, p.effId.value_or(0), scriptRows, needs))
      return Refused(scriptField, *refused);
  }
  if (hasScriptOf) {
    if (!SkillIsStock(p.scriptOf))
      return Refused(scriptField,
                     std::format("script_of takes a stock skill, and {} is "
                                 "not one",
                                 p.scriptOf));
    script = StockScript(p.scriptOf);
    if (script.empty())
      return Refused(scriptField,
                     std::format("stock skill {} plays no script", p.scriptOf));
  }
  if (!kScriptLabelSet.Named(script))
    return Refused(scriptField,
                   std::format("script '{}' is not a member of {}", script,
                               kScriptLabelSet.Prefix()));
  if (!p.lines)
    if (const std::optional<std::string> missing = MissingSection(script))
      return Refused(scriptField, *missing);
  const bool posesOwner = script == kScriptGuard || script == kScriptPlate;
  const u32 effId = p.effId.value_or(0);
  u32 chargeId = kPresentationChargeDefault;
  if (p.chargeId)
    chargeId = *p.chargeId;
  else if (posesOwner && p.effId)
    chargeId = effId;
  if (chargeId == 0)
    return Refused("presentation.charge_id", "charge_id cannot be 0");
  if (!IsSubLetter(p.chargeSub))
    return Refused("presentation.charge_sub",
                   "charge_sub is one lower case letter");
  if (!p.reflectSub.empty() && !IsSubLetter(p.reflectSub))
    return Refused("presentation.reflect_sub",
                   "reflect_sub is one lower case letter or empty");
  if (p.cues.size() > kPresentationCueMax)
    return Refused("presentation.se",
                   std::format("se takes at most {} cues",
                               kPresentationCueMax));
  for (const std::string &cue : p.cues)
    if (!IsWord(cue))
      return Refused("presentation.se",
                     std::format("'{}' is not a cue name", cue));

  if (!p.lines)
    needs = ScriptNeeds(script, effId, hasScriptOf ? p.scriptOf : id);
  needs.push_back({"charge_id", EffectFile(chargeId, p.chargeSub), false});
  if (p.reflectId)
    needs.push_back(
        {"reflect_id", EffectFile(p.reflectId, p.reflectSub), false});
  for (const std::string &cue : p.cues)
    needs.push_back({"se", cue, true});

  bool verified = true;
  for (const PresentationNeed &need : needs) {
    bool known = true;
    if (const std::optional<std::string> missing = MissingNeed(need, known))
      return Refused("presentation." + need.field, *missing);
    verified = verified && known;
  }
  if (!commit)
    return std::nullopt;

  std::array<std::string, kSkillColumnCount> cells;
  for (const auto &[column, text] : kSkillFixedCells)
    cells[column] = text;
  cells[Cell(SkillColumn::kFileType)] = std::to_string(d.command);
  cells[Cell(SkillColumn::kSubtype)] =
      d.targetSide == static_cast<u32>(TargetSide::kAlly) ? kSubtypeOwnSide : kSubtypeOpposingSide;
  cells[Cell(SkillColumn::kUsable)] = std::to_string(d.usable);
  cells[Cell(SkillColumn::kReach)] = std::to_string(d.reach);
  cells[Cell(SkillColumn::kTargetShape)] = std::to_string(d.targetShape);
  cells[Cell(SkillColumn::kTargetSide)] = std::to_string(d.targetSide);
  cells[Cell(SkillColumn::kFlags)] = std::to_string(d.flags);
  cells[Cell(SkillColumn::kEffects)] = effects;
  cells[Cell(SkillColumn::kMP)] = std::to_string(d.mp);
  cells[Cell(SkillColumn::kChargeTime)] = std::to_string(d.chargeTime);
  cells[Cell(SkillColumn::kCharge)] = std::to_string(d.charge);
  cells[Cell(SkillColumn::kChargeArea)] = std::to_string(d.chargeArea);
  cells[Cell(SkillColumn::kAreaMode)] = std::to_string(d.areaMode);
  cells[Cell(SkillColumn::kId)] = std::to_string(id);

  AddedSkill added;
  added.id = id;
  added.name = d.name;
  added.desc = d.desc;
  added.table = Joined(std::vector<std::string>(cells.begin(), cells.end()));
  added.words = {d.name, {}, std::format("reblue skill {}", id), d.desc};
  added.motion = std::format("{},{}", id, script);
  added.needs = std::move(needs);
  added.verified = verified;
  added.scriptOf = hasScriptOf ? p.scriptOf : 0;
  added.lines = p.lines;
  added.scriptRows = std::move(scriptRows);
  if (!verified)
    REXBD_WARN("lua [{}] skill {} is held back until the sound cues can be "
               "listed",
               owner, id);
  added.effect = std::format("{},{},{},{},{},{}", id, effId, chargeId,
                             p.chargeSub, p.reflectId, p.reflectSub);
  added.sound = std::to_string(id);
  for (u32 i = 0; i < kPresentationCueMax; ++i)
    added.sound += ',' + (i < p.cues.size() ? p.cues[i] : std::string());

  std::vector<AddedSkill> &list = addedSkills_[std::string(owner)];
  const auto existing =
      std::find_if(list.begin(), list.end(),
                   [id](const AddedSkill &skill) { return skill.id == id; });
  if (existing != list.end() && *existing == added)
    return std::nullopt;
  if (existing != list.end())
    *existing = added;
  else
    list.push_back(added);
  MountAdded(owner);

  if (mem::global_load(addr::kSkillTable) && !Holds(added))
    REXBD_WARN("lua [{}] skill {} was defined after the skill table was "
               "built, it takes effect at the next load from the title",
               owner, id);
  return std::nullopt;
}

DefinedEffect GameTables::AddEffect(std::string_view owner,
                                    const EffectDefinition &definition) {
  const DefinedEffect defined = DefineEffect(owner, definition, true);
  if (!defined.refused)
    ++definitions_;
  return defined;
}

std::optional<SkillRefusal>
GameTables::CheckEffect(std::string_view owner,
                        const EffectDefinition &definition) {
  const DefinedEffect defined = DefineEffect(owner, definition, false);
  if (defined.refused)
    return Refused("id", *defined.refused);
  return std::nullopt;
}

DefinedEffect GameTables::DefineEffect(std::string_view owner,
                                       const EffectDefinition &definition,
                                       bool commit) {
  if (ServedEffects().empty())
    return {0, std::string("the effect table file could not be read")};

  const auto heldBy = [this](u32 id, std::string_view except) {
    for (const auto &[other, effects] : addedEffects_)
      if (other != except)
        for (const AddedEffect &effect : effects)
          if (effect.id == id)
            return std::optional<std::string>(other);
    return std::optional<std::string>();
  };

  if (definition.id && ServedEffects().contains(*definition.id) &&
      ServedItemEffects().contains(*definition.id))
    return {0, std::format("effect {} is a row of both the skill and the item "
                           "effect file",
                           *definition.id)};
  if (definition.id && (ServedEffects().contains(*definition.id) ||
                        ServedItemEffects().contains(*definition.id)))
    return UpdateEffect(owner, definition, commit);

  const std::string body = EffectBody(definition);
  std::vector<AddedEffect> &list = addedEffects_[std::string(owner)];
  u32 id = 0;
  if (definition.id) {
    id = *definition.id;
    if (id < kEffectIdFirst || id > kEffectIdMax)
      return {0, std::format("effect id {} is outside {} to {}", id,
                             kEffectIdFirst, kEffectIdMax)};
    if (const std::optional<std::string> other = heldBy(id, owner))
      return {0, std::format("effect id {} is already defined by the mod "
                             "'{}'",
                             id, *other)};
  } else {
    for (const AddedEffect &effect : list)
      if (effect.cells == body)
        return {effect.id, std::nullopt};
    const SessionNumbers &pool = session_[static_cast<size_t>(ModTable::kEffect)];
    const auto unused = [this, &pool](u32 candidate) {
      return !EffectNumberTaken(candidate) && !pool.rows.contains(candidate);
    };
    const u32 start = pool.next >= kEffectIdFirst && pool.next <= kEffectIdMax
                          ? pool.next
                          : kEffectIdFirst;
    id = start;
    while (id <= kEffectIdMax && !unused(id))
      ++id;
    if (id > kEffectIdMax) {
      id = kEffectIdFirst;
      while (id < start && !unused(id))
        ++id;
      if (id >= start)
        return {0, std::string("no effect id is left")};
    }
  }

  if (!commit)
    return {id, std::nullopt};

  const AddedEffect added{id, body, definition.lua};
  const auto existing =
      std::find_if(list.begin(), list.end(),
                   [id](const AddedEffect &effect) { return effect.id == id; });
  if (existing != list.end() && *existing == added)
    return {id, std::nullopt};
  if (existing != list.end())
    *existing = added;
  else
    list.push_back(added);
  MountAdded(owner);

  if (mem::global_load(addr::kEffectPool))
    REXBD_WARN("lua [{}] effect {} was defined after the effect pool was "
               "built, it takes effect at the next load from the title",
               owner, id);
  return {id, std::nullopt};
}

bool GameTables::SkillIsStock(u32 id) {
  for (const std::vector<std::string> &cells :
       RowCells(FileRows(ServedKey(kSkillTableFile)))) {
    if (cells.size() >= kSkillColumnCount &&
        Number(cells[Cell(SkillColumn::kId)]) == id)
      return true;
  }
  return false;
}

std::vector<std::string> GameTables::StockEffectCells(u32 id) {
  for (const std::string_view file : kEffectFiles)
    if (const std::optional<FoundRow> found =
            RowWithId(FileRows(ServedKey(file)), kEffectIdCell, id))
      return found->cells;
  return {};
}

std::optional<SkillRefusal>
GameTables::UpdateSkill(std::string_view owner,
                        const SkillDefinition &definition, bool commit,
                        std::span<const u32> pendingEffects) {
  const SkillDefinition &d = definition;
  const u32 id = d.id;
  const auto has = [&d](std::string_view field) {
    return d.given.contains(field);
  };
  if (d.given.empty())
    return Refused("id",
                   std::format("skill {} is a stock row, give the fields to "
                               "change",
                               id));
  if (has("name") && d.name.empty())
    return Refused("name",
                   std::format("the name of skill {} cannot be empty", id));
  if (d.name.find_first_of(kTextBreakers) != std::string::npos ||
      d.desc.find_first_of(kTextBreakers) != std::string::npos)
    return Refused(d.name.find_first_of(kTextBreakers) != std::string::npos
                       ? "name"
                       : "description",
                   std::format("the name and description of skill {} cannot "
                               "hold a tab, a double quote or a line break",
                               id));
  if (has("command") && d.command == static_cast<u32>(SkillCommand::kSpell))
    return Refused("command", "spell techniques are not supported yet");

  const std::optional<FoundRow> stock = RowWithId(
      FileRows(ServedKey(kSkillTableFile)), Cell(SkillColumn::kId), id);
  if (!stock || stock->cells.size() < kSkillColumnCount)
    return Refused("id", "the skill table file could not be read");

  if (has("subtype")) {
    const u32 fileType =
        has("command")
            ? d.command
            : Number(stock->cells[Cell(SkillColumn::kFileType)]).value_or(0);
    const EnumEntry *command = kCommandSet.Holding(fileType);
    const std::string commandText =
        command ? kCommandSet.Constant(command->name)
                : std::format("file type {}", fileType);
    const SkillSubtypeRule rule = SkillSubtypes(fileType);
    if (!rule.settable)
      return Refused("subtype",
                     std::format("skill {} has {}, and the engine replaces the "
                                 "subtype of that command",
                                 id, commandText));
    if (d.subtype > rule.high)
      return Refused("subtype",
                     std::format("skill {} has {}, which takes subtype 0 to "
                                 "{}, not {}",
                                 id, commandText, rule.high, d.subtype));
  }

  std::string effects;
  if (has("effects")) {
    const std::optional<u32> fileType =
        Number(stock->cells[Cell(SkillColumn::kFileType)]);
    if (fileType == kFileTypeAddEnemies || fileType == kFileTypeReviveFallen ||
        fileType == kFileTypeSwapOutEnemies)
      return Refused("effects",
                     std::format("skill {} takes its list from column 18 of "
                                 "the skill table, not from effects",
                                 id));
    if (d.effects.size() > kSkillEffectMax)
      return Refused("effects",
                     std::format("a skill takes at most {} effects, not {}",
                                 kSkillEffectMax, d.effects.size()));
    if (!d.effects.empty() && ServedEffects().empty())
      return Refused("effects", "the effect table file could not be read");
    if (const std::optional<u32> unknown =
            UnknownEffect(d.effects, pendingEffects, false, effects))
      return Refused("effects",
                     std::format("effect {} is neither a row of the effect "
                                 "table nor one a mod defined",
                                 *unknown));
  }

  if (has("presentation")) {
    const SkillPresentation &p = d.presentation;
    const auto given = [&p](std::string_view key) {
      return p.given.contains(key);
    };
    if (p.given.empty())
      return Refused("presentation",
                     "presentation of an update gives at least one key");
    if (given("script_of"))
      return Refused("presentation.script_of",
                     std::format("script_of goes with a new skill, and {} is "
                                 "a stock skill",
                                 id));
    if (p.lines)
      return Refused("presentation.script",
                     std::format("a script written in Lua goes with a new "
                                 "skill, and {} is a stock skill",
                                 id));
    const auto stockRow = [id](std::string_view file) {
      const std::optional<FoundRow> found =
          RowWithId(FileRows(ServedKey(file)), kPresentationIdCell, id);
      return found ? found->cells : std::vector<std::string>();
    };
    const std::vector<std::string> motion = stockRow(kSkillMotionFile);
    const std::vector<std::string> effect = stockRow(kSkillEffectFile);
    const auto stockCell = [](const std::vector<std::string> &row, u32 cell) {
      return cell < row.size() ? row[cell] : std::string();
    };

    const std::string script =
        given("script") ? p.script : stockCell(motion, kMotionScriptCell);
    if (given("script")) {
      if (!kScriptLabelSet.Named(script))
        return Refused("presentation.script",
                       std::format("script '{}' is not a member of {}", script,
                                   kScriptLabelSet.Prefix()));
      if (script == kWrittenScript)
        return Refused("presentation.script",
                       std::format("script '{}' holds the scripts written in "
                                   "Lua, which go with a new skill",
                                   script));
      if (const std::optional<std::string> missing = MissingSection(script))
        return Refused("presentation.script", *missing);
    }

    std::vector<PresentationNeed> needs;
    if ((given("eff_id") || given("script")) && kScriptLabelSet.Named(script))
      needs = ScriptNeeds(
          script,
          given("eff_id") ? p.effId.value_or(0)
                          : Number(stockCell(effect, kEffectsEffCell))
                                .value_or(kPresentationEffectFallback),
          id);
    if (given("charge_id") || given("charge_sub")) {
      const u32 chargeId =
          given("charge_id")
              ? p.chargeId.value_or(0)
              : Number(stockCell(effect, kEffectsChargeIdCell))
                    .value_or(kPresentationChargeDefault);
      const std::string sub = given("charge_sub")
                                  ? p.chargeSub
                                  : stockCell(effect, kEffectsChargeSubCell);
      if (chargeId == 0)
        return Refused("presentation.charge_id", "charge_id cannot be 0");
      if (!IsSubLetter(sub))
        return Refused("presentation.charge_sub",
                       "charge_sub is one lower case letter");
      needs.push_back({"charge_id", EffectFile(chargeId, sub), false});
    }
    if (given("reflect_id") || given("reflect_sub")) {
      const u32 reflectId =
          given("reflect_id")
              ? p.reflectId
              : Number(stockCell(effect, kEffectsReflectIdCell)).value_or(0);
      const std::string sub = given("reflect_sub")
                                  ? p.reflectSub
                                  : stockCell(effect, kEffectsReflectSubCell);
      if (!sub.empty() && !IsSubLetter(sub))
        return Refused("presentation.reflect_sub",
                       "reflect_sub is one lower case letter or empty");
      if (reflectId)
        needs.push_back({"reflect_id", EffectFile(reflectId, sub), false});
    }
    if (given("se")) {
      if (p.cues.size() > kPresentationCueMax)
        return Refused("presentation.se",
                       std::format("se takes at most {} cues",
                                   kPresentationCueMax));
      for (const std::string &cue : p.cues) {
        if (!IsWord(cue))
          return Refused("presentation.se",
                         std::format("'{}' is not a cue name", cue));
        needs.push_back({"se", cue, true});
      }
    }
    for (const PresentationNeed &need : needs) {
      bool known = true;
      if (const std::optional<std::string> missing = MissingNeed(need, known))
        return Refused("presentation." + need.field, *missing);
      if (!known)
        return Refused("presentation.se",
                       "its sound cues could not be listed to check them");
    }
  }
  if (!commit)
    return std::nullopt;

  UpdatedSkill updated;
  updated.id = id;
  for (const std::string &field : d.given)
    if (field != "presentation")
      updated.fields.push_back(field);
  for (const std::string &key : d.presentation.given)
    updated.fields.push_back("presentation." + key);
  updated.definition = d;
  updated.effects = effects;
  updated.signature = Signature(d, effects);

  if (const UpdatedSkill *stored =
          StoreUpdate(updatedSkills_, owner, std::move(updated)))
    LogUpdate(updatedSkills_, owner, *stored, "skill",
              TableBuilt() ? "the skill table" : "");
  return std::nullopt;
}

DefinedEffect
GameTables::UpdateEffect(std::string_view owner,
                         const EffectDefinition &definition, bool commit) {
  const u32 id = *definition.id;
  if (definition.givenCells.empty())
    return {0, std::format("effect {} is a stock row, give the fields to "
                           "change",
                           id)};
  if (!commit)
    return {id, std::nullopt};

  UpdatedEffect updated;
  updated.id = id;
  updated.cells = definition.cells;
  updated.givenCells = definition.givenCells;
  std::sort(updated.givenCells.begin(), updated.givenCells.end());
  updated.givenCells.erase(
      std::unique(updated.givenCells.begin(), updated.givenCells.end()),
      updated.givenCells.end());
  for (const u32 cell : updated.givenCells)
    updated.fields.emplace_back(ToString(static_cast<EffectCell>(cell)));

  if (const UpdatedEffect *stored =
          StoreUpdate(updatedEffects_, owner, std::move(updated)))
    LogUpdate(updatedEffects_, owner, *stored, "effect",
              mem::global_load(addr::kEffectPool) ? "the effect pool" : "");
  return {id, std::nullopt};
}

void GameTables::MountUpdates() {
  vfs::FileSystem &files = vfs::VFS::Get().Files();
  const std::string name(kUpdatePatch);
  vfs::DbEdits edits;

  for (const auto &[rowId, updates] : ByRow(updatedSkills_)) {
    const u32 id = rowId;
    SkillDefinition m;
    std::string effects;
    for (const UpdatedSkill *update : updates) {
      const SkillDefinition &from = update->definition;
      const auto &fields = from.given;
      CopyGiven(fields, "name", m.name, from.name);
      CopyGiven(fields, "description", m.desc, from.desc);
      CopyGiven(fields, "command", m.command, from.command);
      CopyGiven(fields, "subtype", m.subtype, from.subtype);
      CopyGiven(fields, "usable", m.usable, from.usable);
      CopyGiven(fields, "target_side", m.targetSide, from.targetSide);
      CopyGiven(fields, "target_shape", m.targetShape, from.targetShape);
      CopyGiven(fields, "reach", m.reach, from.reach);
      CopyGiven(fields, "flags", m.flags, from.flags);
      CopyGiven(fields, "mp", m.mp, from.mp);
      CopyGiven(fields, "charge_time", m.chargeTime, from.chargeTime);
      CopyGiven(fields, "charge", m.charge, from.charge);
      CopyGiven(fields, "charge_area", m.chargeArea, from.chargeArea);
      CopyGiven(fields, "area_mode", m.areaMode, from.areaMode);
      CopyGiven(fields, "effects", effects, update->effects);
      m.given.insert(from.given.begin(), from.given.end());

      const SkillPresentation &fromPresentation = from.presentation;
      const auto &keys = fromPresentation.given;
      SkillPresentation &into = m.presentation;
      CopyGiven(keys, "script", into.script, fromPresentation.script);
      CopyGiven(keys, "eff_id", into.effId, fromPresentation.effId);
      CopyGiven(keys, "charge_id", into.chargeId, fromPresentation.chargeId);
      CopyGiven(keys, "charge_sub", into.chargeSub, fromPresentation.chargeSub);
      CopyGiven(keys, "reflect_id", into.reflectId, fromPresentation.reflectId);
      CopyGiven(keys, "reflect_sub", into.reflectSub, fromPresentation.reflectSub);
      CopyGiven(keys, "se", into.cues, fromPresentation.cues);
      into.given.insert(keys.begin(), keys.end());
    }
    const auto has = [&m](std::string_view field) {
      return m.given.contains(field);
    };
    const auto given = [&m](std::string_view key) {
      return m.presentation.given.contains(key);
    };
    const SkillPresentation &p = m.presentation;

    const std::vector<vfs::Key> tables = KeyVariants(kSkillTableFile);
    for (size_t variant = 0; variant < tables.size(); ++variant) {
      const vfs::Key &tableKey = tables[variant];
      const std::vector<std::string> rows = FileRows(tableKey);
      const std::optional<FoundRow> stock =
          RowWithId(rows, Cell(SkillColumn::kId), id);
      if (!stock)
        continue;
      const char separator = Separator(rows);

      std::vector<std::string> cells = stock->cells;
      cells.resize(std::max<size_t>(cells.size(), kSkillColumnCount));
      const auto set = [&cells](SkillColumn column, u32 value) {
        cells[Cell(column)] = std::to_string(value);
      };
      if (has("command"))
        set(SkillColumn::kFileType, m.command);
      if (has("subtype"))
        set(SkillColumn::kSubtype,
            m.subtype +
                SkillSubtypes(Number(cells[Cell(SkillColumn::kFileType)])
                                  .value_or(0))
                    .offset);
      if (has("usable"))
        set(SkillColumn::kUsable, m.usable);
      if (has("reach"))
        set(SkillColumn::kReach, m.reach);
      if (has("target_shape"))
        set(SkillColumn::kTargetShape, m.targetShape);
      if (has("target_side"))
        set(SkillColumn::kTargetSide, m.targetSide);
      if (has("flags"))
        set(SkillColumn::kFlags, m.flags);
      if (has("mp"))
        set(SkillColumn::kMP, m.mp);
      if (has("charge_time"))
        set(SkillColumn::kChargeTime, m.chargeTime);
      if (has("charge"))
        set(SkillColumn::kCharge, m.charge);
      if (has("charge_area"))
        set(SkillColumn::kChargeArea, m.chargeArea);
      if (has("area_mode"))
        set(SkillColumn::kAreaMode, m.areaMode);
      if (has("effects"))
        cells[Cell(SkillColumn::kEffects)] = effects;
      edits[tableKey].push_back({Cell(SkillColumn::kId), std::to_string(id),
                                 std::nullopt, Joined(cells, separator), false,
                                 separator});

      std::vector<std::pair<u32, std::string>> words;
      if (has("name"))
        words.emplace_back(kWordNameCell, m.name);
      if (has("description"))
        words.emplace_back(kWordDescCell, m.desc);
      if (!words.empty())
        WordEdits(edits, kSkillWordStem, variant, stock->index, words);
    }

    const auto presentationEdit = [&](std::string_view file, auto build) {
      const std::vector<vfs::Key> keys = KeyVariants(file);
      for (size_t i = 0; i < keys.size(); ++i) {
        const std::vector<std::string> rows = FileRows(keys[i]);
        if (rows.empty())
          continue;
        const std::optional<FoundRow> found =
            RowWithId(rows, kPresentationIdCell, id);
        std::vector<std::string> cells =
            found ? found->cells : std::vector<std::string>{std::to_string(id)};
        build(cells);
        edits[keys[i]].push_back({kPresentationIdCell, std::to_string(id),
                                  std::nullopt, Joined(cells)});
      }
    };
    if (given("script"))
      presentationEdit(kSkillMotionFile, [&](std::vector<std::string> &cells) {
        cells.resize(std::max<size_t>(cells.size(), kMotionScriptCell + 1));
        cells[kMotionScriptCell] = p.script;
      });
    if (given("eff_id") || given("charge_id") || given("charge_sub") ||
        given("reflect_id") || given("reflect_sub"))
      presentationEdit(kSkillEffectFile, [&](std::vector<std::string> &cells) {
        if (cells.size() < kPresentationEffectCells) {
          cells.resize(kPresentationEffectCells);
          cells[kEffectsEffCell] = "0";
          cells[kEffectsChargeIdCell] =
              std::to_string(kPresentationChargeDefault);
          cells[kEffectsChargeSubCell] = "a";
          cells[kEffectsReflectIdCell] = "0";
        }
        if (given("eff_id"))
          cells[kEffectsEffCell] = std::to_string(p.effId.value_or(0));
        if (given("charge_id"))
          cells[kEffectsChargeIdCell] = std::to_string(p.chargeId.value_or(0));
        if (given("charge_sub"))
          cells[kEffectsChargeSubCell] = p.chargeSub;
        if (given("reflect_id"))
          cells[kEffectsReflectIdCell] = std::to_string(p.reflectId);
        if (given("reflect_sub"))
          cells[kEffectsReflectSubCell] = p.reflectSub;
      });
    if (given("se"))
      presentationEdit(kSkillSoundFile, [&](std::vector<std::string> &cells) {
        cells.resize(kSoundCueFirstCell + kPresentationCueMax);
        for (u32 i = 0; i < kPresentationCueMax; ++i)
          cells[kSoundCueFirstCell + i] =
              i < p.cues.size() ? p.cues[i] : std::string();
      });
  }

  for (const auto &[rowId, updates] : ByRow(updatedEffects_)) {
    const u32 id = rowId;
    for (const std::string_view file : kEffectFiles)
      for (const vfs::Key &key : KeyVariants(file)) {
        const std::vector<std::string> rows = FileRows(key);
        const std::optional<FoundRow> stock =
            RowWithId(rows, kEffectIdCell, id);
        if (!stock)
          continue;
        const char separator = Separator(rows);
        std::vector<std::string> cells = stock->cells;
        cells.resize(std::max<size_t>(cells.size(), kEffectCellCount));
        for (const UpdatedEffect *update : updates)
          for (const u32 cell : update->givenCells)
            cells[cell] = cell == static_cast<u32>(EffectCell::kSkill) &&
                                  update->cells[cell] == 0
                              ? std::string()
                              : std::to_string(update->cells[cell]);
        edits[key].push_back({kEffectIdCell, std::to_string(id), std::nullopt,
                              Joined(cells, separator), false, separator});
      }
  }

  for (const auto &[id, updates] : ByRow(updatedItems_)) {
    ItemDefinition m;
    std::string effects;
    for (const UpdatedItem *update : updates) {
      const ItemDefinition &from = update->definition;
      const auto &fields = from.given;
      CopyGiven(fields, "name", m.name, from.name);
      CopyGiven(fields, "record", m.record, from.record);
      CopyGiven(fields, "description", m.desc, from.desc);
      CopyGiven(fields, "usable", m.usable, from.usable);
      CopyGiven(fields, "reach", m.reach, from.reach);
      CopyGiven(fields, "target_shape", m.targetShape, from.targetShape);
      CopyGiven(fields, "target_side", m.targetSide, from.targetSide);
      CopyGiven(fields, "flags", m.flags, from.flags);
      CopyGiven(fields, "price", m.price, from.price);
      CopyGiven(fields, "icon", m.icon, from.icon);
      CopyGiven(fields, "category", m.category, from.category);
      CopyGiven(fields, "effects", effects, update->effects);
      m.given.insert(fields.begin(), fields.end());
    }
    const auto has = [&m](std::string_view field) {
      return m.given.contains(field);
    };
    const size_t index = id - 1;

    const std::vector<vfs::Key> tables = KeyVariants(kItemTableFile);
    for (size_t variant = 0; variant < tables.size(); ++variant) {
      const vfs::Key &tableKey = tables[variant];
      const std::vector<std::string> rows = FileRows(tableKey);
      if (index >= rows.size())
        continue;
      const char separator = Separator(rows);
      std::vector<std::string> cells = Cells(rows[index], separator);
      cells.resize(std::max<size_t>(cells.size(), kItemColumnCount));
      const auto set = [&cells](ItemColumn column, u32 value) {
        cells[static_cast<u32>(column)] = std::to_string(value);
      };
      if (has("usable"))
        set(ItemColumn::kUsable, m.usable);
      if (has("reach"))
        set(ItemColumn::kReach, m.reach);
      if (has("target_shape"))
        set(ItemColumn::kTargetShape, m.targetShape);
      if (has("target_side"))
        set(ItemColumn::kTargetSide, m.targetSide);
      if (has("flags"))
        set(ItemColumn::kFlags, m.flags);
      if (has("price"))
        set(ItemColumn::kPrice, m.price);
      if (has("icon"))
        set(ItemColumn::kIcon, m.icon);
      if (has("effects"))
        cells[static_cast<u32>(ItemColumn::kEffects)] = effects;
      edits[tableKey].push_back({0, {}, index, Joined(cells, separator)});

      std::vector<std::pair<u32, std::string>> words;
      if (has("name"))
        words.emplace_back(kWordNameCell, m.name);
      if (has("record"))
        words.emplace_back(kWordRecordCell, m.record);
      if (has("description"))
        words.emplace_back(kWordDescCell, m.desc);
      if (!words.empty())
        WordEdits(edits, kItemWordStem, variant, index, words);
    }

    if (!has("category"))
      continue;
    const EnumEntry *category = kItemCategorySet.Holding(m.category);
    if (!category)
      continue;
    for (const vfs::Key &key : KeyVariants(kItemConvFile)) {
      const std::optional<FoundRow> entry =
          RowWithId(FileRows(key), kItemConvIdCell, id);
      if (!entry)
        continue;
      std::vector<std::string> cells = entry->cells;
      cells.resize(std::max<size_t>(cells.size(), kItemConvCategoryCell + 1));
      cells[kItemConvCategoryCell] =
          rex::string::utf8_upper_ascii(category->name);
      edits[key].push_back(
          {kItemConvIdCell, std::to_string(id), std::nullopt, Joined(cells)});
    }
  }

  std::set<std::string> named;
  for (const auto &[id, updates] : ByRow(updatedEnemies_)) {
    const bool boss = id >= kEnemyBossIdBase;
    const u32 number = boss ? id - kEnemyBossIdBase : id;
    EnemyDefinition m;
    for (const UpdatedEnemy *update : updates) {
      const EnemyDefinition &from = update->definition;
      CopyGiven(from.given, "name", m.name, from.name);
      CopyGiven(from.given, "drops", m.drops, from.drops);
      CopyGiven(from.given, "steals", m.steals, from.steals);
      for (const auto &[column, value] : from.cells)
        m.cells[column] = value;
      m.given.insert(from.given.begin(), from.given.end());
    }
    for (const vfs::Key &key :
         KeyVariants(boss ? kEnemyBossFile : kEnemyZakoFile)) {
      const std::vector<std::string> rows = FileRows(key);
      const std::optional<FoundRow> stock =
          RowWithId(rows, static_cast<u32>(EnemyColumn::kNumber), number);
      if (!stock)
        continue;
      const char separator = Separator(rows);
      std::vector<std::string> cells = stock->cells;
      EnemyCells(cells, m);
      edits[key].push_back({static_cast<u32>(EnemyColumn::kNumber),
                            stock->cells[static_cast<u32>(EnemyColumn::kNumber)],
                            std::nullopt, Joined(cells, separator), false,
                            separator});
    }
    if (m.given.contains("name")) {
      const std::string chrId = boss ? std::format("bs{:02}", number)
                                     : ZakoId(number);
      WriteLiveName(chrId, m.name);
      named.insert(chrId);
    }
  }
  for (auto it = stockNames_.begin(); it != stockNames_.end();) {
    if (named.contains(it->first)) {
      ++it;
      continue;
    }
    WriteLiveName(it->first, std::nullopt);
    it = stockNames_.erase(it);
  }

  if (edits.empty()) {
    files.Remove(name);
    return;
  }
  files.AddPatch(name, vfs::kPriorityMod, {}, std::move(edits));
}

void GameTables::WriteLiveName(const std::string &chrId,
                               const std::optional<std::string> &name) {
  const u32 va = FindLiveRow<NamelistChrRow_t>(
      mem::global_load(addr::kNamelistChrRows),
      mem::global_load(addr::kNamelistChrRowsEnd),
      [&chrId](const NamelistChrRow_t &row) {
        return SameText(row.id, chrId);
      });
  NamelistChrRow_t *row = va ? mem::try_at<NamelistChrRow_t>(va) : nullptr;
  if (!row)
    return;
  if (!name) {
    const auto stock = stockNames_.find(chrId);
    if (stock != stockNames_.end())
      for (size_t c = 0; c < kChrNameChars; ++c)
        row->name[c] = stock->second[c];
    return;
  }
  if (!stockNames_.contains(chrId)) {
    std::vector<u16> &stock = stockNames_[chrId];
    for (const be_u16 &unit : row->name)
      stock.push_back(static_cast<u16>(unit));
  }
  const std::u16string wide = rex::string::ToUTF16(*name);
  for (size_t c = 0; c < kChrNameChars; ++c)
    row->name[c] = c < wide.size() && c + 1 < kChrNameChars
                       ? static_cast<u16>(wide[c])
                       : u16{0};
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

bool GameTables::EffectNumberTaken(u32 id) {
  if (ServedEffects().contains(id))
    return true;
  for (const auto &[owner, effects] : addedEffects_)
    for (const AddedEffect &effect : effects)
      if (effect.id == id)
        return true;
  return false;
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

std::vector<u32> GameTables::AddedSkillIds() const {
  std::set<u32> ids;
  for (const auto &[owner, skills] : addedSkills_)
    for (const AddedSkill &skill : skills)
      ids.insert(skill.id);
  return {ids.begin(), ids.end()};
}

std::vector<u32> GameTables::UpdatedSkillIds() const {
  std::set<u32> ids;
  for (const auto &[owner, skills] : updatedSkills_)
    for (const UpdatedSkill &skill : skills)
      ids.insert(skill.definition.id);
  return {ids.begin(), ids.end()};
}

std::vector<u32> GameTables::UpdatedEffectIds() const {
  std::set<u32> ids;
  for (const auto &[owner, effects] : updatedEffects_)
    for (const UpdatedEffect &effect : effects)
      ids.insert(effect.id);
  return {ids.begin(), ids.end()};
}

std::vector<u32> GameTables::UpdatedItemIds() const {
  std::set<u32> ids;
  for (const auto &[owner, items] : updatedItems_)
    for (const UpdatedItem &item : items)
      ids.insert(item.id);
  return {ids.begin(), ids.end()};
}

std::optional<SkillCopy> GameTables::CopySkill(u32 id) {
  std::vector<std::string> cells;
  std::vector<std::string> motion;
  std::vector<std::string> effect;
  std::vector<std::string> sound;
  SkillCopy copy;
  std::string name;
  std::string desc;
  std::optional<MemberScripts> lines;

  const std::optional<FoundRow> stock = RowWithId(
      FileRows(ServedKey(kSkillTableFile)), Cell(SkillColumn::kId), id);
  if (stock && stock->cells.size() >= kSkillColumnCount) {
    copy.stock = true;
    cells = stock->cells;
    const auto presentation = [id](std::string_view file) {
      const std::optional<FoundRow> found =
          RowWithId(FileRows(ServedKey(file)), kPresentationIdCell, id);
      return found ? found->cells : std::vector<std::string>();
    };
    motion = presentation(kSkillMotionFile);
    effect = presentation(kSkillEffectFile);
    sound = presentation(kSkillSoundFile);
  } else {
    for (const auto &[owner, skills] : addedSkills_)
      for (const AddedSkill &skill : skills) {
        if (skill.id != id)
          continue;
        cells = Cells(skill.table);
        motion = Cells(skill.motion);
        effect = Cells(skill.effect);
        sound = Cells(skill.sound);
        name = skill.name;
        desc = skill.desc;
        lines = skill.lines;
      }
  }
  if (cells.size() < kSkillColumnCount)
    return std::nullopt;

  if (const MirrorRecord row = SkillTable().Get(id)) {
    const MirrorType &type = SkillTable().Type();
    if (const MirrorField *field = type.Field("name"))
      name = row.Text(*field).value_or(name);
    if (const MirrorField *field = type.Field("description"))
      desc = row.Text(*field).value_or(desc);
  }

  SkillDefinition &d = copy.definition;
  d.id = id;
  d.name = name;
  d.desc = desc;
  const auto number = [&cells](SkillColumn column) {
    return Number(cells[Cell(column)]).value_or(0);
  };
  d.command = number(SkillColumn::kFileType);
  d.usable = number(SkillColumn::kUsable);
  d.reach = number(SkillColumn::kReach);
  d.targetShape = number(SkillColumn::kTargetShape);
  d.targetSide = number(SkillColumn::kTargetSide);
  d.flags = number(SkillColumn::kFlags);
  d.mp = number(SkillColumn::kMP);
  d.chargeTime = number(SkillColumn::kChargeTime);
  d.charge = number(SkillColumn::kCharge);
  d.chargeArea = number(SkillColumn::kChargeArea);
  d.areaMode = number(SkillColumn::kAreaMode);
  for (const std::string_view field :
       {"name", "description", "command", "usable", "target_side",
        "target_shape", "reach", "mp", "charge_time", "charge", "charge_area",
        "area_mode", "flags", "effects", "presentation"})
    d.given.insert(std::string(field));

  if (d.command == kFileTypeAddEnemies || d.command == kFileTypeReviveFallen ||
      d.command == kFileTypeSwapOutEnemies) {
    copy.notes.push_back("its effect list is in column 18 of the skill table "
                         "and was not copied");
  } else {
    const std::string &list = cells[Cell(SkillColumn::kEffects)];
    for (size_t at = 0; at < list.size();) {
      const size_t colon = list.find(':', at);
      const std::string_view part = std::string_view(list).substr(
          at, colon == std::string::npos ? std::string::npos : colon - at);
      if (const std::optional<u32> effectId = Number(part))
        d.effects.push_back(*effectId);
      if (colon == std::string::npos)
        break;
      at = colon + 1;
    }
  }

  SkillPresentation &p = d.presentation;
  if (lines) {
    p.lines = std::move(lines);
    p.given.insert("script");
  } else if (motion.empty()) {
    copy.notes.push_back("its presentation rows could not be read, pick a "
                         "script");
  } else if (motion.size() > kMotionScriptCell &&
             kScriptLabelSet.Named(motion[kMotionScriptCell])) {
    p.script = motion[kMotionScriptCell];
    p.given.insert("script");
  } else {
    copy.notes.push_back("the stock skill plays no script, pick one");
  }
  if (effect.size() >= kPresentationEffectCells) {
    p.effId = Number(effect[kEffectsEffCell]).value_or(0);
    p.chargeId = Number(effect[kEffectsChargeIdCell])
                     .value_or(kPresentationChargeDefault);
    p.chargeSub = effect[kEffectsChargeSubCell];
    p.reflectId = Number(effect[kEffectsReflectIdCell]).value_or(0);
    p.reflectSub = effect[kEffectsReflectSubCell];
    for (const char *key :
         {"eff_id", "charge_id", "charge_sub", "reflect_id", "reflect_sub"})
      p.given.insert(key);
  }
  for (size_t i = kSoundCueFirstCell; i < sound.size(); ++i)
    if (!sound[i].empty())
      p.cues.push_back(sound[i]);
  if (!p.cues.empty())
    p.given.insert("se");
  return copy;
}

std::vector<u32> GameTables::AddedEffectIds() const {
  std::set<u32> ids;
  for (const auto &[owner, effects] : addedEffects_)
    for (const AddedEffect &effect : effects)
      ids.insert(effect.id);
  return {ids.begin(), ids.end()};
}

bool GameTables::TableBuilt() const {
  return mem::global_load(addr::kSkillTable) != 0;
}

bool GameTables::SkillDefined(u32 id) {
  if (id >= kBuiltinSkillFirst && id <= kBuiltinSkillLast)
    return true;
  for (const auto &[owner, skills] : addedSkills_)
    for (const AddedSkill &skill : skills)
      if (skill.id == id)
        return true;
  for (const std::vector<std::string> &cells :
       RowCells(FileRows(ServedKey(kSkillTableFile)))) {
    if (cells.size() >= kSkillColumnCount &&
        Number(cells[Cell(SkillColumn::kId)]) == id)
      return true;
  }
  return false;
}

void GameTables::ResolvePending() {
  for (auto &[owner, skills] : addedSkills_) {
    bool changed = false;
    for (auto it = skills.begin(); it != skills.end();) {
      if (it->verified) {
        ++it;
        continue;
      }
      bool known = true;
      std::optional<std::string> missing;
      for (const PresentationNeed &need : it->needs) {
        bool needKnown = true;
        if (const std::optional<std::string> reason =
                MissingNeed(need, needKnown))
          missing = reason;
        known = known && needKnown;
        if (missing)
          break;
      }
      if (!missing && !known && !TableBuilt()) {
        ++it;
        continue;
      }
      if (missing || !known) {
        REXBD_ERROR("lua [{}] skill {} refused: {}", owner, it->id,
                    missing ? *missing
                            : std::string("its sound cues could not be "
                                          "listed to check them"));
        Player::RemoveAbilitiesGranting(owner, it->id);
        it = skills.erase(it);
      } else {
        it->verified = true;
        REXBD_DEBUG("lua [{}] skill {} checked and mounted{}", owner, it->id,
                    TableBuilt() ? ", it takes effect at the next load from "
                                   "the title"
                                 : "");
        ++it;
      }
      changed = true;
    }
    if (changed)
      MountAdded(owner);
  }
}

bool GameTables::Holds(const AddedSkill &skill) const {
  const auto *row = mem::try_at<const SKILL__TABLE>(SkillRecord(skill.id));
  if (!row)
    return false;
  const std::vector<std::string> cells = Cells(skill.table);
  const PHENOME__TABLE &phenome = row->phenome;
  return cells[Cell(SkillColumn::kMP)] ==
             std::to_string(static_cast<i32>(row->mp)) &&
         MirrorCollection::WideText(phenome.name, kTextCap)
                 .value_or(std::string()) == skill.name &&
         MirrorCollection::WideText(phenome.desc, kTextCap)
                 .value_or(std::string()) == skill.desc;
}

u32 GameTables::ScriptOf(u32 id) const {
  if (id < kModSkillFirst || id > kModSkillLast)
    return 0;
  return scriptOf_[id - kModSkillFirst].load(std::memory_order_relaxed);
}

void GameTables::RebuildScriptOf() {
  std::vector<u32> stock(scriptOf_.size());
  for (const auto &[owner, skills] : addedSkills_)
    for (const AddedSkill &skill : skills)
      if (skill.verified && skill.id >= kModSkillFirst &&
          skill.id <= kModSkillLast)
        stock[skill.id - kModSkillFirst] = skill.scriptOf;
  for (size_t i = 0; i < stock.size(); ++i)
    if (scriptOf_[i].load(std::memory_order_relaxed) != stock[i])
      scriptOf_[i].store(stock[i], std::memory_order_relaxed);
}

void GameTables::MountScripts() {
  std::map<u32, const AddedSkill *> written;
  for (const auto &[owner, skills] : addedSkills_)
    for (const AddedSkill &skill : skills)
      if (skill.verified && !skill.scriptRows.empty())
        written[skill.id] = &skill;

  // BuildSlotScripts 0x821E4388 reads motscr_pcNN.csv, then motscr_pc00.csv.
  vfs::DbBlocks blocks;
  std::string sections;
  const auto mount = [&](u32 member, std::optional<u32> slot) {
    std::string section = SectionHeader(member, kWrittenScript);
    section += kLineBreak;
    std::string_view test = kIfCommand;
    for (const auto &[id, skill] : written) {
      section += std::format("{},0,0,{},{}{}", test, kSkillCondition, id,
                             kLineBreak);
      test = kElseIfCommand;
      const auto rows = slot ? skill->scriptRows.find(*slot)
                             : skill->scriptRows.begin();
      if (rows == skill->scriptRows.end())
        continue;
      for (const std::string &row : rows->second)
        section += row + std::string(kLineBreak);
    }
    section += std::format("{}{}{}{}", kEndIfCommand, kLineBreak, kSectionEnd,
                           kLineBreak);
    sections += section;
    blocks[vfs::Key::FromRelative(std::format("{}\\{}", kMotionScriptDir,
                                              MotionScriptFile(member)))]
        .push_back(std::move(section));
  };
  if (!written.empty()) {
    mount(kSharedScriptMember, std::nullopt);
    for (const EnumEntry &chara : kCharaSet.entries)
      mount(chara.value / kSlotIdStep, chara.value);
  }
  if (sections == scriptSection_)
    return;
  scriptSection_ = std::move(sections);

  vfs::FileSystem &files = vfs::VFS::Get().Files();
  if (blocks.empty()) {
    files.Remove(kWrittenScriptPatch);
    return;
  }
  files.AddPatch(std::string(kWrittenScriptPatch), vfs::kPriorityMod, {}, {},
                 std::move(blocks));
  REXBD_DEBUG("game_tables {} skill scripts written in Lua mounted as "
              "<pcNN_{}.csv> in motscr_pc00 to motscr_pc05",
              written.size(), kWrittenScript);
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
      separator = separators.emplace(key, Separator(FileRows(key))).first;
    return separator->second;
  };
  const auto rowFor = [&separatorOf](const vfs::Key &key,
                                     std::string_view row) {
    return Joined(Cells(row), separatorOf(key));
  };
  if (hasSkills)
    for (const AddedSkill &skill : skills->second) {
      if (!skill.verified)
        continue;
      rows[table].push_back(rowFor(table, skill.table));
      for (const std::string_view language : kWordLanguages) {
        const vfs::Key words = vfs::Key::FromRelative(
            std::format("database\\skwd_new_{}.u16", language));
        rows[words].push_back(WordRow(skill.words, separatorOf(words)));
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
const MirrorCollection &GameTables::IdChrTable() { return kIdChrTable; }
const MirrorCollection &GameTables::IdChrModel() { return kIdChrModel; }
const MirrorCollection &GameTables::NamelistChr() { return kNamelistChr; }
const MirrorCollection &GameTables::BGMTable() { return kBGMTable; }

std::span<const LuaField> GameTables::SkillFields() {
  static constexpr std::array<LuaField, 18> fields{{
      {.name = "key", .type = FieldType::kText, .required = true,
       .requiredText = kNewRow,
       .text = "The name of the row inside the mod. 1 to 48 lowercase "
               "letters, digits and underscores. Required for a new row."},
      {.name = "id", .type = FieldType::kWhole, .low = 1, .high = kSkillIdMax,
       .text = "The id of a stock skill to change. 1 or more. A new skill "
               "gives key instead."},
      {.name = "name", .type = FieldType::kText, .required = true,
       .requiredText = kNewRow,
       .text = "The skill name in every language. No tab, double quote or "
               "line break. Required for a new row."},
      {.name = "description", .type = FieldType::kText,
       .text = "The help line in every language. No tab, double quote or "
               "line break."},
      {.name = "command", .type = FieldType::kMember, .set = &kCommandSet,
       .numbers = kCommandNumbers, .fallback = "skill",
       .text = "The command the skill belongs to. Any member except "
               "COMMAND_SPELL."},
      {.name = "subtype", .type = FieldType::kWhole, .low = 0,
       .high = kSkillIdMax,
       .text = "The skill subtype. 0 or more. Only an update of a stock "
               "skill takes it."},
      {.name = "usable", .type = FieldType::kMembers, .set = &kUsableSet,
       .atLeastOne = true, .fallback = "battle",
       .text = "Where the skill can be used."},
      {.name = "target_side", .type = FieldType::kMember,
       .set = &kTargetSideSet, .numbers = kTargetSideNumbers,
       .fallback = "all",
       .text = "The side the skill targets."},
      {.name = "target_shape", .type = FieldType::kMember,
       .set = &kTargetShapeSet, .numbers = kTargetShapeNumbers,
       .fallback = "single",
       .text = "The shape of the target area."},
      {.name = "reach", .type = FieldType::kMember, .set = &kReachSet,
       .fallback = "short_range",
       .text = "How far the skill reaches."},
      {.name = "mp", .type = FieldType::kWhole, .low = 0, .high = kSkillMPAll,
       .fallback = "0",
       .text = "The MP cost. 0 to 999. 999 costs all MP."},
      {.name = "charge_time", .type = FieldType::kWhole, .low = 0,
       .high = kSkillIdMax, .fallback = "75",
       .text = "The wait before the skill acts, where 60 is one turn. 0 or "
               "more."},
      {.name = "charge", .type = FieldType::kWhole, .low = 0,
       .high = kSkillIdMax, .fallback = "40",
       .text = "The gauge timer ticks of one pass of the gauge. 0 or more. "
               "Unused with AREA_MODE_NO_CHARGE."},
      {.name = "charge_area", .type = FieldType::kWhole, .low = 0,
       .high = kSkillIdMax, .fallback = "50",
       .text = "The growth at a full gauge. With AREA_MODE_AREA_GROWS, world "
               "units of target area, 0 or more. With "
               "AREA_MODE_HITS_GROW, the added hits minus 1, 0 to 99."},
      {.name = "area_mode", .type = FieldType::kMember, .set = &kAreaModeSet,
       .low = 0, .high = kSkillIdMax, .wholeAllowed = true,
       .fallback = "no_charge",
       .text = "How the gauge works. An integer is 0 or more."},
      {.name = "flags", .type = FieldType::kMembers, .set = &kSkillFlagSet,
       .low = 0, .high = kSkillFlagMask, .wholeAllowed = true,
       .fallback = "0",
       .text = "The skill flags. An integer is the flag bits, 0 to "
               "16777215."},
      {.name = "effects", .type = FieldType::kList,
       .text = "The effects of the skill, applied in order. At most 12. An "
               "entry is an effect id, a db.effect row, the table "
               "db.effect:Add returns or an EffectDefinition.",
       .table = "EffectDefinition"},
      {.name = "presentation", .type = FieldType::kBlock, .required = true,
       .requiredText = kNewRow,
       .fields = &GameTables::PresentationFields,
       .text = "How the skill plays. Required for a new row.",
       .table = "SkillVisual"},
  }};
  return fields;
}

std::span<const LuaField> GameTables::PresentationFields() {
  static constexpr std::array<LuaField, 8> fields{{
      {.name = "script", .type = FieldType::kMember, .set = &kScriptLabelSet,
       .text = "The motion script the skill plays. A new row can give a list "
               "of script lines in place of the label. A new row needs "
               "script or script_of."},
      {.name = "script_of", .type = FieldType::kRow, .low = 1,
       .high = kSkillIdMax, .rows = &kSkillTable,
       .text = "A stock skill whose motion script the skill plays. An id is "
               "1 or more. Only a new row without script takes it."},
      {.name = "eff_id", .type = FieldType::kWhole, .low = 0, .high = kInt32Max,
       .fallback = "0",
       .text = "The number of the effect played on the targets. 0 or more. "
               "0 plays effect 226."},
      {.name = "charge_id", .type = FieldType::kWhole, .low = 0,
       .high = kInt32Max, .fallback = "245",
       .text = "The number of the effect played on the owner when the skill "
               "starts. 1 or more."},
      {.name = "charge_sub", .type = FieldType::kText, .fallback = "a",
       .text = "The variant letter of the charge_id effect. One lowercase "
               "letter."},
      {.name = "reflect_id", .type = FieldType::kWhole, .low = 0,
       .high = kInt32Max, .fallback = "0",
       .text = "The number of the effect played after the target step. 0 or "
               "more. 0 plays none."},
      {.name = "reflect_sub", .type = FieldType::kText,
       .text = "The variant letter of the reflect_id effect. One lowercase "
               "letter or empty."},
      {.name = "se", .type = FieldType::kList, .fields = &CueField,
       .text = "The sound cues of the skill, one per cue slot in slot order. "
               "At most five.",
       .table = "CueDefinition"},
  }};
  return fields;
}

std::span<const LuaField> GameTables::EffectFields() {
  static constexpr std::array<LuaField, 24> fields{{
      {.name = "key", .type = FieldType::kText,
       .text = "The name of the row inside the mod. An effect with a key "
               "keeps its id for the run and can be stored in the save "
               "table."},
      {.name = "id", .type = FieldType::kWhole, .low = 0, .high = kEffectIdMax,
       .text = "The id of a stock skill or item effect to change. 0 to "
               "2147482647. A new effect gives no id."},
      {.name = "type", .type = FieldType::kMember, .set = &kEffectTypeSet,
       .required = true,
       .requiredText = kNewRow,
       .text = "What the effect does. A row with apply has no type."},
      {.name = "status", .type = FieldType::kMember, .set = &kEffectStatusSet,
       .withType = "status_ailment",
       .text = "The status ailment the effect applies. Only with "
               "EFFECT_TYPE_STATUS_AILMENT."},
      {.name = "state", .type = FieldType::kMember, .set = &kEffectStateSet,
       .withType = "buff_or_debuff",
       .text = "The state the effect applies. Only with "
               "EFFECT_TYPE_BUFF_OR_DEBUFF."},
      {.name = "param", .type = FieldType::kWhole, .low = kInt32Min,
       .high = kInt32Max,
       .text = "The ability param with EFFECT_TYPE_ABILITY, as for "
               "db.ability:Add. The form number with "
               "EFFECT_TYPE_FORM_CHANGE. Only with those two types."},
      {.name = "timed", .type = FieldType::kAny,
       .text = "True when a stat or resistance change wears off, false or "
               "nil when it is permanent. Not allowed with EFFECT_TYPE_MAX_HP "
               "and EFFECT_TYPE_MAX_MP.",
       .typeText = "boolean", .luaType = "boolean"},
      {.name = "flag", .type = FieldType::kMember, .set = &kBattleFlagSet,
       .withType = "battle_state",
       .text = "The battle flag the effect sets or clears. Only with "
               "EFFECT_TYPE_BATTLE_STATE."},
      {.name = "removes", .type = FieldType::kMember, .set = &kRemovesSet,
       .withType = "buff_and_debuff_removal",
       .text = "What the effect removes. Only with "
               "EFFECT_TYPE_BUFF_AND_DEBUFF_REMOVAL."},
      {.name = "swap", .type = FieldType::kMember, .set = &kSwapSet,
       .withType = "swap",
       .text = "What the effect swaps. Only with EFFECT_TYPE_SWAP."},
      {.name = "removal", .type = FieldType::kMember, .set = &kRemovalSet,
       .withType = "removal_from_battle",
       .text = "How the target leaves the battle. REMOVAL_EATEN KOs the "
               "target. Only with EFFECT_TYPE_REMOVAL_FROM_BATTLE."},
      {.name = "row", .type = FieldType::kMember, .set = &kRowSet,
       .withType = "row_change",
       .text = "The row the effect moves the target to. Only with "
               "EFFECT_TYPE_ROW_CHANGE."},
      {.name = "counter", .type = FieldType::kMember, .set = &kCounterSet,
       .withType = "damage_by_a_battle_count",
       .text = "The battle count that multiplies value. Only with "
               "EFFECT_TYPE_DAMAGE_BY_A_BATTLE_COUNT."},
      {.name = "class", .type = FieldType::kMember, .set = &kClassSet,
       .withType = "shadow_class_level",
       .text = "The class whose level the effect changes outside battle. "
               "Only with EFFECT_TYPE_SHADOW_CLASS_LEVEL."},
      {.name = "race", .type = FieldType::kMember, .set = &kRaceSet,
       .withType = "instant_ko_by_race",
       .text = "The race the effect KOs. Only with "
               "EFFECT_TYPE_INSTANT_KO_BY_RACE."},
      {.name = "family", .type = FieldType::kWhole, .low = kInt32Min,
       .high = kInt32Max, .withType = "instant_ko_by_family",
       .text = "The enemy family the effect KOs. Only with "
               "EFFECT_TYPE_INSTANT_KO_BY_FAMILY."},
      {.name = "attack_kind", .type = FieldType::kMember,
       .set = &kAttackKindSet,
       .text = "The attacks that restore HP or MP. Only with "
               "EFFECT_TYPE_BUFF_OR_DEBUFF and state "
               "EFFECT_STATE_HP_GAIN_ON_ATTACK or "
               "EFFECT_STATE_MP_GAIN_ON_ATTACK."},
      {.name = "value", .type = FieldType::kWhole, .low = kInt32Min,
       .high = kInt32Max, .fallback = "0",
       .text = "The amount of the effect. Not allowed with "
               "EFFECT_TYPE_ABILITY and EFFECT_TYPE_INSTANT_KO_BY_FAMILY."},
      {.name = "duration", .type = FieldType::kWhole, .low = kInt32Min,
       .high = kInt32Max, .fallback = "0",
       .text = "The duration in battle time, where 60 is about one turn. A "
               "new status ailment row, and a new row of a state that wears "
               "off, need it. 0 there cures the status or removes the "
               "state."},
      {.name = "rate", .type = FieldType::kWhole, .low = 0,
       .high = kEffectRateMax, .fallback = "100",
       .text = "The chance in percent that the effect applies. 0 to 200. 0 "
               "applies one time in 100, and above 100 overcomes part of a "
               "resistance."},
      {.name = "mode", .type = FieldType::kMember, .set = &kEffectModeSet,
       .low = 0, .high = kEffectModeMax, .wholeAllowed = true,
       .fallback = "0",
       .text = "How the effect applies value. 0 to 4. What each number "
               "does depends on type."},
      {.name = "attributes", .type = FieldType::kMembers, .set = &kAttributeSet,
       .atLeastOne = true, .fallback = "non_elemental",
       .text = "The elements of the effect. The default applies to "
               "EFFECT_TYPE_HP_CHANGE and EFFECT_TYPE_MP_CHANGE."},
      {.name = "ability", .type = FieldType::kMember, .set = &kAbilityCodeSet,
       .withType = "ability",
       .text = "The ability the effect grants. param holds its param. Only "
               "with EFFECT_TYPE_ABILITY."},
      {.name = "apply", .type = FieldType::kFunction,
       .text = "The behavior of the row, called as apply(target, e) after "
               "the chance roll. Returns true when the effect applied, false "
               "when it missed and nil for no effect. The row needs key and "
               "takes only value, duration and rate besides apply. Only a "
               "skill or a used item runs it. Equipment and abilities refuse "
               "the row.",
       .typeText = "function(target, e)",
       .luaType = "fun(target: Chara?, e: EffectInfo): boolean?"},
  }};
  return fields;
}

std::span<const LuaField> GameTables::ItemFields() {
  static constexpr std::array<LuaField, 19> fields{{
      {.name = "key", .type = FieldType::kText, .required = true,
       .requiredText = kNewRow,
       .text = "The name of the row inside the mod. 1 to 48 lowercase "
               "letters, digits and underscores. Required for a new row."},
      {.name = "id", .type = FieldType::kWhole, .low = 1, .high = kInt32Max,
       .text = "The id of a stock item to change. 1 or more. A new item "
               "gives key instead."},
      {.name = "name", .type = FieldType::kText, .required = true,
       .requiredText = kNewRow,
       .text = "The item name in every language. Not empty, with no tab, "
               "double quote or line break. Required for a new row."},
      {.name = "record", .type = FieldType::kText,
       .text = "The long text of the notebook page in every language. No "
               "tab, double quote or line break."},
      {.name = "description", .type = FieldType::kText,
       .text = "The help line in every language. No tab, double quote or "
               "line break."},
      {.name = "engine_type", .type = FieldType::kWhole, .low = 0,
       .high = kItemEngineTypeMax, .fallback = "5",
       .text = "The kind of item. 0 to 5. Only a new row takes it."},
      {.name = "subtype", .type = FieldType::kWhole, .low = 0,
       .high = kItemSubtypeMax, .fallback = "7",
       .text = "The subtype within the engine type. 0 to 7. engine_type 3 "
               "with subtype 2 is a magic book. Only a new row takes it."},
      {.name = "spell", .type = FieldType::kRow, .low = 1,
       .high = kSkillIdMax, .rows = &kSkillTable,
       .text = "The magic a magic book teaches. A stock skill of id 1 to 72. "
               "A magic book needs it, and only a new magic book takes it."},
      {.name = "usable", .type = FieldType::kMembers, .set = &kUsableSet,
       .text = "Where the item can be used. With an empty list the item "
               "cannot be used."},
      {.name = "reach", .type = FieldType::kMember, .set = &kReachSet,
       .text = "How far the item reaches."},
      {.name = "target_shape", .type = FieldType::kMember,
       .set = &kTargetShapeSet, .numbers = kTargetShapeNumbers,
       .text = "The shape of the target area."},
      {.name = "target_side", .type = FieldType::kMember,
       .set = &kTargetSideSet, .numbers = kTargetSideNumbers,
       .text = "The side the item targets."},
      {.name = "flags", .type = FieldType::kWhole, .low = 0,
       .high = kItemFlagMask,
       .text = "The flag bits of the row. 0 to 16777215."},
      {.name = "price", .type = FieldType::kWhole, .low = 0, .high = kInt32Max,
       .text = "The buy price where a shop list leaves the price blank. 0 "
               "or more. The sell price is half of it."},
      {.name = "icon", .type = FieldType::kWhole, .low = 0,
       .high = kItemIconMax, .fallback = "19",
       .text = "The item icon. 0 to 27."},
      {.name = "category", .type = FieldType::kMember,
       .set = &kItemCategorySet,
       .text = "The menu tab the item is listed under. An item that no menu "
               "lists has none. A new row without it takes the tab of its "
               "engine type and subtype."},
      {.name = "effects", .type = FieldType::kList,
       .text = "The effects of the item, replacing its list. An entry is an "
               "item or skill effect id, a db.effect row, the table "
               "db.effect:Add returns or an EffectDefinition. A magic book "
               "has none.",
       .table = "EffectDefinition"},
      {.name = "picture", .type = FieldType::kText,
       .text = "The path of a .dds file in the mod folder that the equipment "
               "screen shows for the item. A DDS file or a texture in the "
               "item_rec form. Only a new row takes it."},
      {.name = "notebook_number", .type = FieldType::kWhole,
       .low = kItemObtainedMax + 1, .high = kInt32Max,
       .text = "The number of the item in the notebook item list. 513 or "
               "more, held by no stock entry or other item. A new row "
               "without it takes the next free number from 951. Only a new "
               "row takes it."},
  }};
  return fields;
}

std::span<const LuaField> GameTables::EnemyFields() {
  static const std::vector<LuaField> fields = [] {
    constexpr std::string_view kStatText =
        "The base's value when left out.";
    std::vector<LuaField> out{
        {.name = "key", .type = FieldType::kText, .required = true,
         .requiredText = kNewRow,
         .text = "The name of the row inside the mod. 1 to 48 lowercase "
                 "letters, digits and underscores. Only db.enemy_zako:Add "
                 "takes it."},
        {.name = "id", .type = FieldType::kAny,
         .text = "The stock enemy to change. For db.enemy_zako:Add an ENEMY_ "
                 "member, a db.enemy_zako row or a zako id. For "
                 "db.enemy_boss:Add a db.enemy_boss row or a boss id. A new "
                 "variant gives key instead."},
        {.name = "base", .type = FieldType::kRow, .set = &kEnemySet,
         .low = 1, .high = kEnemyBossIdBase - 1, .required = true,
         .requiredText = kNewRow,
         .rows = &ScriptManTask::EnemyZako(),
         .text = "The stock zako the variant copies. An id is 1 to 9999. "
                 "Required for a new variant."},
        {.name = "name", .type = FieldType::kText,
         .text = "The enemy name in every language. 1 to 16 UTF-16 units, "
                 "with no comma, tab, double quote or line break."},
    };
    for (const auto &[name, column] : kEnemyNumberColumns)
      out.push_back({.name = name, .type = FieldType::kWhole,
                     .low = -kInt32Max, .high = kInt32Max,
                     .text = kStatText.data()});
    out.push_back({.name = "resistance", .type = FieldType::kBlock,
                   .fields = &EnemyResistFields,
                   .text = "The resistances to change, keyed by name.",
                   .table = "EnemyResistance"});
    out.push_back({.name = "drops", .type = FieldType::kList,
                   .text = "The items a win over the enemy can give, "
                           "replacing the base's list. At most two.",
                   .table = "EnemyReward"});
    out.push_back({.name = "steals", .type = FieldType::kList,
                   .text = "The items a steal takes, replacing the base's "
                           "list. At most two.",
                   .table = "EnemyReward"});
    out.push_back({.name = "bestiary", .type = FieldType::kText,
                   .text = "The bestiary text in every language. No tab, "
                           "double quote or line break. The base's text when "
                           "left out."});
    return out;
  }();
  return fields;
}

std::span<const LuaStruct> GameTables::Structs() {
  static const std::array<LuaStruct, 8> structs{{
      {.name = "SkillDefinition",
       .text = "The table db.skill:Add takes. A table with id changes the "
               "skill of that id, and a table with key adds a skill.",
       .fields = SkillFields()},
      {.name = "SkillVisual",
       .text = "The presentation field of a SkillDefinition. It sets the "
               "motion, effects and sounds of the skill.",
       .fields = PresentationFields()},
      {.name = "EffectDefinition",
       .text = "The table db.effect:Add takes. A table with id changes the "
               "skill or item effect of that id, and a table without id adds "
               "an effect. The effects list of a SkillDefinition takes the "
               "same table.",
       .fields = EffectFields()},
      {.name = "CueDefinition",
       .text = "One entry of the se list of a SkillVisual.",
       .fields = CueField()},
      {.name = "ItemDefinition",
       .text = "The table db.item:Add takes. A table with key adds an item, "
               "and a table with id changes the given fields of a stock "
               "item.",
       .fields = ItemFields()},
      {.name = "EnemyDefinition",
       .text = "The table db.enemy_zako:Add and db.enemy_boss:Add take. With "
               "key, db.enemy_zako:Add adds a variant of a stock zako. With "
               "id, either call changes the given fields of a stock enemy. "
               "The fields number, category, size, grid, species and "
               "movement cannot change.",
       .fields = EnemyFields()},
      {.name = "EnemyResistance",
       .text = "The resistance field of an EnemyDefinition.",
       .fields = EnemyResistFields()},
      {.name = "EnemyReward",
       .text = "One entry of the drops or steals list of an "
               "EnemyDefinition.",
       .fields = EnemyRewardFields()},
  }};
  return structs;
}

} // namespace bd::engine

// ImpItemSkill__TranslateEffectRow, with the cells of the row at r28 and its
// engine type just stored in the type cell.
REX_MIDASM_HOOK(bdEffectRowTypeHook, (u32 cells)) {
  const i32 id = bd::mem::try_load<i32>(cells);
  if (id <= 0 ||
      !bd::engine::GameTables::Get().IsLuaEffect(static_cast<u32>(id)))
    return;
  bd::mem::try_store<u32>(
      cells + static_cast<u32>(bd::engine::EffectCell::kType) *
                  static_cast<u32>(sizeof(u32)),
      bd::engine::kEffectEngineTypeLua);
}
REX_MIDASM_AT(bdEffectRowTypeHook, 0x821C9020, before, r28);

// ScriptManTask__Init state 0, ahead of the enemy table loads, with the
// bdGetGlobalConfig result in r3, which the hook leaves alone.
REX_MIDASM_HOOK(bdEnemyTablesLoadHook, ()) {
  bd::engine::GameTables::Get().BuildEnemies();
}
REX_MIDASM_AT(bdEnemyTablesLoadHook, 0x8219BFF4, before);

// bdEnemyResourceInit, with the zako id it prints the sound bank name from.
REX_MIDASM_HOOK(bdEnemySoundBankHook, (PPCRegister &r5)) {
  if (const std::optional<u32> base =
          bd::engine::GameTables::Get().EnemyBase(r5.u32))
    r5.u64 = *base;
}
REX_MIDASM_AT(bdEnemySoundBankHook, 0x822101D0, before, r5);
