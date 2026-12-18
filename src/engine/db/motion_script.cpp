/**
 * @file    engine/db/motion_script.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 * @license   BSD 3-Clause License
 */
#include "engine/db/game_tables.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <format>
#include <limits>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "engine/chara/chara.h"
#include "engine/db/database_file.h"

namespace bd::engine {

namespace {

constexpr std::string_view kScriptNoLines =
    "a script written in Lua holds at least one line";
constexpr std::string_view kD2AnimeDir = "battle\\d2anime";
constexpr std::string_view kD2AnimeText = "bt_d2_";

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

  std::string MembersText() const;
  const EnumEntry *Taken(const ScriptValue &value) const;
  std::optional<std::string> Text(const ScriptValue &value,
                                  std::string &out) const;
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

const ScriptCommandCells *CommandCells(u32 code) {
  for (const ScriptCommandCells &cells : kScriptCommandCells)
    if (static_cast<u32>(cells.command) == code)
      return &cells;
  return nullptr;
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

std::string ScriptCell::MembersText() const {
  std::vector<const EnumEntry *> members;
  if (places.empty())
    for (const EnumEntry &entry : set->entries)
      members.push_back(&entry);
  else
    for (const ScriptPlace place : places)
      if (const EnumEntry *entry = set->Holding(static_cast<u32>(place)))
        members.push_back(entry);
  if (members.size() > kScriptListedMembersMax)
    return "a member of " + set->Prefix();
  std::string out = "one of ";
  for (size_t i = 0; i < members.size(); ++i) {
    if (i)
      out += i + 1 == members.size() ? " or " : ", ";
    out += set->Constant(members[i]->name);
  }
  return out;
}

const EnumEntry *ScriptCell::Taken(const ScriptValue &value) const {
  if (!value.IsMemberOf(*set))
    return nullptr;
  const EnumEntry *entry = set->Named(value.text);
  if (!places.empty() &&
      std::find(places.begin(), places.end(),
                static_cast<ScriptPlace>(entry->value)) == places.end())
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

std::optional<std::string> ScriptCell::Text(const ScriptValue &value,
                                            std::string &out) const {
  const bool whole = value.type == ScriptValueType::kWhole;
  const bool text = value.type == ScriptValueType::kText;
  const bool list = value.type == ScriptValueType::kList &&
                    value.list.size() > 1;
  switch (type) {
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
    if (const EnumEntry *entry = Taken(value)) {
      out = entry->name;
      return std::nullopt;
    }
    if (!listExample.empty() && list)
      if (const EnumEntry *entry = Taken(value.list[0]))
        if (const std::optional<std::string> parts =
                PartsText(std::span(value.list).subspan(1))) {
          out = std::format("{}:{}", entry->name, *parts);
          return std::nullopt;
        }
    const std::string members = MembersText();
    if (listExample.empty())
      return members;
    return std::format("{}, or a list of one of them and numbers such as {}",
                       members, listExample);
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

} // namespace

bool ScriptValue::IsMemberOf(const EnumSet &enumSet) const {
  return type == ScriptValueType::kMember && set == enumSet.name &&
         enumSet.Named(text);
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
    const EnumEntry *entry =
        line.size() > 1 && line[1].IsMemberOf(kScriptCommandSet)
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
                spec->cells[c].Text(line[c + 2], cell))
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
        need({"eff_id", filled.File(effId), false, usedBy});
      else
        need({"script", filled.File(static_cast<u32>(own)), false, usedBy});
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
    rows.push_back(DatabaseFile::Joined(cells));
    lastName = command;
  }
  if (last != ScriptCommand::kSetEnd)
    return std::format("the last line of the script is {}, and a script ends "
                       "with {}",
                       lastName, kScriptCommandSet.Constant("SET_END"));
  return std::nullopt;
}

} // namespace bd::engine
