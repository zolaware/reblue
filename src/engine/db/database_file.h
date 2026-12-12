/**
 * @file    engine/db/database_file.h
 * @brief   The addresses of the tables the engine builds, the database files
 *          they are read from and the readers of their rows, for the game
 *          table files.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <rex/kernel/memory_view.h>
#include <rex/kernel/types/memory.h>
#include <rex/types.h>

#include "core/logging.h"
#include "engine/db/game_tables.h"
#include "vfs/vfs.h"

namespace bd::engine {

namespace addr {
REX_GUEST_GLOBAL(be_u32, kItemTable, 0x82DC9A98);       // ITEM::TABLE array
REX_GUEST_GLOBAL(be_u32, kItemTableCount, 0x82DC9AA0);  // record count
REX_GUEST_GLOBAL(be_u32, kSkillTable, 0x82DC9AF0);      // SKILL::TABLE array
REX_GUEST_GLOBAL(be_u32, kSkillTableCount, 0x82DC9AF4); // record count
REX_GUEST_GLOBAL(be_u32, kItemTableFill, 0x82DC9AA4);
REX_GUEST_GLOBAL(be_u32, kSkillTableFill, 0x82DC9AF8);
REX_GUEST_GLOBAL(be_u32, kEffectPool, 0x82DC9530);     // 28 byte effect slots
REX_GUEST_GLOBAL(be_u32, kEffectPoolFill, 0x82DC9B00); // slots filled so far
REX_GUEST_GLOBAL((std::array<BGMRecord_t, kBGMTableCount>), kBGMTable,
                 0x82057B90);
// The vectors bdCharacterDataInit fills.
REX_GUEST_GLOBAL((rex::kernel::GuestStdVector<
                     NamelistChrRow_t,
                     rex::kernel::GuestStdVectorLayout::kWithAllocator>),
                 kNamelistChrRows, 0x8277988C);
REX_GUEST_GLOBAL((rex::kernel::GuestStdVector<
                     IdChrModelRow_t,
                     rex::kernel::GuestStdVectorLayout::kWithAllocator>),
                 kIdChrModelRows, 0x8277989C);
REX_GUEST_GLOBAL((rex::kernel::GuestStdVector<
                     IdChrTableRow_t,
                     rex::kernel::GuestStdVectorLayout::kWithAllocator>),
                 kIdChrTableRows, 0x827798AC);
REX_GUEST_GLOBAL((rex::kernel::GuestStdVector<
                     CharaModelPack_t,
                     rex::kernel::GuestStdVectorLayout::kWithAllocator>),
                 kCharaModelPacks, 0x827798BC);
} // namespace addr

MirrorRange SkillRows();

inline constexpr MirrorCollection kSkillTable{"skill", kSkillTableType,
                                              SkillRows, "id", "name"};

inline constexpr u32 kTextCap = 1024;

inline constexpr std::string_view kSkillTableFile = "database\\sktb_new.u16";
inline constexpr std::string_view kSkillMotionFile =
    "database\\battle\\btl_motion.csv";
inline constexpr std::string_view kSkillEffectFile =
    "database\\battle\\skill_eff.csv";
inline constexpr std::string_view kSkillSoundFile =
    "database\\battle\\skill_se.csv";
inline constexpr std::string_view kEffectTableFile = "database\\skef_new.u16";
inline constexpr std::string_view kItemTableFile = "database\\ittb.u16";
inline constexpr std::string_view kItemEffectFile = "database\\itef.u16";
inline constexpr std::array<std::string_view, 2> kEffectFiles{
    kEffectTableFile, kItemEffectFile};
inline constexpr std::string_view kItemConvFile =
    "database\\camp\\itm_conv.csv";
inline constexpr u32 kItemConvIdCell = 0;

inline constexpr std::string_view kItemWordStem = "itwd";

inline constexpr std::string_view kItemPatch = "lua:items:db";
inline constexpr std::string_view kItemPictureMount = "lua:items:pictures";

inline constexpr std::string_view kShopPatch = "lua:shops:db";

inline constexpr std::string_view kShopFilesMount = "lua:shops:files";
inline constexpr std::string_view kUpdatePatch = "lua:updates:db";

inline constexpr std::string_view kEffectFolderDir = "effect\\battle";

inline constexpr u32 kEffectNumberMax = 999;

inline constexpr std::string_view kMotionScriptDir = "database\\battle\\motscr";
inline constexpr u32 kSharedScriptMember = 0;
inline constexpr std::string_view kSectionEnd = "<eof>";

inline constexpr std::string_view kScriptEffectPrefix = "BEF_";
inline constexpr std::string_view kEffectDefaultSub = "c";
inline constexpr std::string_view kEffSeqExtension = ".efp";
inline constexpr std::string_view kEffectExtension = ".eff";

inline constexpr std::string_view kWrittenScript = "sk05";
inline constexpr std::string_view kWrittenScriptPatch = "lua:scripts:motscr";

inline constexpr std::string_view kLineBreak = "\r\n";

inline constexpr std::array<std::string_view, 10> kWordLanguages = {
    "jp", "us", "de", "fr", "es", "it", "kr", "tw", "cn", "po",
};

u32 Cell(SkillColumn column);

// The file the engine reads for a table: the download pack's when one serves
// it, the shipped one otherwise.
vfs::Key ServedKey(std::string_view file);

// The position of the row among the rows that are not blank, and its cells.
struct FoundRow {
  size_t index = 0;
  std::vector<std::string> cells;
};

// The rows of a database file that are not blank.
class DatabaseFile : public std::vector<std::string> {
public:
  static DatabaseFile Decode(const std::vector<u8> &bytes);
  static DatabaseFile Base(const vfs::Key &key);
  // With the patches mods mounted, else as the shipped packs hold it.
  static DatabaseFile Served(const vfs::Key &key);

  // The Japanese tables separate cells with tabs, the others with commas.
  char Separator() const;
  std::vector<std::vector<std::string>> RowCells() const;
  std::optional<FoundRow> RowWithId(u32 column, u32 id) const;
  // ImpItemSkill__Init counts the rows whose first cell is not empty.
  size_t LoadedRowCount() const;

  static std::vector<std::string> Cells(std::string_view row,
                                        char separator = ',');
  // The word rows quote a description that holds a comma, so a split that
  // ignores quotes would cut it.
  static std::vector<std::string> QuotedCells(std::string_view row,
                                              char separator);
  static std::string Joined(const std::vector<std::string> &cells,
                            char separator = ',');
  // The word file cell reader 0x82212B80 keeps a comma inside double quotes.
  static std::string QuotedCell(std::string_view text, char separator);
  static std::string WordRow(const std::vector<std::string> &cells,
                             char separator);
};

std::optional<u32> Number(std::string_view cell);

// A cue name goes into a comma separated row.
bool IsWord(std::string_view text);

std::string EffectFile(u32 number, std::string_view sub,
                       std::string_view extension = kEffSeqExtension);

std::string MotionScriptFile(u32 member);

std::string SectionHeader(u32 member, std::string_view script);

std::string MotionScriptText(u32 member);

std::optional<std::string> SectionOf(std::string_view text, u32 member,
                                     std::string_view script);

struct MemberSection {
  std::string_view chara;
  u32 member = 0;
  std::optional<std::string> text;
};

// A party member plays its own file's section, else the one of motscr_pc00.
std::vector<MemberSection> PartySections(std::string_view script);

// A SET_EFFSEQ or SET_EFFECT line with effect -1, filled from the skill's row.
struct FilledEffect {
  std::string_view chara;
  std::string command;
  std::string sub;
  bool seq = true;

  // For effect 0 SET_EFFSEQ loads bef_226.efp and SET_EFFECT bef_226c.eff.
  std::string File(u32 effId) const;
};

inline constexpr u32 kFileTypeAddEnemies = 6;
inline constexpr u32 kFileTypeReviveFallen = 7;
inline constexpr u32 kFileTypeSwapOutEnemies = 11;

// ImpItemSkill__TranslateSkillRow 0x821C7FC0 reads other subtype cells as 0.
struct SkillSubtypeRule {
  bool settable = true; // false where the engine overwrites the subtype
  u32 high = 3;
  u32 offset = 0; // the cell holds the subtype plus offset
};

SkillSubtypeRule SkillSubtypes(u32 fileType);

inline constexpr u32 kEffectIdCell = 0;
inline constexpr u32 kPresentationIdCell = 0;
inline constexpr u32 kMotionScriptCell = 1;
inline constexpr u32 kEffectsEffCell = 1;
inline constexpr u32 kEffectsChargeIdCell = 2;
inline constexpr u32 kEffectsChargeSubCell = 3;
inline constexpr u32 kEffectsReflectIdCell = 4;
inline constexpr u32 kEffectsReflectSubCell = 5;
inline constexpr u32 kPresentationEffectCells = 6;
inline constexpr u32 kSoundCueFirstCell = 1;

std::vector<vfs::Key> KeyVariants(std::string_view file);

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

inline constexpr std::string_view kEnemyZakoFile =
    "database\\enemy_zako_new.u16";
inline constexpr std::string_view kEnemyBossFile =
    "database\\enemy_boss_new.u16";

inline constexpr std::string_view kTextBreakers = "\t\"\r\n";
inline constexpr std::string_view kEnemyPatch = "lua:enemies:db";
inline constexpr std::string_view kEnemyFilesMount = "lua:enemies:files";

std::string ZakoId(u32 id);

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

} // namespace bd::engine
