/**
 * @file    ui/dev_panel.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "ui/dev_panel.h"

#include <algorithm>
#include <array>
#include <format>
#include <functional>
#include <map>
#include <optional>
#include <set>

#include <imgui.h>
#include <rex/string/text.h>
#include <rex/ui/style.h>
#include <rex/module.h>
#include <rex/ui/ui_system.h>

#include "core/cvar_table.h"
#include "core/parse.h"
#include "engine/engine.h"
#include "platform/platform.h"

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
using engine::PanelIssue;
using engine::PanelOutcome;
using engine::PanelSnapshot;
using engine::SkillCapture;
using engine::SkillCopy;
using engine::SkillDefinition;

constexpr float kTextScale = 1.4f;
constexpr float kWindowFraction = 0.8f;
constexpr float kListFraction = 0.4f;
constexpr float kIdColumnWidth = 90.0f;
constexpr float kNameColumnWidth = 170.0f;
constexpr float kLabelWidth = 190.0f;
constexpr float kControlWidth = 280.0f;
constexpr float kNumberWidth = 150.0f;
constexpr float kLetterWidth = 70.0f;
constexpr u32 kFirstFileNumber = 1;
constexpr u32 kLuaLines = 8;
constexpr size_t kTextCapacity = 512;
constexpr size_t kFilterCapacity = 64;

constexpr u32 kColumnId = 0;
constexpr u32 kColumnName = 1;

constexpr std::string_view kSkillTab = "skill";
constexpr std::string_view kEffectTab = "effect";

const ImVec4 kIssueColor(1.0f, 0.45f, 0.40f, 1.0f);

void DrawEntry(const engine::MirrorEntry &entry) {
  ImGui::TableNextRow();
  ImGui::TableNextColumn();
  if (entry.items.empty()) {
    ImGui::TreeNodeEx(entry.name.c_str(),
                      ImGuiTreeNodeFlags_Leaf |
                          ImGuiTreeNodeFlags_NoTreePushOnOpen |
                          ImGuiTreeNodeFlags_SpanFullWidth);
    ImGui::TableNextColumn();
    ImGui::TextWrapped("%s", entry.value.c_str());
    return;
  }
  const bool expanded =
      ImGui::TreeNodeEx(entry.name.c_str(), ImGuiTreeNodeFlags_SpanFullWidth);
  ImGui::TableNextColumn();
  ImGui::TextUnformatted(entry.value.c_str());
  if (!expanded)
    return;
  for (const engine::MirrorEntry &item : entry.items)
    DrawEntry(item);
  ImGui::TreePop();
}

// ---------------------------------------------------------------------------
// The form: the values of one db.skill:Add definition.

using Given = std::set<std::string, std::less<>>;

struct EffectEdit {
  bool inlineRow = true;
  i64 ref = 0;
  bool hasId = false;
  i64 id = 0;
  i64 type = 0;
  i64 status = 0;
  i64 state = 0;
  i64 param = 0;
  i64 value = 0;
  i64 duration = 0;
  i64 rate = 0;
  i64 mode = 0;
  i64 attributes = 0;
  i64 attackKind = 0;

  bool operator==(const EffectEdit &) const = default;
};

struct SkillEdit {
  i64 id = 0;
  std::string name;
  std::string desc;
  i64 command = 0;
  i64 usable = 0;
  i64 targetSide = 0;
  i64 targetShape = 0;
  i64 reach = 0;
  i64 mp = 0;
  i64 chargeTime = 0;
  i64 charge = 0;
  i64 chargeArea = 0;
  i64 areaMode = 0;
  i64 flags = 0;
  std::vector<EffectEdit> effects;
  std::string script;
  std::optional<engine::MemberScripts> lines;
  std::optional<i64> scriptOf;
  std::optional<i64> effId;
  std::optional<i64> chargeId;
  std::string chargeSub;
  std::optional<i64> reflectId;
  std::string reflectSub;
  std::vector<std::string> cues;
  Given given; // what a parsed file stated
};

const LuaField &FieldNamed(std::span<const LuaField> fields,
                           std::string_view name) {
  for (const LuaField &field : fields)
    if (field.name == name)
      return field;
  return fields.front();
}

const LuaField &SkillF(std::string_view name) {
  return FieldNamed(GameTables::SkillFields(), name);
}
const LuaField &EffectF(std::string_view name) {
  return FieldNamed(GameTables::EffectFields(), name);
}

std::string MemberName(const EnumSet &set, i64 value) {
  for (const EnumEntry &entry : set.entries)
    if (entry.value == value)
      return std::string(entry.name);
  return {};
}

std::optional<i64> MemberValue(const EnumSet &set, std::string_view name) {
  for (const EnumEntry &entry : set.entries)
    if (entry.name == name)
      return static_cast<i64>(entry.value);
  return std::nullopt;
}

i64 FallbackNumber(const LuaField &field) {
  if (field.fallback.empty())
    return 0;
  if (const std::optional<i64> value = ParseNumber<i64>(field.fallback))
    return *value;
  return field.set ? MemberValue(*field.set, field.fallback).value_or(0) : 0;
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

EffectEdit NewEffect() {
  EffectEdit e;
  for (const auto &[name, member] : kEffectNumbers)
    e.*member = FallbackNumber(EffectF(name));
  return e;
}

SkillEdit DefaultEdit() {
  SkillEdit e;
  for (const SkillNumber &number : kSkillNumbers)
    e.*number.edit = FallbackNumber(SkillF(number.name));
  return e;
}

bool IsHPOrMP(i64 type) {
  const std::string name = MemberName(engine::kEffectTypeSet, type);
  return name == "hp_change" || name == "mp_change";
}

std::string PresentationKey(std::string_view key) {
  return std::format("presentation.{}", key);
}

constexpr std::array<std::string_view, 4> kSwingScripts{"sk01", "sk02", "sk03",
                                                        "sk04"};

bool IsSwingScript(std::string_view script) {
  return std::find(kSwingScripts.begin(), kSwingScripts.end(), script) !=
         kSwingScripts.end();
}

std::string EffectListKey(const SkillEdit &e) {
  if (e.scriptOf)
    return std::format("script_of:{}", *e.scriptOf);
  if (e.lines || e.script.empty())
    return {};
  return e.id > 0 ? std::format("script:{}:{}", e.script, e.id)
                  : "script:" + e.script;
}

SkillEdit FromDefinition(const SkillDefinition &d) {
  SkillEdit e = DefaultEdit();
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

SkillEdit FromCopy(const SkillCopy &copy) {
  return FromDefinition(copy.definition);
}

EffectEdit FromEffect(const EffectDefinition &d) {
  EffectEdit e = NewEffect();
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
  const std::string typeName = MemberName(engine::kEffectTypeSet, e.type);
  read(EffectCell::kParam, typeName == EffectF("status").withType  ? e.status
                           : typeName == EffectF("state").withType ? e.state
                                                                   : e.param);
  read(EffectCell::kValue, e.value);
  read(EffectCell::kDuration, e.duration);
  read(EffectCell::kRate, e.rate);
  read(EffectCell::kMode, e.mode);
  read(EffectCell::kAttributes, e.attributes);
  read(EffectCell::kAttackKind, e.attackKind);
  return e;
}

bool TakesFamily(const LuaField *paramField) {
  return paramField && paramField->name == EffectF("family").name;
}

bool TakesAttackKind(const EffectEdit &e) {
  return MemberName(engine::kEffectTypeSet, e.type) ==
             EffectF("state").withType &&
         (e.state == static_cast<i64>(engine::EffectState::kHPGainOnAttack) ||
          e.state == static_cast<i64>(engine::EffectState::kMPGainOnAttack));
}

// The form of what a skill file defined, with the fields it stated in given.
SkillEdit FromCapture(const SkillCapture &capture) {
  const SkillDefinition &d = *capture.definition;
  SkillEdit e = FromDefinition(d);
  for (const auto &[position, effect] : capture.inlineEffects)
    if (position < e.effects.size())
      e.effects[position] = FromEffect(effect);
  for (const std::string &name : d.given)
    if (name != SkillF("presentation").name)
      e.given.insert(name);
  for (const std::string &name : d.presentation.given)
    e.given.insert(PresentationKey(name));
  return e;
}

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

size_t ScriptLineCount(const engine::MemberScripts &scripts) {
  size_t count = 0;
  for (const auto &[slot, lines] : scripts)
    count += lines.size();
  return count;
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

std::string EffectText(const EffectEdit &e) {
  if (!e.inlineRow)
    return std::to_string(e.ref);
  const LuaField *paramField =
      LuaMods::EffectParamField(static_cast<u32>(e.type));
  const bool family = TakesFamily(paramField);
  std::string out;
  for (const LuaField &field : GameTables::EffectFields()) {
    const auto member = MemberNamed(kEffectNumbers, field.name);
    if (!member || (field.name == "id" && !e.hasId))
      continue;
    const i64 value = e.*member;
    const bool timed = field.name == "timed";
    bool stated = false;
    if (field.name == "attack_kind")
      stated = TakesAttackKind(e);
    else if (timed)
      stated = paramField == &field && value != 0;
    else if (!field.withType.empty() || field.name == "param")
      stated = paramField == &field;
    else if (field.name == "value")
      stated = !family && Stated(field, value);
    else if (field.name == "attributes")
      stated = IsHPOrMP(e.type) && Stated(field, value);
    else if (field.name == "duration")
      stated = !TakesAttackKind(e) && Stated(field, value);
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

// The fields of the definition a stock row's update carries: the ones that
// differ from the stock values, and the ones the file stated.
Given ComputeGiven(const SkillEdit &cur, const SkillEdit &base,
                   const Given &kept) {
  Given given;
  const auto mark = [&](std::string_view key, bool differs) {
    if (differs || kept.contains(key))
      given.insert(std::string(key));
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
  return given;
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

std::string RowKey(u32 fileNumber) {
  return std::format("skill_{}", fileNumber);
}

std::string SkillText(const SkillEdit &e, const Given &given, bool update,
                      u32 fileNumber) {
  std::string out = std::string(LuaMods::SkillCall()) + "{\n";
  const auto line = [&out](std::string_view key, const std::string &value) {
    out += std::format("  {} = {},\n", key, value);
  };
  for (const LuaField &field : GameTables::SkillFields()) {
    const bool stated = given.contains(field.name);
    if (field.name == "key") {
      if (!update)
        line(field.name, Quote(RowKey(fileNumber)));
      continue;
    }
    if (field.name == "id" && !update)
      continue;
    switch (field.type) {
    case FieldType::kBlock:
      if (update && !AnyPresentation(given))
        break;
      out += std::format("  {} = {{\n", field.name);
      for (const LuaField &inner : field.fields()) {
        const PresentationValue value = PresentationOf(e, inner);
        if (update ? given.contains(PresentationKey(inner.name)) : value.held)
          out += std::format("    {} = {},\n", inner.name, value.text);
      }
      out += "  },\n";
      break;
    case FieldType::kList:
      if (update ? !stated : e.effects.empty())
        break;
      out += std::format("  {} = {{\n", field.name);
      for (const EffectEdit &effect : e.effects)
        out += "    " + EffectText(effect) + ",\n";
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

// Puts the fields a file stated over the values of the row it updates.
void Overlay(SkillEdit &cur, const SkillEdit &file) {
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

// The issue, naming the panel's own mod when it says another mod added the id.
PanelIssue Named(PanelIssue issue) {
  if (issue.field == "id" &&
      issue.message.find("already added by the mod") != std::string::npos)
    issue.message +=
        std::format(" (this panel's mod is {})", LuaMods::kPanelFolder);
  return issue;
}

std::string IssueLine(const PanelIssue &issue) {
  return issue.field.empty() ? issue.message
                             : std::format("{}: {}", issue.field, issue.message);
}

// ---------------------------------------------------------------------------
// Widgets.

void Label(std::string_view text) {
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted(text.data(), text.data() + text.size());
  ImGui::SameLine(kLabelWidth);
}

void Hint(const std::string &text) {
  ImGui::SameLine();
  ImGui::TextDisabled("%s", text.c_str());
}

void ShowIssues(const std::vector<PanelIssue> &issues, std::string_view field) {
  for (const PanelIssue &issue : issues)
    if (issue.field == field) {
      ImGui::SameLine();
      ImGui::TextColored(kIssueColor, "%s", issue.message.c_str());
    }
}

bool WholeInput(const char *id, i64 &value, float width = kNumberWidth) {
  ImGui::SetNextItemWidth(width);
  return ImGui::InputScalar(id, ImGuiDataType_S64, &value);
}

bool TextInput(const char *id, std::string &value, float width) {
  std::array<char, kTextCapacity> buffer{};
  std::copy_n(value.begin(), std::min(value.size(), buffer.size() - 1),
              buffer.begin());
  ImGui::SetNextItemWidth(width);
  if (!ImGui::InputText(id, buffer.data(), buffer.size()))
    return false;
  value = buffer.data();
  return true;
}

std::string RangeHint(const LuaField &field) {
  std::string text = std::format("{} to {}", field.low, field.high);
  if (!field.fallback.empty())
    text += std::format(", default {}", field.fallback);
  return text;
}

bool MemberCombo(const char *id, i64 &value, const LuaField &field,
                 float width = kControlWidth) {
  std::string preview = MemberName(*field.set, value);
  if (preview.empty())
    preview = std::to_string(value);
  bool changed = false;
  ImGui::SetNextItemWidth(width);
  if (ImGui::BeginCombo(id, preview.c_str())) {
    for (const EnumEntry &entry : field.set->entries) {
      const std::string name(entry.name);
      if (ImGui::Selectable(name.c_str(), entry.value == value)) {
        value = entry.value;
        changed = true;
      }
    }
    for (const u32 number : field.numbers) {
      const std::string name = std::to_string(number);
      if (ImGui::Selectable(name.c_str(), number == value)) {
        value = number;
        changed = true;
      }
    }
    ImGui::EndCombo();
  }
  return changed;
}

bool MaskChecks(i64 &mask, const LuaField &field) {
  bool changed = false;
  const float right = ImGui::GetCursorScreenPos().x +
                      ImGui::GetContentRegionAvail().x;
  bool first = true;
  for (const EnumEntry &entry : field.set->entries) {
    const std::string name(entry.name);
    const float width = ImGui::CalcTextSize(name.c_str()).x +
                        ImGui::GetFrameHeight() +
                        ImGui::GetStyle().ItemInnerSpacing.x + 24.0f;
    if (!first &&
        ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + width <=
            right)
      ImGui::SameLine();
    first = false;
    bool on = (mask & entry.value) == entry.value;
    if (ImGui::Checkbox(name.c_str(), &on)) {
      mask = on ? (mask | entry.value)
                : (mask & ~static_cast<i64>(entry.value));
      changed = true;
    }
  }
  return changed;
}

const std::vector<u32> *Numbers(const PanelSnapshot &panel,
                                const std::string &key) {
  if (!panel.choices)
    return nullptr;
  const auto found = panel.choices->numbers.find(key);
  return found == panel.choices->numbers.end() ? nullptr : &found->second;
}

bool NumberPick(const char *id, std::optional<i64> &value,
                const std::vector<u32> *list, bool offerZero, float width) {
  bool changed = false;
  const std::string preview = value ? std::to_string(*value) : "-";
  ImGui::SetNextItemWidth(width);
  if (ImGui::BeginCombo(id, preview.c_str())) {
    if (ImGui::Selectable("-", !value.has_value())) {
      value.reset();
      changed = true;
    }
    if (offerZero && ImGui::Selectable("0", value == 0)) {
      value = 0;
      changed = true;
    }
    if (list)
      for (const u32 number : *list) {
        const std::string name = std::to_string(number);
        if (ImGui::Selectable(name.c_str(), value == static_cast<i64>(number))) {
          value = number;
          changed = true;
        }
      }
    ImGui::EndCombo();
  }
  return changed;
}

bool LetterPick(const char *id, std::string &letter) {
  bool changed = false;
  ImGui::SetNextItemWidth(kLetterWidth);
  if (ImGui::BeginCombo(id, letter.empty() ? "-" : letter.c_str())) {
    if (ImGui::Selectable("-", letter.empty())) {
      letter.clear();
      changed = true;
    }
    for (char c = 'a'; c <= 'z'; ++c) {
      const std::string name(1, c);
      if (ImGui::Selectable(name.c_str(), letter == name)) {
        letter = name;
        changed = true;
      }
    }
    ImGui::EndCombo();
  }
  return changed;
}

bool CuePick(const char *id, std::string &cue,
             const std::vector<std::string> &cues,
             std::array<char, kFilterCapacity> &filter) {
  bool changed = false;
  ImGui::SetNextItemWidth(kControlWidth);
  if (ImGui::BeginCombo(id, cue.empty() ? "-" : cue.c_str())) {
    ImGui::SetNextItemWidth(-1.0f);
    ImGui::InputTextWithHint("##cuefilter", "search", filter.data(),
                             filter.size());
    const std::string needle = rex::string::utf8_lower_ascii(filter.data());
    std::vector<size_t> shown;
    for (size_t i = 0; i < cues.size(); ++i)
      if (needle.empty() || cues[i].find(needle) != std::string::npos)
        shown.push_back(i);
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(shown.size()));
    while (clipper.Step())
      for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
        const std::string &name = cues[shown[static_cast<size_t>(row)]];
        if (ImGui::Selectable(name.c_str(), name == cue)) {
          cue = name;
          changed = true;
        }
      }
    clipper.End();
    ImGui::EndCombo();
  }
  return changed;
}

u64 FilesHash(const std::vector<engine::PanelFile> &files) {
  u64 hash = 14695981039346656037ull;
  for (const engine::PanelFile &file : files) {
    hash = (hash ^ file.id) * 1099511628211ull;
    hash = (hash ^ file.row) * 1099511628211ull;
    hash = (hash ^ std::hash<std::string>{}(file.text)) * 1099511628211ull;
  }
  return hash;
}

} // namespace

// ---------------------------------------------------------------------------
// The editor of the skill tab.

struct DevPanel::Editor {
  enum class Purpose : u8 { kSelect, kDuplicate };

  std::function<std::set<u32>()> usedIds;

  SkillEdit cur;
  SkillEdit base;
  SkillEdit fileEdit;
  Given kept;
  u32 fileNumber = 0;
  bool active = false;
  bool loading = false;
  bool unreadable = false;
  bool isNew = false;
  bool update = false;
  bool onDisk = false;
  bool locked = false;
  bool hasFile = false;
  bool justLoaded = false;
  bool confirmDelete = false;
  Purpose purpose = Purpose::kSelect;
  std::string fileText;
  std::vector<PanelIssue> fileIssues; // what reading the file found
  std::vector<std::string> notes;

  std::string loadedText;
  std::string text;
  Given given;
  std::vector<PanelIssue> issues;
  bool checked = false;
  bool noChange = false;

  u64 serial = 0;
  u64 copySerial = 0;
  u64 checkSerial = 0;
  std::string checkedText;
  bool checkSent = false;
  u64 job = 0;
  std::string jobText;
  u64 giveJob = 0;
  int giveMember = 0;
  bool deleting = false;
  std::map<std::string, int> askedAt;
  std::array<char, kFilterCapacity> cueFilter{};
  std::array<char, kFilterCapacity> effectFilter{};
  bool askedEffects = false;

  void Reset() {
    active = loading = unreadable = isNew = update = onDisk = locked = false;
    hasFile = justLoaded = confirmDelete = deleting = false;
    cur = base = fileEdit = SkillEdit();
    fileNumber = 0;
    kept.clear();
    notes.clear();
    fileIssues.clear();
    issues.clear();
    text.clear();
    loadedText.clear();
    checkedText.clear();
    checkSent = checked = noChange = false;
    job = giveJob = 0;
  }

  void Forget() {
    askedAt.clear();
    askedEffects = false;
  }

  void Ask(const PanelSnapshot &panel, const std::string &key) {
    const bool have = key == "cues"
                          ? panel.choices && !panel.choices->cues.empty()
                          : Numbers(panel, key) != nullptr;
    if (have)
      return;
    const int frame = ImGui::GetFrameCount();
    const auto [at, fresh] = askedAt.try_emplace(key, frame);
    if (!fresh && frame - at->second < 120)
      return;
    at->second = frame;
    LuaMods::Get().RequestPanelChoices(key);
  }

  void AskLists(const PanelSnapshot &panel) {
    for (const char *key : {"cues", "sub:a"})
      Ask(panel, key);
    if (askedEffects)
      return;
    askedEffects = true;
    LuaMods::Get().RequestBrowse(kEffectTab);
  }

  const engine::PanelFile *FileOf(const PanelSnapshot &panel, u32 id) const {
    for (const engine::PanelFile &file : panel.files)
      if (file.id == id)
        return &file;
    return nullptr;
  }

  i64 RowNow(const PanelSnapshot &panel) const {
    if (update)
      return cur.id;
    if (const engine::PanelFile *file = FileOf(panel, fileNumber))
      return file->row;
    return isNew ? 0 : cur.id;
  }

  void Select(u32 row, u32 fileId, const PanelSnapshot &panel) {
    Reset();
    active = true;
    loading = true;
    purpose = Purpose::kSelect;
    fileNumber = fileId ? fileId : row;
    cur.id = base.id = row;
    if (const engine::PanelFile *file =
            fileId ? FileOf(panel, fileId) : nullptr) {
      hasFile = true;
      fileText = file->text;
      const SkillCapture *capture = file->capture.get();
      if (capture)
        for (const PanelIssue &issue : capture->issues)
          fileIssues.push_back(Named(issue));
      if (capture && capture->definition) {
        fileEdit = FromCapture(*capture);
        kept = fileEdit.given;
      } else {
        locked = true;
      }
    }
    copySerial = ++serial;
    if (row != 0)
      LuaMods::Get().RequestPanelCopy(copySerial, row);
    else
      Receive(engine::PanelCopy{});
  }

  u32 FreeFileNumber() const {
    const std::set<u32> used = usedIds ? usedIds() : std::set<u32>();
    u32 number = kFirstFileNumber;
    while (used.contains(number))
      ++number;
    return number;
  }

  void StartNew() {
    const u32 number = FreeFileNumber();
    Reset();
    active = true;
    isNew = true;
    cur = base = DefaultEdit();
    fileNumber = number;
    justLoaded = true;
  }

  void StartDuplicate(const PanelSnapshot &panel) {
    if (!active || unreadable || locked)
      return;
    const SkillEdit from = cur;
    const bool fromNew = isNew;
    const u32 sourceRow = static_cast<u32>(RowNow(panel));
    if (!fromNew && sourceRow == 0)
      return;
    const u32 number = FreeFileNumber();
    if (fromNew) {
      Reset();
      active = true;
      isNew = true;
      cur = base = from;
      cur.id = base.id = 0;
      fileNumber = number;
      cur.given.clear();
      justLoaded = true;
      return;
    }
    Reset();
    active = true;
    loading = true;
    purpose = Purpose::kDuplicate;
    fileNumber = number;
    copySerial = ++serial;
    LuaMods::Get().RequestPanelCopy(copySerial, sourceRow);
  }

  void Receive(const engine::PanelCopy &copy) {
    loading = false;
    if (purpose == Purpose::kDuplicate) {
      const u32 id = static_cast<u32>(cur.id);
      if (!copy.copy) {
        notes.push_back("the row could not be read, so nothing was copied "
                        "and the presentation is blank");
        cur = base = DefaultEdit();
        cur.id = base.id = id;
        isNew = true;
        justLoaded = true;
        return;
      }
      cur = FromCopy(*copy.copy);
      cur.id = id;
      base = cur;
      isNew = true;
      update = false;
      notes = copy.copy->notes;
      notes.push_back(copy.copy->stock
                          ? "copied from a stock row, with its presentation "
                            "rows as written there"
                          : "copied from a row a mod defined");
      justLoaded = true;
      return;
    }

    if (!copy.copy) {
      if (hasFile && !locked) {
        const i64 row = cur.id;
        cur = base = fileEdit;
        cur.id = base.id = row;
        update = false;
        justLoaded = true;
        return;
      }
      if (locked)
        return;
      unreadable = true;
      return;
    }
    base = FromCopy(*copy.copy);
    update = copy.copy->stock;
    notes = copy.copy->notes;
    cur = base;
    if (hasFile && !locked) {
      if (update)
        Overlay(cur, fileEdit);
      else
        cur = fileEdit;
      cur.id = base.id;
    }
    justLoaded = true;
  }

  void Poll(const PanelSnapshot &panel) {
    AskLists(panel);
    if (loading && panel.copy.serial == copySerial)
      Receive(panel.copy);
    if (!active)
      return;
    onDisk = FileOf(panel, fileNumber) != nullptr;
    if (job != 0 && panel.result.job == job &&
        panel.result.outcome != PanelOutcome::kRunning &&
        panel.result.outcome != PanelOutcome::kNone) {
      if (deleting) {
        Reset();
        return;
      }
      if (panel.result.outcome != PanelOutcome::kFailed)
        loadedText = jobText;
    }
  }

  bool Dirty() const { return (isNew && !onDisk) || text != loadedText; }

  void Sync(const PanelSnapshot &panel) {
    if (!active || loading || unreadable || locked)
      return;
    given = update ? ComputeGiven(cur, base, kept) : Given();
    text = SkillText(cur, given, update, fileNumber);
    if (justLoaded) {
      justLoaded = false;
      if (!isNew || onDisk || hasFile)
        loadedText = text;
      else
        loadedText.clear();
    }
    noChange = update && given.empty();
    if (!checkSent || text != checkedText) {
      checkSent = true;
      checkedText = text;
      checkSerial = 0;
      if (!noChange) {
        checkSerial = ++serial;
        LuaMods::Get().RequestPanelCheck(checkSerial, fileNumber, text);
      }
    }
    checked = checkSerial != 0 && panel.check.serial == checkSerial;
    // What the file held that the form leaves out stays listed until the form
    // is changed.
    if (text != loadedText)
      fileIssues.clear();
    issues = fileIssues;
    if (checked)
      for (PanelIssue issue : panel.check.issues) {
        issue = Named(std::move(issue));
        const bool listed =
            std::any_of(issues.begin(), issues.end(), [&](const PanelIssue &i) {
              return i.field == issue.field && i.message == issue.message;
            });
        if (!listed)
          issues.push_back(std::move(issue));
      }
    if (!cur.chargeSub.empty())
      Ask(panel, "sub:" + cur.chargeSub);
    if (!cur.reflectSub.empty())
      Ask(panel, "sub:" + cur.reflectSub);
    if (const std::string key = EffectListKey(cur); !key.empty())
      Ask(panel, key);
  }

  bool Running(const PanelSnapshot &panel) const {
    return job != 0 && panel.result.job == job &&
           panel.result.outcome == PanelOutcome::kRunning;
  }

  bool CanWrite(const PanelSnapshot &panel) const {
    return active && !loading && !unreadable && !locked && checked &&
           issues.empty() && !noChange && !Running(panel);
  }

  void Send(const PanelSnapshot &, engine::PanelSave save, bool apply) {
    jobText = text;
    job = LuaMods::Get().RequestPanelSave(std::move(save), apply);
    confirmDelete = false;
  }

  std::string StatusLine(const PanelSnapshot &panel) const {
    if (job == 0 || panel.result.job != job)
      return {};
    switch (panel.result.outcome) {
    case PanelOutcome::kRunning:
      return "working";
    case PanelOutcome::kDone:
      return panel.result.text;
    case PanelOutcome::kRefused:
      return "refused: " + panel.result.text;
    case PanelOutcome::kFailed:
      return "failed: " + panel.result.text;
    case PanelOutcome::kNone:
      break;
    }
    return {};
  }

  void DrawToolbar(const PanelSnapshot &panel) {
    if (ImGui::Button("New"))
      StartNew();
    ImGui::SameLine();
    ImGui::BeginDisabled(!active || loading || unreadable || locked);
    if (ImGui::Button("Duplicate"))
      StartDuplicate(panel);
    ImGui::EndDisabled();
    ImGui::SameLine();

    const bool writable = CanWrite(panel);
    const bool appliable = locked ? active && !Running(panel) : writable;
    ImGui::BeginDisabled(!appliable || !panel.blocker.empty());
    if (ImGui::Button("Apply"))
      Send(panel, {fileNumber, locked ? fileText : text, false}, true);
    ImGui::EndDisabled();
    ImGui::SameLine();

    ImGui::BeginDisabled(!active || loading || !Dirty());
    if (ImGui::Button("Revert")) {
      if (isNew && !onDisk)
        Reset();
      else
        Select(static_cast<u32>(RowNow(panel)), fileNumber, panel);
    }
    ImGui::EndDisabled();
    ImGui::SameLine();

    ImGui::BeginDisabled(!active || loading || unreadable || locked);
    if (ImGui::Button("Copy"))
      ImGui::SetClipboardText(text.c_str());
    ImGui::EndDisabled();
    ImGui::SameLine();

    ImGui::BeginDisabled(!writable);
    if (ImGui::Button("Save"))
      Send(panel, {fileNumber, text, false}, false);
    ImGui::EndDisabled();
    ImGui::SameLine();

    ImGui::BeginDisabled(!active || !onDisk || Running(panel));
    if (ImGui::Button("Delete")) {
      if (confirmDelete) {
        Send(panel, {fileNumber, {}, true}, true);
        deleting = true;
      } else {
        confirmDelete = true;
      }
    }
    ImGui::EndDisabled();
    if (confirmDelete) {
      ImGui::SameLine();
      ImGui::TextDisabled("press Delete again to remove %lld.lua and apply",
                          static_cast<long long>(fileNumber));
    }
    if (!panel.blocker.empty()) {
      ImGui::TextColored(kIssueColor, "Apply is off: %s",
                         panel.blocker.c_str());
    }
  }

  void DrawEffectPick(bool &open) {
    if (open) {
      ImGui::OpenPopup("effect_pick");
      open = false;
    }
    if (!ImGui::BeginPopup("effect_pick"))
      return;
    const std::shared_ptr<const engine::BrowseSnapshot> rows =
        LuaMods::Get().Browse(kEffectTab);
    ImGui::SetNextItemWidth(320.0f);
    ImGui::InputTextWithHint("##effectfilter", "search", effectFilter.data(),
                             effectFilter.size());
    const std::string needle = rex::string::utf8_lower_ascii(effectFilter.data());
    if (rows) {
      std::vector<size_t> shown;
      std::vector<std::string> labels(rows->rows.size());
      for (size_t i = 0; i < rows->rows.size(); ++i) {
        const engine::MirrorRow &row = rows->rows[i];
        std::string type;
        for (const engine::MirrorEntry &field : row.fields)
          if (field.name == "engine_type")
            type = field.value;
        labels[i] = std::format("{}  {}", row.id, type);
        if (needle.empty() ||
            rex::string::utf8_lower_ascii(labels[i]).find(needle) != std::string::npos)
          shown.push_back(i);
      }
      ImGui::BeginChild("##effectrows", ImVec2(320.0f, 260.0f));
      ImGuiListClipper clipper;
      clipper.Begin(static_cast<int>(shown.size()));
      while (clipper.Step())
        for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
          const size_t i = shown[static_cast<size_t>(row)];
          if (ImGui::Selectable(labels[i].c_str()) &&
              cur.effects.size() < engine::kSkillEffectMax) {
            EffectEdit ref;
            ref.inlineRow = false;
            ref.ref = rows->rows[i].id;
            cur.effects.push_back(ref);
            ImGui::CloseCurrentPopup();
          }
        }
      clipper.End();
      ImGui::EndChild();
    } else {
      ImGui::TextDisabled("the effect rows are not loaded");
    }
    ImGui::EndPopup();
  }

  void DrawEffect(size_t index, EffectEdit &e) {
    const std::string at = std::format("effects.{}", index + 1);
    ImGui::PushID(static_cast<int>(index));
    Label(std::format("{}", index + 1));
    if (!e.inlineRow) {
      ImGui::TextUnformatted("effect");
      ImGui::SameLine();
      WholeInput("##ref", e.ref, kNumberWidth);
      ImGui::PopID();
      return;
    }

    LuaField typeField = EffectF("type");
    const std::string typeName = MemberName(engine::kEffectTypeSet, e.type);
    ImGui::TextUnformatted("type");
    ImGui::SameLine();
    {
      std::string preview = typeName.empty() ? std::to_string(e.type) : typeName;
      ImGui::SetNextItemWidth(kControlWidth);
      if (ImGui::BeginCombo("##type", preview.c_str())) {
        for (const EnumEntry &entry : typeField.set->entries) {
          if (entry.name == EffectF("ability").withType)
            continue;
          const std::string name(entry.name);
          if (ImGui::Selectable(name.c_str(), entry.value == e.type))
            e.type = entry.value;
        }
        ImGui::EndCombo();
      }
    }
    ShowIssues(issues, at + ".type");
    if (typeName == EffectF("ability").withType)
      ImGui::TextColored(kIssueColor, "the panel does not edit this type");

    const auto row = [](std::string_view name) {
      ImGui::Indent(24.0f);
      Label(name);
    };
    const auto end = [] { ImGui::Unindent(24.0f); };

    row("id");
    ImGui::Checkbox("##hasid", &e.hasId);
    if (e.hasId) {
      ImGui::SameLine();
      WholeInput("##id", e.id, kNumberWidth);
    }
    ShowIssues(issues, at + ".id");
    end();

    const LuaField *paramField =
        LuaMods::EffectParamField(static_cast<u32>(e.type));
    if (typeName == EffectF("status").withType) {
      row("status");
      MemberCombo("##status", e.status, EffectF("status"));
      end();
    } else if (typeName == EffectF("state").withType) {
      row("state");
      MemberCombo("##state", e.state, EffectF("state"));
      end();
      if (TakesAttackKind(e)) {
        row("attack_kind");
        MemberCombo("##attack_kind", e.attackKind, EffectF("attack_kind"));
        ShowIssues(issues, at + ".attack_kind");
        end();
      }
    } else if (paramField && paramField->name == "timed") {
      row("timed");
      bool timed = e.param == 1;
      if (ImGui::Checkbox("##timed", &timed))
        e.param = timed ? 1 : 0;
      end();
    } else if (paramField && paramField->set &&
               !paramField->set->entries.empty()) {
      row(paramField->name);
      MemberCombo("##param", e.param, *paramField);
      ShowIssues(issues, std::format("{}.{}", at, paramField->name));
      end();
    } else if (TakesFamily(paramField)) {
      row("family");
      WholeInput("##family", e.value);
      ShowIssues(issues, at + ".family");
      end();
    } else if (paramField && !paramField->set) {
      row("param");
      WholeInput("##param", e.param);
      ShowIssues(issues, at + ".param");
      end();
    }

    if (!TakesFamily(paramField)) {
      row("value");
      WholeInput("##value", e.value);
      ShowIssues(issues, at + ".value");
      end();
    }
    if (!TakesAttackKind(e)) {
      row("duration");
      WholeInput("##duration", e.duration);
      ShowIssues(issues, at + ".duration");
      end();
    }
    row("rate");
    WholeInput("##rate", e.rate);
    Hint(RangeHint(EffectF("rate")));
    ShowIssues(issues, at + ".rate");
    end();
    row("mode");
    MemberCombo("##mode", e.mode, EffectF("mode"));
    ShowIssues(issues, at + ".mode");
    end();
    if (IsHPOrMP(e.type)) {
      row("attributes");
      MaskChecks(e.attributes, EffectF("attributes"));
      ShowIssues(issues, at + ".attributes");
      end();
    }
    ImGui::PopID();
  }

  void DrawEffects() {
    Label("effects");
    ImGui::TextUnformatted(
        std::format("{} of {}", cur.effects.size(), engine::kSkillEffectMax)
            .c_str());
    ImGui::SameLine();
    const bool room = cur.effects.size() < engine::kSkillEffectMax;
    ImGui::BeginDisabled(!room);
    if (ImGui::Button("add")) {
      EffectEdit effect = NewEffect();
      cur.effects.push_back(effect);
    }
    ImGui::SameLine();
    bool pick = false;
    if (ImGui::Button("from effect"))
      pick = true;
    ImGui::EndDisabled();
    DrawEffectPick(pick);
    ShowIssues(issues, "effects");

    int move = -1;
    int direction = 0;
    int remove = -1;
    for (size_t i = 0; i < cur.effects.size(); ++i) {
      ImGui::Separator();
      DrawEffect(i, cur.effects[i]);
      ImGui::PushID(static_cast<int>(i));
      ImGui::Indent(24.0f);
      ImGui::BeginDisabled(i == 0);
      if (ImGui::Button("up")) {
        move = static_cast<int>(i);
        direction = -1;
      }
      ImGui::EndDisabled();
      ImGui::SameLine();
      ImGui::BeginDisabled(i + 1 == cur.effects.size());
      if (ImGui::Button("down")) {
        move = static_cast<int>(i);
        direction = 1;
      }
      ImGui::EndDisabled();
      ImGui::SameLine();
      if (ImGui::Button("remove"))
        remove = static_cast<int>(i);
      ImGui::Unindent(24.0f);
      ImGui::PopID();
    }
    if (move >= 0)
      std::swap(cur.effects[static_cast<size_t>(move)],
                cur.effects[static_cast<size_t>(move + direction)]);
    if (remove >= 0)
      cur.effects.erase(cur.effects.begin() + remove);

    for (size_t i = 0; i < cur.effects.size(); ++i) {
      const EffectEdit &first = cur.effects[i];
      const std::string firstType =
          MemberName(engine::kEffectTypeSet, first.type);
      if (!first.inlineRow || (firstType != "status_ailment" &&
                               firstType != "buff_or_debuff"))
        continue;
      for (size_t j = i + 1; j < cur.effects.size(); ++j)
        if (cur.effects[j].inlineRow &&
            MemberName(engine::kEffectTypeSet, cur.effects[j].type) ==
                "hp_change") {
          ImGui::TextColored(kIssueColor,
                             "effect %zu comes before an hp_change effect, "
                             "and a miss of an earlier hp row stops a later "
                             "one only",
                             i + 1);
          break;
        }
    }
  }

  void DrawPresentation(const PanelSnapshot &panel) {
    ImGui::Separator();
    ImGui::TextUnformatted("presentation");
    const std::string path = "presentation.";

    if (cur.scriptOf) {
      Label("script_of");
      ImGui::TextUnformatted(std::to_string(*cur.scriptOf).c_str());
      Hint("plays the script of this stock skill");
      ShowIssues(issues, path + "script_of");
    } else if (cur.lines) {
      Label("script");
      const size_t count = ScriptLineCount(*cur.lines);
      ImGui::TextUnformatted(std::format("{} {} written in Lua", count,
                                         count == 1 ? "line" : "lines")
                                 .c_str());
      Hint("read only, edit them in the skill file");
      ShowIssues(issues, path + "script");
    } else {
      Label("script");
      ImGui::SetNextItemWidth(kNumberWidth);
      const char *preview = cur.script.empty() ? "-" : cur.script.c_str();
      if (ImGui::BeginCombo("##script", preview)) {
        for (const engine::EnumEntry &label :
             engine::kScriptLabelSet.entries) {
          const std::string name(label.name);
          if (ImGui::Selectable(name.c_str(), cur.script == name))
            cur.script = name;
        }
        ImGui::EndCombo();
      }
      if (IsSwingScript(cur.script))
        Hint("a sword swing pose, the damage numbers show 50 to 125 ticks "
             "after the start");
      else if (cur.script == "gs01c" || cur.script == "pl01c")
        Hint("a pose on the owner alone");
      ShowIssues(issues, path + "script");
    }

    Label("eff_id");
    const std::string listKey = EffectListKey(cur);
    NumberPick("##eff_id", cur.effId,
               listKey.empty() ? nullptr : Numbers(panel, listKey), true,
               kNumberWidth);
    if (!cur.scriptOf && IsSwingScript(cur.script))
      Hint("files bef_N.efp and bef_Nc.efp");
    else if (!listKey.empty())
      Hint("the numbers every effect line of the script has files for");
    ShowIssues(issues, path + "eff_id");

    Label("charge_sub");
    LetterPick("##charge_sub", cur.chargeSub);
    ShowIssues(issues, path + "charge_sub");
    Label("charge_id");
    const std::string chargeSub = cur.chargeSub.empty() ? "a" : cur.chargeSub;
    NumberPick("##charge_id", cur.chargeId, Numbers(panel, "sub:" + chargeSub),
               false, kNumberWidth);
    ShowIssues(issues, path + "charge_id");

    Label("reflect_sub");
    LetterPick("##reflect_sub", cur.reflectSub);
    ShowIssues(issues, path + "reflect_sub");
    Label("reflect_id");
    NumberPick("##reflect_id", cur.reflectId,
               cur.reflectSub.empty() ? nullptr
                                      : Numbers(panel, "sub:" + cur.reflectSub),
               true, kNumberWidth);
    ShowIssues(issues, path + "reflect_id");

    const std::vector<std::string> noCues;
    const std::vector<std::string> &cues =
        panel.choices ? panel.choices->cues : noCues;
    Label("se");
    ImGui::TextUnformatted(std::format("{} of {}", cur.cues.size(),
                                       engine::kPresentationCueMax)
                               .c_str());
    ImGui::SameLine();
    ImGui::BeginDisabled(cur.cues.size() >= engine::kPresentationCueMax);
    if (ImGui::Button("add##cue"))
      cur.cues.emplace_back();
    ImGui::EndDisabled();
    ShowIssues(issues, path + "se");
    int removeCue = -1;
    for (size_t i = 0; i < cur.cues.size(); ++i) {
      ImGui::PushID(static_cast<int>(i));
      ImGui::Indent(24.0f);
      CuePick("##cue", cur.cues[i], cues, cueFilter);
      ImGui::SameLine();
      ImGui::BeginDisabled(cur.cues[i].empty());
      if (ImGui::Button("Play"))
        LuaMods::Get().RequestScratchExec(
            std::format("sound.Play(\"{}\")", cur.cues[i]));
      ImGui::EndDisabled();
      ImGui::SameLine();
      if (ImGui::Button("remove"))
        removeCue = static_cast<int>(i);
      ImGui::Unindent(24.0f);
      ImGui::PopID();
    }
    if (removeCue >= 0)
      cur.cues.erase(cur.cues.begin() + removeCue);
    if (cues.empty())
      ImGui::TextDisabled("the sound list is not read yet");
  }

  void DrawFields(const PanelSnapshot &panel) {
    if (update) {
      Label("id");
      WholeInput("##id", cur.id);
      Hint(RangeHint(SkillF("id")));
      ShowIssues(issues, "id");
    } else {
      Label("key");
      ImGui::TextUnformatted(RowKey(fileNumber).c_str());
      const i64 row = RowNow(panel);
      Hint(row ? std::format("number {} in this run", row)
               : std::string("a number is given when applied"));
      ShowIssues(issues, "key");
      ShowIssues(issues, "id");
    }

    Label("name");
    TextInput("##name", cur.name, kControlWidth);
    ShowIssues(issues, "name");
    Label("description");
    TextInput("##description", cur.desc, kControlWidth);
    ShowIssues(issues, "description");

    Label("command");
    MemberCombo("##command", cur.command, SkillF("command"));
    ShowIssues(issues, "command");
    Label("usable");
    MaskChecks(cur.usable, SkillF("usable"));
    ShowIssues(issues, "usable");
    Label("target_side");
    MemberCombo("##target_side", cur.targetSide, SkillF("target_side"));
    ShowIssues(issues, "target_side");
    Label("target_shape");
    MemberCombo("##target_shape", cur.targetShape, SkillF("target_shape"));
    ShowIssues(issues, "target_shape");
    Label("reach");
    MemberCombo("##reach", cur.reach, SkillF("reach"));
    ShowIssues(issues, "reach");

    Label("mp");
    WholeInput("##mp", cur.mp);
    Hint(RangeHint(SkillF("mp")));
    ShowIssues(issues, "mp");
    Label("charge_time");
    WholeInput("##charge_time", cur.chargeTime);
    Hint(RangeHint(SkillF("charge_time")));
    ShowIssues(issues, "charge_time");

    Label("area_mode");
    MemberCombo("##area_mode", cur.areaMode, SkillF("area_mode"));
    ImGui::SameLine();
    WholeInput("##area_mode_number", cur.areaMode, kLetterWidth + 30.0f);
    ShowIssues(issues, "area_mode");
    const bool noCharge =
        MemberName(engine::kAreaModeSet, cur.areaMode) ==
        SkillF("area_mode").fallback;
    ImGui::BeginDisabled(noCharge);
    Label("charge");
    WholeInput("##charge", cur.charge);
    Hint(RangeHint(SkillF("charge")));
    ShowIssues(issues, "charge");
    ImGui::EndDisabled();
    Label("charge_area");
    WholeInput("##charge_area", cur.chargeArea);
    Hint(MemberName(engine::kAreaModeSet, cur.areaMode) == "hits_grow"
             ? std::string("0 to 99 with hits_grow")
             : RangeHint(SkillF("charge_area")));
    ShowIssues(issues, "charge_area");

    Label("flags");
    MaskChecks(cur.flags, SkillF("flags"));
    ShowIssues(issues, "flags");
    ImGui::SetCursorPosX(kLabelWidth);
    WholeInput("##flags", cur.flags);
    Hint(RangeHint(SkillF("flags")));

    DrawEffects();
    DrawPresentation(panel);
  }

  void DrawGive(const PanelSnapshot &panel) {
    const bool any = !panel.members.empty();
    giveMember = std::clamp(giveMember, 0,
                            any ? static_cast<int>(panel.members.size()) - 1 : 0);
    ImGui::SetNextItemWidth(kControlWidth);
    const std::string preview =
        any ? panel.members[static_cast<size_t>(giveMember)].name : "-";
    if (ImGui::BeginCombo("##member", preview.c_str())) {
      for (size_t i = 0; i < panel.members.size(); ++i)
        if (ImGui::Selectable(panel.members[i].name.c_str(),
                              static_cast<int>(i) == giveMember))
          giveMember = static_cast<int>(i);
      ImGui::EndCombo();
    }
    ImGui::SameLine();
    const u32 row = static_cast<u32>(RowNow(panel));
    ImGui::BeginDisabled(!any || !active || loading || unreadable || row == 0);
    if (ImGui::Button("Give"))
      giveJob = LuaMods::Get().RequestPanelGive(
          panel.members[static_cast<size_t>(giveMember)].slot, row);
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::TextDisabled("the game does not save granted techniques");
    if (giveJob != 0 && panel.give.job == giveJob) {
      const char *kind = panel.give.outcome == PanelOutcome::kDone ? "give"
                         : panel.give.outcome == PanelOutcome::kRefused
                             ? "give refused"
                             : "give failed";
      ImGui::TextUnformatted(
          std::format("{}: {}", kind, panel.give.text).c_str());
    }
  }

  void Draw(const PanelSnapshot &panel, float height) {
    Poll(panel);
    Sync(panel);

    if (!active) {
      DrawToolbar(panel);
      ImGui::TextDisabled("select a row, or New");
      return;
    }

    std::string title = std::format("{}  {}", fileNumber, cur.name);
    if (update)
      title += "  update of a stock row";
    else if (isNew && !onDisk)
      title += "  new row";
    if (Dirty() && !loading)
      title += "  unsaved";
    if (locked)
      title += "  locked";
    ImGui::TextUnformatted(title.c_str());
    DrawToolbar(panel);

    const std::string status = StatusLine(panel);
    if (!status.empty())
      ImGui::TextUnformatted(status.c_str());
    else if (loading)
      ImGui::TextDisabled("reading the row");
    else if (noChange)
      ImGui::TextDisabled("a stock row: change a field to make an update");
    else if (!checked && !locked && !unreadable)
      ImGui::TextDisabled("checking");
    for (const std::string &note : notes)
      ImGui::TextDisabled("%s", note.c_str());
    const std::vector<PanelIssue> &listed = locked ? fileIssues : issues;
    if (!listed.empty() && !loading) {
      if (locked)
        ImGui::TextColored(kIssueColor, "%zu problem(s) reading the file",
                           listed.size());
      else
        ImGui::TextColored(kIssueColor,
                           "%zu problem(s), Apply and Save are off",
                           listed.size());
      for (const PanelIssue &issue : listed)
        ImGui::TextColored(kIssueColor, "  %s", IssueLine(issue).c_str());
    }

    const float bottom =
        ImGui::GetTextLineHeightWithSpacing() * static_cast<float>(kLuaLines) +
        ImGui::GetFrameHeightWithSpacing() * 3.0f;
    const float room =
        std::max(ImGui::GetContentRegionAvail().y - bottom, 80.0f);
    (void)height;
    if (ImGui::BeginChild("##fields", ImVec2(0.0f, room),
                          ImGuiChildFlags_Borders)) {
      if (loading) {
        ImGui::TextDisabled("reading the row");
      } else if (unreadable) {
        ImGui::TextWrapped("this row cannot be read, so it cannot be edited: "
                           "it is a built-in row or an enemy script row");
      } else if (locked) {
        ImGui::TextWrapped("%s.lua defines no technique the form can show, "
                           "for the problems listed above. It is shown as it "
                           "is and is never rewritten.",
                           std::to_string(fileNumber).c_str());
        ImGui::TextUnformatted(fileText.c_str());
      } else {
        DrawFields(panel);
      }
    }
    ImGui::EndChild();

    const std::string &shown = locked ? fileText : text;
    std::string copyText = shown;
    ImGui::InputTextMultiline(
        "##lua", copyText.data(), copyText.size() + 1,
        ImVec2(-1.0f, ImGui::GetTextLineHeightWithSpacing() *
                          static_cast<float>(kLuaLines)),
        ImGuiInputTextFlags_ReadOnly);
    DrawGive(panel);
  }
};

DevPanel::DevPanel(rex::ui::IUISystem &ui) : ui_(ui) {
  instance_ = this;
  editor_ = std::make_unique<Editor>();
  editor_->usedIds = [this] {
    std::set<u32> used;
    if (snapshot_)
      for (const engine::MirrorRow &row : snapshot_->rows)
        used.insert(row.id);
    if (const std::shared_ptr<const PanelSnapshot> panel =
            LuaMods::Get().Panel())
      for (const engine::PanelFile &file : panel->files)
        used.insert(file.id);
    return used;
  };
}

DevPanel::~DevPanel() {
  if (open_)
    engine::LuaMods::Get().SetBrowsing(false);
  if (instance_ == this)
    instance_ = nullptr;
}

void DevPanel::Toggle() {
  auto *ui = REX_INTERFACE(rex::ui::IUISystem);
  if (!ui)
    return;
  ui->PostTask([] {
    if (DevPanel *panel = Get())
      panel->SetOpen(!panel->open_);
  });
}

void DevPanel::SetOpen(bool open) {
  if (open == open_)
    return;
  open_ = open;
  if (open) {
    pointer_ = std::make_unique<engine::HostPointerClaim>();
    keyboard_ = std::make_unique<engine::HostKeyboardClaim>();
    tab_.clear();
    filesHash_ = 0;
    editor_->Forget();
  } else {
    engine::HostKeyboardClaim::SetTyping(false);
    pointer_.reset();
    keyboard_.reset();
  }
  engine::LuaMods::Get().SetBrowsing(open);
  if (open)
    engine::LuaMods::Get().RequestPanelFiles();
  ui_.ShowOverlay(kName, open);
}

void DevPanel::Reset() {
  SetOpen(false);
  tab_.clear();
  snapshot_.reset();
  viewSerial_ = 0;
  views_.clear();
  visible_.clear();
  selected_.reset();
  selectedId_.clear();
  selectionChanged_ = false;
  editor_->Reset();
}

void DevPanel::SelectTab(std::string_view collection) {
  tab_ = collection;
  snapshot_.reset();
  viewSerial_ = 0;
  views_.clear();
  visible_.clear();
  selected_.reset();
  selectedId_.clear();
  selectionChanged_ = false;
  search_.fill('\0');
  searchApplied_.clear();
  filter_ = Filter::All;
  filterApplied_ = Filter::All;
  editor_->Reset();
  engine::LuaMods::Get().RequestBrowse(collection);
  if (collection == kSkillTab)
    engine::LuaMods::Get().RequestPanelFiles();
}

void DevPanel::Rebuild() {
  views_.clear();
  selected_.reset();
  if (snapshot_) {
    std::map<u32, u32> fileOfRow;
    if (tab_ == kSkillTab)
      if (const std::shared_ptr<const PanelSnapshot> panel =
              engine::LuaMods::Get().Panel())
        for (const engine::PanelFile &file : panel->files)
          if (file.row != 0)
            fileOfRow[file.row] = file.id;
    views_.reserve(snapshot_->rows.size());
    for (const engine::MirrorRow &row : snapshot_->rows) {
      RowView view;
      const auto owned = fileOfRow.find(row.id);
      if (owned != fileOfRow.end())
        view.file = owned->second;
      view.id = snapshot_->textKeyed ? row.key
                                     : std::to_string(view.file ? view.file
                                                                : row.id);
      view.name = row.name;
      view.number = row.id;
      view.added = row.added;
      view.changed = row.changed;
      view.search = rex::string::utf8_lower_ascii(view.id + ' ' + view.name);
      views_.push_back(std::move(view));
    }
    if (tab_ == kSkillTab) {
      const std::shared_ptr<const PanelSnapshot> panel =
          engine::LuaMods::Get().Panel();
      if (panel)
        for (const engine::PanelFile &file : panel->files) {
          const bool listed = std::any_of(
              snapshot_->rows.begin(), snapshot_->rows.end(),
              [&file](const engine::MirrorRow &row) {
                return file.row != 0 && row.id == file.row;
              });
          if (listed)
            continue;
          RowView view;
          view.id = std::to_string(file.id);
          if (file.capture && file.capture->definition)
            view.name = file.capture->definition->name;
          view.number = file.row;
          view.file = file.id;
          view.added = true;
          view.search = rex::string::utf8_lower_ascii(view.id + ' ' + view.name);
          views_.push_back(std::move(view));
        }
    }
    for (size_t i = 0; i < views_.size() && !selectedId_.empty(); ++i) {
      if (views_[i].id == selectedId_) {
        selected_ = static_cast<u32>(i);
        break;
      }
    }
  }
  Refilter();
}

void DevPanel::Refilter() {
  searchApplied_ = search_.data();
  filterApplied_ = filter_;
  const std::string needle = rex::string::utf8_lower_ascii(searchApplied_);
  visible_.clear();
  if (!snapshot_)
    return;
  for (size_t i = 0; i < views_.size(); ++i) {
    if (filter_ == Filter::Added && !views_[i].added)
      continue;
    if (filter_ == Filter::Changed && !views_[i].changed)
      continue;
    if (!needle.empty() && views_[i].search.find(needle) == std::string::npos)
      continue;
    visible_.push_back(static_cast<u32>(i));
  }
  Sort(sortColumn_, sortAscending_);
}

void DevPanel::Sort(u32 column, bool ascending) {
  sortColumn_ = column;
  sortAscending_ = ascending;
  if (!snapshot_)
    return;
  const bool keyed = snapshot_->textKeyed;
  std::stable_sort(visible_.begin(), visible_.end(), [&](u32 a, u32 b) {
    int order = 0;
    if (column == kColumnName)
      order = rex::string::CompareIgnoreCase(views_[a].name.c_str(),
                                             views_[b].name.c_str());
    else if (keyed)
      order = rex::string::CompareIgnoreCase(views_[a].id.c_str(),
                                             views_[b].id.c_str());
    else
      order = views_[a].number < views_[b].number
                  ? -1
                  : (views_[a].number > views_[b].number ? 1 : 0);
    return ascending ? order < 0 : order > 0;
  });
}

void DevPanel::DrawList(float width, float height) {
  constexpr ImGuiTableFlags kFlags =
      ImGuiTableFlags_ScrollY | ImGuiTableFlags_Sortable |
      ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV |
      ImGuiTableFlags_Resizable;
  if (!ImGui::BeginTable("##rows", 2, kFlags, ImVec2(width, height)))
    return;

  const std::string nameHeader =
      snapshot_ && !snapshot_->nameField.empty() ? snapshot_->nameField
                                                  : std::string("name");
  ImGui::TableSetupScrollFreeze(0, 1);
  ImGui::TableSetupColumn(
      "id", ImGuiTableColumnFlags_DefaultSort | ImGuiTableColumnFlags_WidthFixed,
      kIdColumnWidth, kColumnId);
  ImGui::TableSetupColumn(nameHeader.c_str(), ImGuiTableColumnFlags_WidthStretch,
                          0.0f, kColumnName);
  ImGui::TableHeadersRow();

  if (ImGuiTableSortSpecs *specs = ImGui::TableGetSortSpecs()) {
    if (specs->SpecsDirty && specs->SpecsCount > 0) {
      Sort(specs->Specs[0].ColumnUserID,
           specs->Specs[0].SortDirection == ImGuiSortDirection_Ascending);
      specs->SpecsDirty = false;
    }
  }

  ImGuiListClipper clipper;
  clipper.Begin(static_cast<int>(visible_.size()));
  while (clipper.Step()) {
    for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
      const u32 index = visible_[static_cast<size_t>(i)];
      const RowView &view = views_[index];
      ImGui::TableNextRow();
      ImGui::TableNextColumn();
      ImGui::PushID(static_cast<int>(index));
      if (ImGui::Selectable(view.id.c_str(), selected_ == index,
                            ImGuiSelectableFlags_SpanAllColumns)) {
        selected_ = index;
        selectedId_ = view.id;
        selectionChanged_ = true;
      }
      ImGui::PopID();
      ImGui::TableNextColumn();
      ImGui::TextUnformatted(view.name.c_str());
    }
  }
  clipper.End();
  ImGui::EndTable();
}

void DevPanel::DrawRow(float height) {
  if (!snapshot_ || !selected_ || *selected_ >= snapshot_->rows.size())
    return;
  const engine::MirrorRow &row = snapshot_->rows[*selected_];
  const RowView &view = views_[*selected_];

  std::string title = view.id;
  if (!view.name.empty())
    title += "  " + view.name;
  if (row.added)
    title += "  added";
  if (row.changed)
    title += "  changed";
  ImGui::TextUnformatted(title.c_str());

  constexpr ImGuiTableFlags kFlags =
      ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg |
      ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_Resizable;
  const float remaining =
      std::max(height - ImGui::GetFrameHeightWithSpacing(), 1.0f);
  if (!ImGui::BeginTable("##fields", 2, kFlags, ImVec2(0.0f, remaining)))
    return;
  ImGui::TableSetupColumn("##field", ImGuiTableColumnFlags_WidthFixed,
                          kNameColumnWidth);
  ImGui::TableSetupColumn("##value", ImGuiTableColumnFlags_WidthStretch);
  for (const engine::MirrorEntry &entry : row.fields)
    DrawEntry(entry);
  ImGui::EndTable();
}

void DevPanel::DrawBody() {
  if (std::shared_ptr<const engine::BrowseSnapshot> latest =
          engine::LuaMods::Get().Browse(tab_)) {
    if (latest->serial != viewSerial_) {
      snapshot_ = std::move(latest);
      viewSerial_ = snapshot_->serial;
      Rebuild();
    }
  }

  static const PanelSnapshot kNoPanel;
  const std::shared_ptr<const PanelSnapshot> panelHeld =
      engine::LuaMods::Get().Panel();
  const PanelSnapshot &panel = panelHeld ? *panelHeld : kNoPanel;
  const bool skill = tab_ == kSkillTab;
  if (skill) {
    const u64 hash = FilesHash(panel.files);
    if (hash != filesHash_) {
      filesHash_ = hash;
      Rebuild();
    }
  }

  if (ImGui::Button("Refresh")) {
    engine::LuaMods::Get().RequestBrowse(tab_);
    if (skill)
      engine::LuaMods::Get().RequestPanelFiles();
  }
  ImGui::SameLine();
  ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.3f);
  ImGui::InputTextWithHint("##search", "search", search_.data(),
                           search_.size());
  ImGui::SameLine();
  if (ImGui::RadioButton("all", filter_ == Filter::All))
    filter_ = Filter::All;
  if (snapshot_ && snapshot_->knowsAdded) {
    ImGui::SameLine();
    if (ImGui::RadioButton("added", filter_ == Filter::Added))
      filter_ = Filter::Added;
    ImGui::SameLine();
    if (ImGui::RadioButton("changed", filter_ == Filter::Changed))
      filter_ = Filter::Changed;
  }
  if (searchApplied_ != search_.data() || filterApplied_ != filter_)
    Refilter();

  const float height = std::max(
      ImGui::GetContentRegionAvail().y - ImGui::GetFrameHeightWithSpacing(),
      1.0f);
  const float width = ImGui::GetContentRegionAvail().x * kListFraction;
  DrawList(width, height);
  ImGui::SameLine();
  if (skill && selectionChanged_ && selected_ && *selected_ < views_.size()) {
    selectionChanged_ = false;
    editor_->Select(views_[*selected_].number, views_[*selected_].file, panel);
  }
  if (ImGui::BeginChild("##row", ImVec2(0.0f, height), ImGuiChildFlags_None)) {
    if (skill)
      editor_->Draw(panel, ImGui::GetContentRegionAvail().y);
    else
      DrawRow(ImGui::GetContentRegionAvail().y);
  }
  ImGui::EndChild();
}

void DevPanel::DrawStatus() {
  ImGui::Separator();
  const bool devmode = bd::cvars::Get().devmode.Get();
  const std::string &map = snapshot_ ? snapshot_->map : std::string();
  const size_t rows = snapshot_ ? snapshot_->rows.size() : 0;
  ImGui::TextUnformatted(
      std::format("devmode {}   map {}   rows {}", devmode ? "on" : "off",
                  map.empty() ? "none" : map, rows)
          .c_str());
}

bool DevPanel::Draw(ImGuiIO &io) {
  if (!open_)
    return true;
  if (!bd::cvars::Get().devmode.Get()) {
    SetOpen(false);
    return true;
  }
  if (io.DisplaySize.x <= 0.0f || io.DisplaySize.y <= 0.0f)
    return true;

  ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * kTextScale);
  ImGui::SetNextWindowSize(ImVec2(io.DisplaySize.x * kWindowFraction,
                                  io.DisplaySize.y * kWindowFraction),
                           ImGuiCond_FirstUseEver);
  ImGui::SetNextWindowPos(
      ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f),
      ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
  ImGui::SetNextWindowBgAlpha(ui_.GetStyle().metrics.window_alpha.panel);

  bool keepOpen = true;
  if (ImGui::Begin("dev panel", &keepOpen, ImGuiWindowFlags_NoSavedSettings)) {
    if (ImGui::BeginTabBar("##tabs", ImGuiTabBarFlags_FittingPolicyScroll)) {
      for (const std::string_view name : engine::LuaMods::BrowseNames()) {
        const std::string label(name);
        if (!ImGui::BeginTabItem(label.c_str()))
          continue;
        if (std::string_view(tab_) != name)
          SelectTab(name);
        DrawBody();
        ImGui::EndTabItem();
      }
      ImGui::EndTabBar();
    }
    DrawStatus();
  }
  ImGui::End();
  ImGui::PopFont();
  engine::HostKeyboardClaim::SetTyping(io.WantTextInput);

  if (!keepOpen)
    SetOpen(false);
  return true;
}

} // namespace bd::ui
