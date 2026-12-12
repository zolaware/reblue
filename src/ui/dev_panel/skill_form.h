/**
 * @file    ui/dev_panel/skill_form.h
 * @brief   The form of the skill tab: the values of one db.skill:Add
 *          definition and the Lua text the panel writes for them.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <cstddef>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include <rex/types.h>

#include "engine/engine.h"

namespace bd::ui {

using Given = std::set<std::string, std::less<>>;

// The member of set that holds value, empty for none.
std::string MemberName(const engine::EnumSet &set, i64 value);

struct EffectForm {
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

  bool operator==(const EffectForm &) const = default;

  static const engine::LuaField &Field(std::string_view name);
  static EffectForm New();
  static EffectForm FromDefinition(const engine::EffectDefinition &d);

  std::string TypeName() const;
  const engine::LuaField *ParamField() const;
  bool TakesFamily() const;
  bool TakesAttackKind() const;
  bool IsHPOrMP() const;
  std::string Text() const;
};

struct SkillForm {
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
  std::vector<EffectForm> effects;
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

  static const engine::LuaField &Field(std::string_view name);
  static std::string RowKey(u32 fileNumber);
  static SkillForm Default();
  static SkillForm FromDefinition(const engine::SkillDefinition &d);
  // The form of what a skill file defined, with the fields it stated in given.
  static SkillForm FromCapture(const engine::SkillCapture &capture);

  bool HasSwingScript() const;
  size_t ScriptLineCount() const;
  std::string EffectListKey() const;
  // The fields of the definition a stock row's update carries: the ones that
  // differ from base, and the ones the file stated.
  Given UpdateFields(const SkillForm &base, const Given &kept) const;
  // Puts the fields a file stated over the values of the row it updates.
  void Overlay(const SkillForm &file);
  std::string Text(const Given &carried, bool update, u32 fileNumber) const;
};

} // namespace bd::ui
