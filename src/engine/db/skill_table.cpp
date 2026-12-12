/**
 * @file    engine/db/skill_table.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 * @license   BSD 3-Clause License
 */
#include "engine/db/game_tables.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <format>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/guest_global.h"
#include "core/logging.h"
#include "core/memory_helpers.h"
#include "engine/chara/chara.h"
#include "engine/db/database_file.h"
#include "vfs/vfs.h"

namespace bd::engine {

namespace {

constexpr std::string_view kScriptGuard = "gs01c";
constexpr std::string_view kScriptPlate = "pl01c";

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

bool IsSubLetter(std::string_view text) {
  return text.size() == 1 && std::islower(static_cast<unsigned char>(text[0]));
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

} // namespace

std::string SkillDefinition::Signature(const std::string &effects) const {
  const SkillPresentation &p = presentation;
  std::string out;
  for (const std::string &field : given)
    out += field + ',';
  out +=
      std::format("|{}|{}|{}|{}|{}|{}|{}|{}|{}|{}|{}|{}|{}|{}|{}|", name, desc,
                  command, subtype, usable, targetSide, targetShape, reach,
                  flags, mp, chargeTime, charge, chargeArea, areaMode, effects);
  for (const std::string &key : p.given)
    out += key + ',';
  out += std::format("|{}|{}|{}|{}|{}|{}|", p.script, p.effId.value_or(0),
                     p.chargeId.value_or(0), p.chargeSub, p.reflectId,
                     p.reflectSub);
  for (const std::string &cue : p.cues)
    out += cue + ',';
  return out;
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
    return SkillRefusal(
        "id", std::format("skill id {} is outside 1 to {}", id, kSkillIdMax));
  if (id >= kBuiltinSkillFirst && id <= kBuiltinSkillLast)
    return SkillRefusal("id",
                        std::format("skill id {} is one of the built-in rows "
                                    "{} to {}",
                                    id, kBuiltinSkillFirst, kBuiltinSkillLast));
  if (SkillIsStock(id))
    return UpdateSkill(owner, d, commit, pendingEffects);
  for (const auto &[other, skills] : addedSkills_) {
    if (other == owner)
      continue;
    for (const AddedSkill &skill : skills)
      if (skill.id == id)
        return SkillRefusal(
            "id", std::format("skill id {} is already added by the mod "
                              "'{}'",
                              id, other));
  }
  if (d.command == static_cast<u32>(SkillCommand::kSpell))
    return SkillRefusal("command", "spell techniques are not supported yet");

  const DatabaseFile table = DatabaseFile::Base(ServedKey(kSkillTableFile));
  if (table.empty())
    return SkillRefusal("id", "the skill table file could not be read");

  if (d.name.empty())
    return SkillRefusal("name", std::format("skill {} needs a name", id));
  if (d.name.find_first_of(kTextBreakers) != std::string::npos ||
      d.desc.find_first_of(kTextBreakers) != std::string::npos)
    return SkillRefusal(
        d.name.find_first_of(kTextBreakers) != std::string::npos
            ? "name"
            : "description",
        std::format("the name and description of skill {} cannot "
                    "hold a tab, a double quote or a line break",
                    id));

  if (d.effects.size() > kSkillEffectMax)
    return SkillRefusal("effects",
                        std::format("a skill takes at most {} effects, not {}",
                                    kSkillEffectMax, d.effects.size()));
  if (!d.effects.empty() && ServedEffects().empty())
    return SkillRefusal("effects", "the effect table file could not be read");
  std::string effects;
  if (const std::optional<u32> unknown =
          UnknownEffect(d.effects, pendingEffects, false, effects))
    return SkillRefusal("effects",
                        std::format("effect {} is neither a row of the effect "
                                    "table nor one a mod defined",
                                    *unknown));

  const SkillPresentation &p = d.presentation;
  const bool hasScriptOf = p.given.contains("script_of");
  const std::string_view scriptField =
      hasScriptOf ? "presentation.script_of" : "presentation.script";
  std::string script = p.lines ? std::string(kWrittenScript) : p.script;
  if (p.lines && hasScriptOf)
    return SkillRefusal(scriptField, "'script' and 'script_of' of presentation "
                                     "cannot go together");
  if (!p.lines && script == kWrittenScript)
    return SkillRefusal(
        scriptField,
        std::format("script '{}' holds the scripts written in Lua, "
                    "give a list of lines in its place",
                    script));
  std::map<u32, std::vector<std::string>> scriptRows;
  std::vector<PresentationNeed> needs;
  if (p.lines) {
    if (const std::optional<std::string> shadowed = WrittenScriptShadowed())
      return SkillRefusal(scriptField, *shadowed);
    if (const std::optional<std::string> refused =
            WriteScripts(*p.lines, p.effId.value_or(0), scriptRows, needs))
      return SkillRefusal(scriptField, *refused);
  }
  if (hasScriptOf) {
    if (!SkillIsStock(p.scriptOf))
      return SkillRefusal(
          scriptField, std::format("script_of takes a stock skill, and {} is "
                                   "not one",
                                   p.scriptOf));
    script = StockScript(p.scriptOf);
    if (script.empty())
      return SkillRefusal(
          scriptField,
          std::format("stock skill {} plays no script", p.scriptOf));
  }
  if (!kScriptLabelSet.Named(script))
    return SkillRefusal(scriptField,
                        std::format("script '{}' is not a member of {}", script,
                                    kScriptLabelSet.Prefix()));
  if (!p.lines)
    if (const std::optional<std::string> missing = MissingSection(script))
      return SkillRefusal(scriptField, *missing);
  const bool posesOwner = script == kScriptGuard || script == kScriptPlate;
  const u32 effId = p.effId.value_or(0);
  u32 chargeId = kPresentationChargeDefault;
  if (p.chargeId)
    chargeId = *p.chargeId;
  else if (posesOwner && p.effId)
    chargeId = effId;
  if (chargeId == 0)
    return SkillRefusal("presentation.charge_id", "charge_id cannot be 0");
  if (!IsSubLetter(p.chargeSub))
    return SkillRefusal("presentation.charge_sub",
                        "charge_sub is one lower case letter");
  if (!p.reflectSub.empty() && !IsSubLetter(p.reflectSub))
    return SkillRefusal("presentation.reflect_sub",
                        "reflect_sub is one lower case letter or empty");
  if (p.cues.size() > kPresentationCueMax)
    return SkillRefusal(
        "presentation.se",
        std::format("se takes at most {} cues", kPresentationCueMax));
  for (const std::string &cue : p.cues)
    if (!IsWord(cue))
      return SkillRefusal("presentation.se",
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
      return SkillRefusal("presentation." + need.field, *missing);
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
  added.table = DatabaseFile::Joined(
      std::vector<std::string>(cells.begin(), cells.end()));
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

bool GameTables::SkillIsStock(u32 id) {
  for (const std::vector<std::string> &cells :
       DatabaseFile::Base(ServedKey(kSkillTableFile)).RowCells()) {
    if (cells.size() >= kSkillColumnCount &&
        Number(cells[Cell(SkillColumn::kId)]) == id)
      return true;
  }
  return false;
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
    return SkillRefusal(
        "id", std::format("skill {} is a stock row, give the fields to "
                          "change",
                          id));
  if (has("name") && d.name.empty())
    return SkillRefusal(
        "name", std::format("the name of skill {} cannot be empty", id));
  if (d.name.find_first_of(kTextBreakers) != std::string::npos ||
      d.desc.find_first_of(kTextBreakers) != std::string::npos)
    return SkillRefusal(
        d.name.find_first_of(kTextBreakers) != std::string::npos
            ? "name"
            : "description",
        std::format("the name and description of skill {} cannot "
                    "hold a tab, a double quote or a line break",
                    id));
  if (has("command") && d.command == static_cast<u32>(SkillCommand::kSpell))
    return SkillRefusal("command", "spell techniques are not supported yet");

  const std::optional<FoundRow> stock =
      DatabaseFile::Base(ServedKey(kSkillTableFile))
          .RowWithId(Cell(SkillColumn::kId), id);
  if (!stock || stock->cells.size() < kSkillColumnCount)
    return SkillRefusal("id", "the skill table file could not be read");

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
      return SkillRefusal(
          "subtype", std::format("skill {} has {}, and the engine replaces the "
                                 "subtype of that command",
                                 id, commandText));
    if (d.subtype > rule.high)
      return SkillRefusal(
          "subtype", std::format("skill {} has {}, which takes subtype 0 to "
                                 "{}, not {}",
                                 id, commandText, rule.high, d.subtype));
  }

  std::string effects;
  if (has("effects")) {
    const std::optional<u32> fileType =
        Number(stock->cells[Cell(SkillColumn::kFileType)]);
    if (fileType == kFileTypeAddEnemies || fileType == kFileTypeReviveFallen ||
        fileType == kFileTypeSwapOutEnemies)
      return SkillRefusal(
          "effects", std::format("skill {} takes its list from column 18 of "
                                 "the skill table, not from effects",
                                 id));
    if (d.effects.size() > kSkillEffectMax)
      return SkillRefusal(
          "effects", std::format("a skill takes at most {} effects, not {}",
                                 kSkillEffectMax, d.effects.size()));
    if (!d.effects.empty() && ServedEffects().empty())
      return SkillRefusal("effects", "the effect table file could not be read");
    if (const std::optional<u32> unknown =
            UnknownEffect(d.effects, pendingEffects, false, effects))
      return SkillRefusal(
          "effects", std::format("effect {} is neither a row of the effect "
                                 "table nor one a mod defined",
                                 *unknown));
  }

  if (has("presentation")) {
    const SkillPresentation &p = d.presentation;
    const auto given = [&p](std::string_view key) {
      return p.given.contains(key);
    };
    if (p.given.empty())
      return SkillRefusal("presentation",
                          "presentation of an update gives at least one key");
    if (given("script_of"))
      return SkillRefusal(
          "presentation.script_of",
          std::format("script_of goes with a new skill, and {} is "
                      "a stock skill",
                      id));
    if (p.lines)
      return SkillRefusal("presentation.script",
                          std::format("a script written in Lua goes with a new "
                                      "skill, and {} is a stock skill",
                                      id));
    const auto stockRow = [id](std::string_view file) {
      const std::optional<FoundRow> found =
          DatabaseFile::Base(ServedKey(file))
              .RowWithId(kPresentationIdCell, id);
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
        return SkillRefusal("presentation.script",
                            std::format("script '{}' is not a member of {}",
                                        script, kScriptLabelSet.Prefix()));
      if (script == kWrittenScript)
        return SkillRefusal(
            "presentation.script",
            std::format("script '{}' holds the scripts written in "
                        "Lua, which go with a new skill",
                        script));
      if (const std::optional<std::string> missing = MissingSection(script))
        return SkillRefusal("presentation.script", *missing);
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
        return SkillRefusal("presentation.charge_id", "charge_id cannot be 0");
      if (!IsSubLetter(sub))
        return SkillRefusal("presentation.charge_sub",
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
        return SkillRefusal("presentation.reflect_sub",
                            "reflect_sub is one lower case letter or empty");
      if (reflectId)
        needs.push_back({"reflect_id", EffectFile(reflectId, sub), false});
    }
    if (given("se")) {
      if (p.cues.size() > kPresentationCueMax)
        return SkillRefusal(
            "presentation.se",
            std::format("se takes at most {} cues", kPresentationCueMax));
      for (const std::string &cue : p.cues) {
        if (!IsWord(cue))
          return SkillRefusal("presentation.se",
                              std::format("'{}' is not a cue name", cue));
        needs.push_back({"se", cue, true});
      }
    }
    for (const PresentationNeed &need : needs) {
      bool known = true;
      if (const std::optional<std::string> missing = MissingNeed(need, known))
        return SkillRefusal("presentation." + need.field, *missing);
      if (!known)
        return SkillRefusal("presentation.se",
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
  updated.signature = d.Signature(effects);

  if (const UpdatedSkill *stored =
          StoreUpdate(updatedSkills_, owner, std::move(updated)))
    LogUpdate(updatedSkills_, owner, *stored, "skill",
              TableBuilt() ? "the skill table" : "");
  return std::nullopt;
}

std::vector<u32> GameTables::AddedSkillIds() const {
  std::set<u32> ids;
  for (const auto &[owner, skills] : addedSkills_)
    for (const AddedSkill &skill : skills)
      ids.insert(skill.id);
  return {ids.begin(), ids.end()};
}

bool GameTables::SkillDefined(u32 id) {
  if (id >= kBuiltinSkillFirst && id <= kBuiltinSkillLast)
    return true;
  for (const auto &[owner, skills] : addedSkills_)
    for (const AddedSkill &skill : skills)
      if (skill.id == id)
        return true;
  for (const std::vector<std::string> &cells :
       DatabaseFile::Base(ServedKey(kSkillTableFile)).RowCells()) {
    if (cells.size() >= kSkillColumnCount &&
        Number(cells[Cell(SkillColumn::kId)]) == id)
      return true;
  }
  return false;
}

bool GameTables::Holds(const AddedSkill &skill) const {
  const auto *row = mem::try_at<const SKILL__TABLE>(SkillRecord(skill.id));
  if (!row)
    return false;
  const std::vector<std::string> cells = DatabaseFile::Cells(skill.table);
  const PHENOME__TABLE &phenome = row->phenome;
  return cells[Cell(SkillColumn::kMP)] ==
             std::to_string(static_cast<i32>(row->mp)) &&
         MirrorCollection::WideText(phenome.name, kTextCap)
                 .value_or(std::string()) == skill.name &&
         MirrorCollection::WideText(phenome.desc, kTextCap)
                 .value_or(std::string()) == skill.desc;
}

} // namespace bd::engine
