/**
 * @file    engine/script/message_record.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "engine/script/message_record.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <rex/memory/endian.h>
#include <rex/ppc/hook.h>
#include <rex/string/text.h>

#include "core/memory_helpers.h"

// The stock message record lookup and the name lookup the plate uses, called
// past the hooks on them.
REX_IMPORT(__imp__bdScriptFindMessage, FindMessageRecord,
           u32(u32, u32, u32));
REX_IMPORT(__imp__bdCharaDisplayName, FindCharacterName, u32(u32, u32));

namespace bd::engine {

namespace {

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

// The control code a stock prompt ends with. The window that reads it does not
// wait for a button and keeps its text, so the choice opens over the prompt.
constexpr std::u16string_view kChoiceFollowsCode = u"#Y";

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
  std::u16string plate = MessageRecord::DrawableText(name, false);
  plate.erase(std::remove(plate.begin(), plate.end(), u'<'), plate.end());
  plate = Trimmed(plate);
  if (plate.size() > kPlateChars)
    plate.resize(kPlateChars);
  return plate;
}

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

struct HostState {
  TextState text;

  // Serves a record of the open text set under its reserved id and leaves
  // every other lookup to the engine.
  u32 FindMessage(u32 script, u32 id, u32 mode) {
    text.serving = false;
    if (mode && text.block) {
      if (id >= MessageRecord::kTextIdFirst &&
          id - MessageRecord::kTextIdFirst < text.messageCount) {
        text.serving = true;
        return text.messages + (id - MessageRecord::kTextIdFirst) *
                                   static_cast<u32>(sizeof(MessageRecord_t));
      }
      if (id == MessageRecord::kChoiceGroupId && text.optionCount)
        return text.options;
    }
    return FindMessageRecord(script, id, mode);
  }

  // The name the message window prints on its plate for a speaker. A text set
  // with no plate of its own takes the game's name for the record's speaker.
  u32 CharacterName(u32 kind, u32 number) {
    if (text.block && text.serving && kind == kNameKindCharacter) {
      text.serving = false;
      if (text.plate)
        return text.plate;
    }
    return FindCharacterName(kind, number);
  }
};

std::optional<HostState> g_host;

u32 bdScriptFindMessage_hook(u32 script, u32 id, u32 mode) {
  return g_host->FindMessage(script, id, mode);
}

u32 CharacterName_hook(u32 kind, u32 number) {
  return g_host->CharacterName(kind, number);
}

} // namespace

std::u16string MessageRecord::DrawableText(std::string_view utf8, bool lines,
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

std::vector<std::u16string> MessageRecord::TextPages(std::string_view utf8,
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

std::u16string MessageRecord::OptionText(std::string_view utf8,
                                         bool *altered) {
  std::u16string text = Trimmed(DrawableText(utf8, false, altered));
  if (text.size() > kOptionChars)
    text.resize(kOptionChars);
  return text;
}

bool MessageRecord::OpenText(const Text &text,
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

  TextState &live = g_host->text;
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

void MessageRecord::CloseText() {
  TextState &live = g_host->text;
  if (live.block)
    mem::SystemFree(live.block);
  live = TextState{};
}

u32 MessageRecord::Write(u32 id, std::u16string_view page) {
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

u32 MessageRecord::WritePlate(std::string_view name) {
  const std::u16string plate = PlateText(name);
  const u32 at = mem::SystemAlloc(StringBytes(plate), kTextAlignment);
  if (!at)
    return 0;
  u32 cursor = at;
  PutString(cursor, plate);
  return at;
}

void MessageRecord::AttachTitle() { g_host.emplace(); }

void MessageRecord::DetachTitle() { g_host.reset(); }

} // namespace bd::engine

REX_HOOK(bdScriptFindMessage, bd::engine::bdScriptFindMessage_hook);
REX_HOOK(bdCharaDisplayName, bd::engine::CharacterName_hook);
