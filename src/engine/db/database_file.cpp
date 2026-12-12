/**
 * @file    engine/db/database_file.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 * @license   BSD 3-Clause License
 */
#include "engine/db/database_file.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstddef>
#include <cstring>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <rex/memory/endian.h>
#include <rex/string/text.h>

#include "engine/chara/chara.h"
#include "vfs/vfs.h"

namespace bd::engine {

u32 Cell(SkillColumn column) { return static_cast<u32>(column); }

vfs::Key ServedKey(std::string_view file) {
  const vfs::Key key = vfs::Key::FromRelative(file).Localized();
  const std::optional<vfs::Key> alias = key.DownloadAlias();
  return alias && vfs::VFS::Get().Files().Base(*alias) ? *alias : key;
}

DatabaseFile DatabaseFile::Decode(const std::vector<u8> &bytes) {
  DatabaseFile rows;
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

DatabaseFile DatabaseFile::Base(const vfs::Key &key) {
  const std::optional<vfs::ReadResult> file =
      vfs::VFS::Get().Files().Base(key);
  return file ? Decode(file->bytes) : DatabaseFile();
}

DatabaseFile DatabaseFile::Served(const vfs::Key &key) {
  const vfs::FileSystem &files = vfs::VFS::Get().Files();
  std::optional<vfs::ReadResult> file = files.Read(key);
  if (!file)
    file = files.Base(key);
  return file ? Decode(file->bytes) : DatabaseFile();
}

size_t DatabaseFile::LoadedRowCount() const {
  return static_cast<size_t>(
      std::count_if(begin(), end(), [](const std::string &row) {
        return row.front() != ',' && row.front() != '\t';
      }));
}

std::vector<std::string> DatabaseFile::Cells(std::string_view row,
                                             char separator) {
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

std::string DatabaseFile::Joined(const std::vector<std::string> &cells,
                                 char separator) {
  std::string row;
  for (size_t i = 0; i < cells.size(); ++i) {
    if (i)
      row += separator;
    row += cells[i];
  }
  return row;
}

std::string DatabaseFile::QuotedCell(std::string_view text, char separator) {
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

std::string DatabaseFile::WordRow(const std::vector<std::string> &cells,
                                  char separator) {
  std::vector<std::string> quoted;
  quoted.reserve(cells.size());
  for (const std::string &cell : cells)
    quoted.push_back(QuotedCell(cell, separator));
  return Joined(quoted, separator);
}

char DatabaseFile::Separator() const {
  if (empty())
    return ',';
  const size_t at = front().find_first_of(",\t");
  return at != std::string::npos && front()[at] == '\t' ? '\t' : ',';
}

std::vector<std::vector<std::string>> DatabaseFile::RowCells() const {
  const char separator = Separator();
  std::vector<std::vector<std::string>> cells;
  cells.reserve(size());
  for (const std::string &row : *this)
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

bool IsWord(std::string_view text) {
  return !text.empty() &&
         std::all_of(text.begin(), text.end(), [](char c) {
           return std::isalnum(static_cast<unsigned char>(c)) || c == '_';
         });
}

std::string EffectFile(u32 number, std::string_view sub,
                       std::string_view extension) {
  return std::format("{}\\bef_{:03}\\bef_{:03}{}{}", kEffectFolderDir, number,
                     number, sub, extension);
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

std::string FilledEffect::File(u32 effId) const {
  const std::string_view extension = seq ? kEffSeqExtension : kEffectExtension;
  if (!effId)
    return EffectFile(kPresentationEffectFallback,
                      seq ? std::string_view() : kEffectDefaultSub, extension);
  return EffectFile(effId, sub, extension);
}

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

std::vector<vfs::Key> KeyVariants(std::string_view file) {
  const vfs::Key key = vfs::Key::FromRelative(file);
  std::vector<vfs::Key> keys{key};
  if (const std::optional<vfs::Key> alias = key.DownloadAlias())
    keys.push_back(*alias);
  return keys;
}

std::vector<std::string> DatabaseFile::QuotedCells(std::string_view row,
                                                   char separator) {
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

std::optional<FoundRow> DatabaseFile::RowWithId(u32 column, u32 id) const {
  const char separator = Separator();
  for (size_t i = 0; i < size(); ++i) {
    std::vector<std::string> cells = Cells((*this)[i], separator);
    if (cells.size() > column && Number(cells[column]) == id)
      return FoundRow{i, std::move(cells)};
  }
  return std::nullopt;
}

std::string ZakoId(u32 id) { return std::format("em{:03}", id); }

} // namespace bd::engine
