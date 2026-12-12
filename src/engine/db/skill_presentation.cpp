/**
 * @file    engine/db/skill_presentation.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 * @license   BSD 3-Clause License
 */
#include "engine/db/game_tables.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <cstddef>
#include <format>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <rex/string/text.h>

#include "core/logging.h"
#include "engine/chara/chara.h"
#include "engine/chara/player.h"
#include "engine/db/database_file.h"
#include "vfs/vfs.h"

namespace bd::engine {

namespace {

constexpr std::string_view kCueListFile =
    "!necessity\\bd_system\\sound\\selist.csv";
constexpr u32 kCueNameCell = 1;

constexpr std::string_view kEffSeqCommand = "SET_EFFSEQ";
constexpr std::string_view kEffectCommand = "SET_EFFECT";
constexpr u32 kScriptEffectCell = 3;
constexpr u32 kScriptSubCell = 5;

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
      const std::vector<std::string> cells = DatabaseFile::Cells(line);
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

} // namespace

bool GameTables::LoadCues() {
  if (cues_.empty())
    for (const std::string &row :
         DatabaseFile::Base(vfs::Key::FromRelative(kCueListFile))) {
      if (row.starts_with('#'))
        continue;
      const std::vector<std::string> cells = DatabaseFile::Cells(row);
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
  const std::optional<FoundRow> motion =
      DatabaseFile::Base(ServedKey(kSkillMotionFile))
          .RowWithId(kPresentationIdCell, id);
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
      const std::vector<std::string> motion = DatabaseFile::Cells(skill.motion);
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
    for (const std::string &row :
         DatabaseFile::Base(ServedKey(kSkillMotionFile))) {
      const std::vector<std::string> cells = DatabaseFile::Cells(row);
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
    std::string file = line.File(effId);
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

std::optional<SkillCopy> GameTables::CopySkill(u32 id) {
  std::vector<std::string> cells;
  std::vector<std::string> motion;
  std::vector<std::string> effect;
  std::vector<std::string> sound;
  SkillCopy copy;
  std::string name;
  std::string desc;
  std::optional<MemberScripts> lines;

  const std::optional<FoundRow> stock =
      DatabaseFile::Base(ServedKey(kSkillTableFile))
          .RowWithId(Cell(SkillColumn::kId), id);
  if (stock && stock->cells.size() >= kSkillColumnCount) {
    copy.stock = true;
    cells = stock->cells;
    const auto presentation = [id](std::string_view file) {
      const std::optional<FoundRow> found =
          DatabaseFile::Base(ServedKey(file))
              .RowWithId(kPresentationIdCell, id);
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
        cells = DatabaseFile::Cells(skill.table);
        motion = DatabaseFile::Cells(skill.motion);
        effect = DatabaseFile::Cells(skill.effect);
        sound = DatabaseFile::Cells(skill.sound);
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

} // namespace bd::engine
