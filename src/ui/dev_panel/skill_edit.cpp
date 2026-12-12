/**
 * @file    ui/dev_panel/skill_edit.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "ui/dev_panel/skill_edit.h"

#include <algorithm>
#include <array>
#include <format>
#include <span>
#include <utility>

#include "core/parse.h"

namespace bd::ui {

namespace {

using engine::EffectCell;
using engine::EffectDefinition;
using engine::EnumEntry;
using engine::EnumSet;
using engine::FieldType;
using engine::GameTables;
using engine::LuaField;
using engine::LuaMods;
using engine::SkillCapture;
using engine::SkillDefinition;

const LuaField &FieldNamed(std::span<const LuaField> fields,
                           std::string_view name) {
  for (const LuaField &field : fields)
    if (field.name == name)
      return field;
  return fields.front();
}

i64 FallbackNumber(const LuaField &field) {
  if (field.fallback.empty())
    return 0;
  if (const std::optional<i64> value = ParseNumber<i64>(field.fallback))
    return *value;
  if (!field.set)
    return 0;
  const EnumEntry *entry = field.set->Named(field.fallback);
  return entry ? static_cast<i64>(entry->value) : 0;
}

// The members of the form and of the definition each field of a skill is
// held in, found by the field's name.
struct SkillNumber {
  std::string_view name;
  i64 SkillEdit::*edit;
  u32 SkillDefinition::*definition;
};

struct SkillWords {
  std::string_view name;
  std::string SkillEdit::*edit;
  std::string SkillDefinition::*definition;
};

constexpr std::array<SkillNumber, 12> kSkillNumbers{{
    {"id", &SkillEdit::id, &SkillDefinition::id},
    {"command", &SkillEdit::command, &SkillDefinition::command},
    {"usable", &SkillEdit::usable, &SkillDefinition::usable},
    {"target_side", &SkillEdit::targetSide, &SkillDefinition::targetSide},
    {"target_shape", &SkillEdit::targetShape, &SkillDefinition::targetShape},
    {"reach", &SkillEdit::reach, &SkillDefinition::reach},
    {"mp", &SkillEdit::mp, &SkillDefinition::mp},
    {"charge_time", &SkillEdit::chargeTime, &SkillDefinition::chargeTime},
    {"charge", &SkillEdit::charge, &SkillDefinition::charge},
    {"charge_area", &SkillEdit::chargeArea, &SkillDefinition::chargeArea},
    {"area_mode", &SkillEdit::areaMode, &SkillDefinition::areaMode},
    {"flags", &SkillEdit::flags, &SkillDefinition::flags},
}};

constexpr std::array<SkillWords, 2> kSkillWords{{
    {"name", &SkillEdit::name, &SkillDefinition::name},
    {"description", &SkillEdit::desc, &SkillDefinition::desc},
}};

constexpr std::array<std::pair<std::string_view, std::optional<i64> SkillEdit::*>,
                     4>
    kPresentationNumbers{{
        {"script_of", &SkillEdit::scriptOf},
        {"eff_id", &SkillEdit::effId},
        {"charge_id", &SkillEdit::chargeId},
        {"reflect_id", &SkillEdit::reflectId},
    }};

constexpr std::array<std::pair<std::string_view, std::string SkillEdit::*>, 2>
    kPresentationWords{{
        {"charge_sub", &SkillEdit::chargeSub},
        {"reflect_sub", &SkillEdit::reflectSub},
    }};

constexpr std::array<std::pair<std::string_view, i64 EffectEdit::*>, 21>
    kEffectNumbers{{
        {"id", &EffectEdit::id},
        {"type", &EffectEdit::type},
        {"status", &EffectEdit::status},
        {"state", &EffectEdit::state},
        {"param", &EffectEdit::param},
        {"timed", &EffectEdit::param},
        {"flag", &EffectEdit::param},
        {"removes", &EffectEdit::param},
        {"swap", &EffectEdit::param},
        {"removal", &EffectEdit::param},
        {"row", &EffectEdit::param},
        {"counter", &EffectEdit::param},
        {"class", &EffectEdit::param},
        {"race", &EffectEdit::param},
        {"family", &EffectEdit::value},
        {"attack_kind", &EffectEdit::attackKind},
        {"value", &EffectEdit::value},
        {"duration", &EffectEdit::duration},
        {"rate", &EffectEdit::rate},
        {"mode", &EffectEdit::mode},
        {"attributes", &EffectEdit::attributes},
    }};

template <typename Member, size_t N>
Member MemberNamed(
    const std::array<std::pair<std::string_view, Member>, N> &members,
    std::string_view name) {
  for (const auto &[key, member] : members)
    if (key == name)
      return member;
  return nullptr;
}

template <typename Entry, size_t N>
const Entry *EntryNamed(const std::array<Entry, N> &entries,
                        std::string_view name) {
  for (const Entry &entry : entries)
    if (entry.name == name)
      return &entry;
  return nullptr;
}

std::string PresentationKey(std::string_view key) {
  return std::format("presentation.{}", key);
}

constexpr std::array<std::string_view, 4> kSwingScripts{"sk01", "sk02", "sk03",
                                                        "sk04"};

// ---------------------------------------------------------------------------
// The Lua text the panel writes for the form.

std::string Quote(std::string_view text) {
  std::string out = "\"";
  for (const char c : text) {
    if (c == '\\' || c == '"')
      out += '\\';
    if (c == '\n')
      out += "\\n";
    else if (c != '\r')
      out += c;
  }
  out += '"';
  return out;
}

std::string EnumText(const EnumSet &set, i64 value) {
  const std::string name = MemberName(set, value);
  if (name.empty())
    return std::to_string(value);
  return set.Constant(name);
}

std::string ScriptValueText(const engine::ScriptValue &value) {
  switch (value.type) {
  case engine::ScriptValueType::kWhole:
    return std::to_string(value.whole);
  case engine::ScriptValueType::kNumber:
    return std::format("{}", value.number);
  case engine::ScriptValueType::kText:
    return Quote(value.text);
  case engine::ScriptValueType::kMember:
    for (const EnumSet *set : LuaMods::EnumSets())
      if (set->name == value.set)
        return set->Constant(value.text);
    return Quote(value.text);
  case engine::ScriptValueType::kList: {
    std::string out = "{";
    for (size_t i = 0; i < value.list.size(); ++i)
      out += (i ? ", " : "") + ScriptValueText(value.list[i]);
    return out + "}";
  }
  }
  return {};
}

std::string LinesText(const std::vector<engine::ScriptLine> &lines,
                      std::string_view indent) {
  std::string out = "{\n";
  for (const engine::ScriptLine &line : lines) {
    out += std::format("{}  {{", indent);
    for (size_t i = 0; i < line.size(); ++i)
      out += (i ? ", " : " ") + ScriptValueText(line[i]);
    out += " },\n";
  }
  return out + std::string(indent) + "}";
}

std::string ScriptsText(const engine::MemberScripts &scripts) {
  constexpr std::string_view kIndent = "    ";
  if (const auto every = scripts.find(engine::kScriptEveryMember);
      every != scripts.end())
    return LinesText(every->second, kIndent);
  std::string out = "{\n";
  for (const auto &[slot, lines] : scripts)
    out += std::format("{}  [{}] = {},\n", kIndent,
                       EnumText(engine::kCharaSet, slot),
                       LinesText(lines, "      "));
  return out + std::string(kIndent) + "}";
}

std::string MaskText(const EnumSet &set, i64 mask, bool wholeAllowed) {
  std::string out;
  i64 covered = 0;
  for (const EnumEntry &entry : set.entries) {
    if (entry.value == 0 || (mask & entry.value) != entry.value)
      continue;
    covered |= entry.value;
    out += out.empty() ? "" : ", ";
    out += set.Constant(entry.name);
  }
  if (covered != mask && wholeAllowed)
    return std::to_string(mask);
  return out.empty() ? std::string("{}") : "{ " + out + " }";
}

std::string NumberText(const LuaField &field, i64 value) {
  switch (field.type) {
  case FieldType::kMember:
    return EnumText(*field.set, value);
  case FieldType::kMembers:
    return MaskText(*field.set, value, field.wholeAllowed);
  default:
    return std::to_string(value);
  }
}

// Whether a new row's definition states a number: a field with a fallback
// when the number differs from it, a field without one always.
bool Stated(const LuaField &field, i64 value) {
  return field.fallback.empty() || value != FallbackNumber(field);
}

bool AnyPresentation(const Given &given) {
  return std::any_of(given.begin(), given.end(), [](const std::string &key) {
    return key.starts_with("presentation.");
  });
}

// A presentation field as the form holds it, written for a new row only when
// held.
struct PresentationValue {
  bool held = false;
  std::string text;
};

PresentationValue PresentationOf(const SkillEdit &e, const LuaField &field) {
  switch (field.type) {
  case FieldType::kMember:
    if (e.lines)
      return {true, ScriptsText(*e.lines)};
    return {!e.script.empty(), field.set->Constant(e.script)};
  case FieldType::kList: {
    std::string cues;
    for (const std::string &cue : e.cues)
      cues += (cues.empty() ? "" : ", ") + Quote(cue);
    return {!e.cues.empty(), "{ " + cues + " }"};
  }
  case FieldType::kText:
    if (const auto member = MemberNamed(kPresentationWords, field.name))
      return {!(e.*member).empty(), Quote(e.*member)};
    return {};
  default:
    if (const auto member = MemberNamed(kPresentationNumbers, field.name))
      return {(e.*member).has_value(),
              std::to_string((e.*member).value_or(0))};
    return {};
  }
}

} // namespace

std::string MemberName(const EnumSet &set, i64 value) {
  for (const EnumEntry &entry : set.entries)
    if (entry.value == value)
      return std::string(entry.name);
  return {};
}

const LuaField &EffectEdit::Field(std::string_view name) {
  return FieldNamed(GameTables::EffectFields(), name);
}

EffectEdit EffectEdit::New() {
  EffectEdit e;
  for (const auto &[name, member] : kEffectNumbers)
    e.*member = FallbackNumber(Field(name));
  return e;
}

EffectEdit EffectEdit::FromDefinition(const EffectDefinition &d) {
  EffectEdit e = New();
  if (d.id) {
    e.hasId = true;
    e.id = *d.id;
  }
  const auto read = [&d](EffectCell cell, i64 &into) {
    const u32 at = static_cast<u32>(cell);
    if (std::find(d.givenCells.begin(), d.givenCells.end(), at) !=
        d.givenCells.end())
      into = d.cells[at];
  };
  read(EffectCell::kType, e.type);
  const std::string typeName = e.TypeName();
  read(EffectCell::kParam, typeName == Field("status").withType  ? e.status
                           : typeName == Field("state").withType ? e.state
                                                                 : e.param);
  read(EffectCell::kValue, e.value);
  read(EffectCell::kDuration, e.duration);
  read(EffectCell::kRate, e.rate);
  read(EffectCell::kMode, e.mode);
  read(EffectCell::kAttributes, e.attributes);
  read(EffectCell::kAttackKind, e.attackKind);
  return e;
}

std::string EffectEdit::TypeName() const {
  return MemberName(engine::kEffectTypeSet, type);
}

const LuaField *EffectEdit::ParamField() const {
  return LuaMods::EffectParamField(static_cast<u32>(type));
}

bool EffectEdit::TakesFamily() const {
  const LuaField *paramField = ParamField();
  return paramField && paramField->name == Field("family").name;
}

bool EffectEdit::TakesAttackKind() const {
  return TypeName() == Field("state").withType &&
         (state == static_cast<i64>(engine::EffectState::kHPGainOnAttack) ||
          state == static_cast<i64>(engine::EffectState::kMPGainOnAttack));
}

bool EffectEdit::IsHPOrMP() const {
  const std::string name = TypeName();
  return name == "hp_change" || name == "mp_change";
}

std::string EffectEdit::Text() const {
  const EffectEdit &e = *this;
  if (!e.inlineRow)
    return std::to_string(e.ref);
  const LuaField *paramField = e.ParamField();
  const bool family = e.TakesFamily();
  std::string out;
  for (const LuaField &field : GameTables::EffectFields()) {
    const auto member = MemberNamed(kEffectNumbers, field.name);
    if (!member || (field.name == "id" && !e.hasId))
      continue;
    const i64 value = e.*member;
    const bool timed = field.name == "timed";
    bool stated = false;
    if (field.name == "attack_kind")
      stated = e.TakesAttackKind();
    else if (timed)
      stated = paramField == &field && value != 0;
    else if (!field.withType.empty() || field.name == "param")
      stated = paramField == &field;
    else if (field.name == "value")
      stated = !family && Stated(field, value);
    else if (field.name == "attributes")
      stated = e.IsHPOrMP() && Stated(field, value);
    else if (field.name == "duration")
      stated = !e.TakesAttackKind() && Stated(field, value);
    else
      stated = Stated(field, value);
    const std::string text =
        timed ? std::string("true") : NumberText(field, value);
    if (stated)
      out += std::format("{}{} = {}", out.empty() ? "" : ", ", field.name,
                         text);
  }
  return "{ " + out + " }";
}

const LuaField &SkillEdit::Field(std::string_view name) {
  return FieldNamed(GameTables::SkillFields(), name);
}

std::string SkillEdit::RowKey(u32 fileNumber) {
  return std::format("skill_{}", fileNumber);
}

SkillEdit SkillEdit::Default() {
  SkillEdit e;
  for (const SkillNumber &number : kSkillNumbers)
    e.*number.edit = FallbackNumber(Field(number.name));
  return e;
}

SkillEdit SkillEdit::FromDefinition(const SkillDefinition &d) {
  SkillEdit e = Default();
  for (const SkillNumber &number : kSkillNumbers)
    e.*number.edit = d.*number.definition;
  for (const SkillWords &words : kSkillWords)
    e.*words.edit = d.*words.definition;
  for (const u32 effect : d.effects) {
    EffectEdit ref;
    ref.inlineRow = false;
    ref.ref = effect;
    e.effects.push_back(ref);
  }
  const engine::SkillPresentation &p = d.presentation;
  e.script = p.script;
  e.lines = p.lines;
  if (p.given.contains("script_of"))
    e.scriptOf = p.scriptOf;
  if (p.given.contains("eff_id") && p.effId)
    e.effId = *p.effId;
  if (p.given.contains("charge_id") && p.chargeId)
    e.chargeId = *p.chargeId;
  if (p.given.contains("charge_sub"))
    e.chargeSub = p.chargeSub;
  if (p.given.contains("reflect_id"))
    e.reflectId = p.reflectId;
  if (p.given.contains("reflect_sub"))
    e.reflectSub = p.reflectSub;
  e.cues = p.cues;
  return e;
}

SkillEdit SkillEdit::FromCapture(const SkillCapture &capture) {
  const SkillDefinition &d = *capture.definition;
  SkillEdit e = FromDefinition(d);
  for (const auto &[position, effect] : capture.inlineEffects)
    if (position < e.effects.size())
      e.effects[position] = EffectEdit::FromDefinition(effect);
  for (const std::string &name : d.given)
    if (name != Field("presentation").name)
      e.given.insert(name);
  for (const std::string &name : d.presentation.given)
    e.given.insert(PresentationKey(name));
  return e;
}

bool SkillEdit::HasSwingScript() const {
  return std::find(kSwingScripts.begin(), kSwingScripts.end(), script) !=
         kSwingScripts.end();
}

size_t SkillEdit::ScriptLineCount() const {
  size_t count = 0;
  if (lines)
    for (const auto &[slot, slotLines] : *lines)
      count += slotLines.size();
  return count;
}

std::string SkillEdit::EffectListKey() const {
  if (scriptOf)
    return std::format("script_of:{}", *scriptOf);
  if (lines || script.empty())
    return {};
  return id > 0 ? std::format("script:{}:{}", script, id)
                : "script:" + script;
}

Given SkillEdit::UpdateFields(const SkillEdit &base, const Given &kept) const {
  const SkillEdit &cur = *this;
  Given out;
  const auto mark = [&](std::string_view key, bool differs) {
    if (differs || kept.contains(key))
      out.insert(std::string(key));
  };
  mark("name", cur.name != base.name);
  mark("description", cur.desc != base.desc);
  mark("command", cur.command != base.command);
  mark("usable", cur.usable != base.usable);
  mark("target_side", cur.targetSide != base.targetSide);
  mark("target_shape", cur.targetShape != base.targetShape);
  mark("reach", cur.reach != base.reach);
  mark("mp", cur.mp != base.mp);
  mark("charge_time", cur.chargeTime != base.chargeTime);
  mark("charge", cur.charge != base.charge);
  mark("charge_area", cur.chargeArea != base.chargeArea);
  mark("area_mode", cur.areaMode != base.areaMode);
  mark("flags", cur.flags != base.flags);
  mark("effects", cur.effects != base.effects);
  mark("presentation.script",
       cur.script != base.script || cur.lines != base.lines);
  mark("presentation.script_of", cur.scriptOf != base.scriptOf);
  mark("presentation.eff_id", cur.effId != base.effId);
  mark("presentation.charge_id", cur.chargeId != base.chargeId);
  mark("presentation.charge_sub", cur.chargeSub != base.chargeSub);
  mark("presentation.reflect_id", cur.reflectId != base.reflectId);
  mark("presentation.reflect_sub", cur.reflectSub != base.reflectSub);
  mark("presentation.se", cur.cues != base.cues);
  return out;
}

void SkillEdit::Overlay(const SkillEdit &file) {
  SkillEdit &cur = *this;
  const auto has = [&file](std::string_view key) {
    return file.given.contains(key);
  };
  if (has("name"))
    cur.name = file.name;
  if (has("description"))
    cur.desc = file.desc;
  if (has("command"))
    cur.command = file.command;
  if (has("usable"))
    cur.usable = file.usable;
  if (has("target_side"))
    cur.targetSide = file.targetSide;
  if (has("target_shape"))
    cur.targetShape = file.targetShape;
  if (has("reach"))
    cur.reach = file.reach;
  if (has("mp"))
    cur.mp = file.mp;
  if (has("charge_time"))
    cur.chargeTime = file.chargeTime;
  if (has("charge"))
    cur.charge = file.charge;
  if (has("charge_area"))
    cur.chargeArea = file.chargeArea;
  if (has("area_mode"))
    cur.areaMode = file.areaMode;
  if (has("flags"))
    cur.flags = file.flags;
  if (has("effects"))
    cur.effects = file.effects;
  if (has("presentation.script")) {
    cur.script = file.script;
    cur.lines = file.lines;
  }
  if (has("presentation.script_of"))
    cur.scriptOf = file.scriptOf;
  if (has("presentation.eff_id"))
    cur.effId = file.effId;
  if (has("presentation.charge_id"))
    cur.chargeId = file.chargeId;
  if (has("presentation.charge_sub"))
    cur.chargeSub = file.chargeSub;
  if (has("presentation.reflect_id"))
    cur.reflectId = file.reflectId;
  if (has("presentation.reflect_sub"))
    cur.reflectSub = file.reflectSub;
  if (has("presentation.se"))
    cur.cues = file.cues;
}

std::string SkillEdit::Text(const Given &carried, bool update,
                            u32 fileNumber) const {
  const SkillEdit &e = *this;
  std::string out = std::string(LuaMods::SkillCall()) + "{\n";
  const auto line = [&out](std::string_view key, const std::string &value) {
    out += std::format("  {} = {},\n", key, value);
  };
  for (const LuaField &field : GameTables::SkillFields()) {
    const bool stated = carried.contains(field.name);
    if (field.name == "key") {
      if (!update)
        line(field.name, Quote(RowKey(fileNumber)));
      continue;
    }
    if (field.name == "id" && !update)
      continue;
    switch (field.type) {
    case FieldType::kBlock:
      if (update && !AnyPresentation(carried))
        break;
      out += std::format("  {} = {{\n", field.name);
      for (const LuaField &inner : field.fields()) {
        const PresentationValue value = PresentationOf(e, inner);
        if (update ? carried.contains(PresentationKey(inner.name))
                   : value.held)
          out += std::format("    {} = {},\n", inner.name, value.text);
      }
      out += "  },\n";
      break;
    case FieldType::kList:
      if (update ? !stated : e.effects.empty())
        break;
      out += std::format("  {} = {{\n", field.name);
      for (const EffectEdit &effect : e.effects)
        out += "    " + effect.Text() + ",\n";
      out += "  },\n";
      break;
    case FieldType::kText:
      if (const SkillWords *words = EntryNamed(kSkillWords, field.name)) {
        const std::string &text = e.*words->edit;
        if (update ? stated : field.required || !text.empty())
          line(field.name, Quote(text));
      }
      break;
    default:
      // id names the row, so an update writes it too.
      if (const SkillNumber *number = EntryNamed(kSkillNumbers, field.name)) {
        const i64 value = e.*number->edit;
        if (update ? stated || number->edit == &SkillEdit::id
                   : Stated(field, value))
          line(field.name, NumberText(field, value));
      }
      break;
    }
  }
  return out + "}\n";
}

} // namespace bd::ui
