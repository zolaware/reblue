/**
 * @file    engine/script/message_record.h
 * @brief   One row of a stage message table, as bdScriptFindMessage returns
 *          it, and the host text the message windows draw from such rows.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <rex/types.h>

#include "engine/object.h"

namespace bd::engine {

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

class MessageRecord : public Object {
public:
  MessageRecord() = default;
  explicit MessageRecord(u32 address) : Object(address) {}

  // Host text for the message windows. The lookup of a message record serves
  // these under reserved ids in place of a stage message, and a choice reads
  // its options from kChoiceGroupId, whose records follow each other. One set
  // is live at a time, from OpenText until CloseText or the next OpenText.
  static constexpr u32 kTextIdFirst = 195000;
  static constexpr u32 kTextMaxMessages = 16;
  static constexpr u32 kChoiceGroupId = 60000;
  static constexpr u32 kChoiceMaxOptions = 4;
  // The destination word of a transition2 that names kChoiceGroupId.
  static constexpr u32 kChoiceDestination = 0x10000 + kChoiceGroupId;

  struct Text {
    std::vector<std::u16string> messages; // message i has id kTextIdFirst + i
    std::vector<std::u16string> options;
    // The last message is the prompt of a choice. Its window then stays up
    // with its text while the options show, as a stock prompt's does.
    bool choiceFollows = false;
  };

  // What the message window can draw: ASCII and Latin-1. The characters that
  // start a control code are dropped, any other character becomes '?', and a
  // line break is kept when lines is set and becomes a space otherwise.
  // altered is set when a character was dropped or replaced.
  static std::u16string DrawableText(std::string_view utf8, bool lines,
                                     bool *altered = nullptr);

  // Text cut into windows. A window holds three rows of text under the plate,
  // counted by a conservative wrap width and by forced line breaks, and about
  // 140 characters. Empty when nothing is left to show.
  static std::vector<std::u16string> TextPages(std::string_view utf8,
                                               bool *altered = nullptr);

  // One choice option, cut to the 63 characters the menu copies.
  static std::u16string OptionText(std::string_view utf8,
                                   bool *altered = nullptr);

  // Puts text into engine memory. A line break in a message starts the next
  // of the three rows a message record carries. speaker names the plate of
  // every message, and the plate is blank when it is empty. With no speaker
  // the plate is the game's own name for speakerModel, the character number
  // the record carries, which the engine also uses to find the speaker. False
  // when the memory could not be had.
  static bool OpenText(const Text &text,
                       std::optional<std::string_view> speaker,
                       u32 speakerModel);
  static void CloseText();

  static u32 Write(u32 id, std::u16string_view page);

  // A name as the message window's plate draws it, written to engine memory
  // that the caller frees with SystemFree. Zero when the memory could not be
  // had.
  static u32 WritePlate(std::string_view name);

  // Before the title launches.
  static void AttachTitle();

  // After the title unloaded. Clears the host text without touching game
  // memory.
  static void DetachTitle();
};

} // namespace bd::engine
