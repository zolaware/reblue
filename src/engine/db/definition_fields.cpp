/**
 * @file    engine/db/definition_fields.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 * @license   BSD 3-Clause License
 */
#include "engine/db/game_tables.h"

#include <array>
#include <span>
#include <string_view>
#include <vector>

#include "engine/chara/chara.h"
#include "engine/db/database_file.h"
#include "engine/script/script_man_task.h"

namespace bd::engine {

namespace {

constexpr const char *kNewRow = "For a new row";

std::span<const LuaField> CueField() {
  static constexpr std::array<LuaField, 1> field{{
      {.name = "se", .type = FieldType::kText,
       .text = "The name of a cue in the game's sound list."},
  }};
  return field;
}

std::span<const LuaField> EnemyResistFields() {
  static const std::vector<LuaField> fields = [] {
    std::vector<LuaField> out;
    for (const std::string_view name : kEnemyResistNames)
      if (!name.empty())
        out.push_back({.name = name, .type = FieldType::kWhole,
                       .low = -kInt32Max, .high = kInt32Max,
                       .text = "The enemy's resistance to the element or "
                               "status the field names."});
    return out;
  }();
  return fields;
}

std::span<const LuaField> EnemyRewardFields() {
  static const std::array<LuaField, 2> fields{{
      {.name = "item", .type = FieldType::kAny, .required = true,
       .text = "The item. An ITEM_ member, a db.item row, the table "
               "db.item:Add returns or an item id. In the drops list, 1000 "
               "to 1005 name a category instead of an item."},
      {.name = "rate", .type = FieldType::kWhole, .low = 0, .high = kInt32Max,
       .required = true,
       .text = "The weight of the entry. 0 or more."},
  }};
  return fields;
}

} // namespace

std::span<const LuaField> GameTables::SkillFields() {
  static constexpr std::array<LuaField, 18> fields{{
      {.name = "key", .type = FieldType::kText, .required = true,
       .requiredText = kNewRow,
       .text = "The name of the row inside the mod. 1 to 48 lowercase "
               "letters, digits and underscores. Required for a new row."},
      {.name = "id", .type = FieldType::kWhole, .low = 1, .high = kSkillIdMax,
       .text = "The id of a stock skill to change. 1 or more. A new skill "
               "gives key instead."},
      {.name = "name", .type = FieldType::kText, .required = true,
       .requiredText = kNewRow,
       .text = "The skill name in every language. No tab, double quote or "
               "line break. Required for a new row."},
      {.name = "description", .type = FieldType::kText,
       .text = "The help line in every language. No tab, double quote or "
               "line break."},
      {.name = "command", .type = FieldType::kMember, .set = &kCommandSet,
       .numbers = kCommandNumbers, .fallback = "skill",
       .text = "The command the skill belongs to. Any member except "
               "COMMAND_SPELL."},
      {.name = "subtype", .type = FieldType::kWhole, .low = 0,
       .high = kSkillIdMax,
       .text = "The skill subtype. 0 or more. Only an update of a stock "
               "skill takes it."},
      {.name = "usable", .type = FieldType::kMembers, .set = &kUsableSet,
       .atLeastOne = true, .fallback = "battle",
       .text = "Where the skill can be used."},
      {.name = "target_side", .type = FieldType::kMember,
       .set = &kTargetSideSet, .numbers = kTargetSideNumbers,
       .fallback = "all",
       .text = "The side the skill targets."},
      {.name = "target_shape", .type = FieldType::kMember,
       .set = &kTargetShapeSet, .numbers = kTargetShapeNumbers,
       .fallback = "single",
       .text = "The shape of the target area."},
      {.name = "reach", .type = FieldType::kMember, .set = &kReachSet,
       .fallback = "short_range",
       .text = "How far the skill reaches."},
      {.name = "mp", .type = FieldType::kWhole, .low = 0, .high = kSkillMPAll,
       .fallback = "0",
       .text = "The MP cost. 0 to 999. 999 costs all MP."},
      {.name = "charge_time", .type = FieldType::kWhole, .low = 0,
       .high = kSkillIdMax, .fallback = "75",
       .text = "The wait before the skill acts, where 60 is one turn. 0 or "
               "more."},
      {.name = "charge", .type = FieldType::kWhole, .low = 0,
       .high = kSkillIdMax, .fallback = "40",
       .text = "The gauge timer ticks of one pass of the gauge. 0 or more. "
               "Unused with AREA_MODE_NO_CHARGE."},
      {.name = "charge_area", .type = FieldType::kWhole, .low = 0,
       .high = kSkillIdMax, .fallback = "50",
       .text = "The growth at a full gauge. With AREA_MODE_AREA_GROWS, world "
               "units of target area, 0 or more. With "
               "AREA_MODE_HITS_GROW, the added hits minus 1, 0 to 99."},
      {.name = "area_mode", .type = FieldType::kMember, .set = &kAreaModeSet,
       .low = 0, .high = kSkillIdMax, .wholeAllowed = true,
       .fallback = "no_charge",
       .text = "How the gauge works. An integer is 0 or more."},
      {.name = "flags", .type = FieldType::kMembers, .set = &kSkillFlagSet,
       .low = 0, .high = kSkillFlagMask, .wholeAllowed = true,
       .fallback = "0",
       .text = "The skill flags. An integer is the flag bits, 0 to "
               "16777215."},
      {.name = "effects", .type = FieldType::kList,
       .text = "The effects of the skill, applied in order. At most 12. An "
               "entry is an effect id, a db.effect row, the table "
               "db.effect:Add returns or an EffectDefinition.",
       .table = "EffectDefinition"},
      {.name = "presentation", .type = FieldType::kBlock, .required = true,
       .requiredText = kNewRow,
       .fields = &GameTables::PresentationFields,
       .text = "How the skill plays. Required for a new row.",
       .table = "SkillVisual"},
  }};
  return fields;
}

std::span<const LuaField> GameTables::PresentationFields() {
  static constexpr std::array<LuaField, 8> fields{{
      {.name = "script", .type = FieldType::kMember, .set = &kScriptLabelSet,
       .text = "The motion script the skill plays. A new row can give a list "
               "of script lines in place of the label. A new row needs "
               "script or script_of."},
      {.name = "script_of", .type = FieldType::kRow, .low = 1,
       .high = kSkillIdMax, .rows = &kSkillTable,
       .text = "A stock skill whose motion script the skill plays. An id is "
               "1 or more. Only a new row without script takes it."},
      {.name = "eff_id", .type = FieldType::kWhole, .low = 0, .high = kInt32Max,
       .fallback = "0",
       .text = "The number of the effect played on the targets. 0 or more. "
               "0 plays effect 226."},
      {.name = "charge_id", .type = FieldType::kWhole, .low = 0,
       .high = kInt32Max, .fallback = "245",
       .text = "The number of the effect played on the owner when the skill "
               "starts. 1 or more."},
      {.name = "charge_sub", .type = FieldType::kText, .fallback = "a",
       .text = "The variant letter of the charge_id effect. One lowercase "
               "letter."},
      {.name = "reflect_id", .type = FieldType::kWhole, .low = 0,
       .high = kInt32Max, .fallback = "0",
       .text = "The number of the effect played after the target step. 0 or "
               "more. 0 plays none."},
      {.name = "reflect_sub", .type = FieldType::kText,
       .text = "The variant letter of the reflect_id effect. One lowercase "
               "letter or empty."},
      {.name = "se", .type = FieldType::kList, .fields = &CueField,
       .text = "The sound cues of the skill, one per cue slot in slot order. "
               "At most five.",
       .table = "CueDefinition"},
  }};
  return fields;
}

std::span<const LuaField> GameTables::EffectFields() {
  static constexpr std::array<LuaField, 24> fields{{
      {.name = "key", .type = FieldType::kText,
       .text = "The name of the row inside the mod. An effect with a key "
               "keeps its id for the run and can be stored in the save "
               "table."},
      {.name = "id", .type = FieldType::kWhole, .low = 0, .high = kEffectIdMax,
       .text = "The id of a stock skill or item effect to change. 0 to "
               "2147482647. A new effect gives no id."},
      {.name = "type", .type = FieldType::kMember, .set = &kEffectTypeSet,
       .required = true,
       .requiredText = kNewRow,
       .text = "What the effect does. A row with apply has no type."},
      {.name = "status", .type = FieldType::kMember, .set = &kEffectStatusSet,
       .withType = "status_ailment",
       .text = "The status ailment the effect applies. Only with "
               "EFFECT_TYPE_STATUS_AILMENT."},
      {.name = "state", .type = FieldType::kMember, .set = &kEffectStateSet,
       .withType = "buff_or_debuff",
       .text = "The state the effect applies. Only with "
               "EFFECT_TYPE_BUFF_OR_DEBUFF."},
      {.name = "param", .type = FieldType::kWhole, .low = kInt32Min,
       .high = kInt32Max,
       .text = "The ability param with EFFECT_TYPE_ABILITY, as for "
               "db.ability:Add. The form number with "
               "EFFECT_TYPE_FORM_CHANGE. Only with those two types."},
      {.name = "timed", .type = FieldType::kAny,
       .text = "True when a stat or resistance change wears off, false or "
               "nil when it is permanent. Not allowed with EFFECT_TYPE_MAX_HP "
               "and EFFECT_TYPE_MAX_MP.",
       .typeText = "boolean", .luaType = "boolean"},
      {.name = "flag", .type = FieldType::kMember, .set = &kBattleFlagSet,
       .withType = "battle_state",
       .text = "The battle flag the effect sets or clears. Only with "
               "EFFECT_TYPE_BATTLE_STATE."},
      {.name = "removes", .type = FieldType::kMember, .set = &kRemovesSet,
       .withType = "buff_and_debuff_removal",
       .text = "What the effect removes. Only with "
               "EFFECT_TYPE_BUFF_AND_DEBUFF_REMOVAL."},
      {.name = "swap", .type = FieldType::kMember, .set = &kSwapSet,
       .withType = "swap",
       .text = "What the effect swaps. Only with EFFECT_TYPE_SWAP."},
      {.name = "removal", .type = FieldType::kMember, .set = &kRemovalSet,
       .withType = "removal_from_battle",
       .text = "How the target leaves the battle. REMOVAL_EATEN KOs the "
               "target. Only with EFFECT_TYPE_REMOVAL_FROM_BATTLE."},
      {.name = "row", .type = FieldType::kMember, .set = &kRowSet,
       .withType = "row_change",
       .text = "The row the effect moves the target to. Only with "
               "EFFECT_TYPE_ROW_CHANGE."},
      {.name = "counter", .type = FieldType::kMember, .set = &kCounterSet,
       .withType = "damage_by_a_battle_count",
       .text = "The battle count that multiplies value. Only with "
               "EFFECT_TYPE_DAMAGE_BY_A_BATTLE_COUNT."},
      {.name = "class", .type = FieldType::kMember, .set = &kClassSet,
       .withType = "shadow_class_level",
       .text = "The class whose level the effect changes outside battle. "
               "Only with EFFECT_TYPE_SHADOW_CLASS_LEVEL."},
      {.name = "race", .type = FieldType::kMember, .set = &kRaceSet,
       .withType = "instant_ko_by_race",
       .text = "The race the effect KOs. Only with "
               "EFFECT_TYPE_INSTANT_KO_BY_RACE."},
      {.name = "family", .type = FieldType::kWhole, .low = kInt32Min,
       .high = kInt32Max, .withType = "instant_ko_by_family",
       .text = "The enemy family the effect KOs. Only with "
               "EFFECT_TYPE_INSTANT_KO_BY_FAMILY."},
      {.name = "attack_kind", .type = FieldType::kMember,
       .set = &kAttackKindSet,
       .text = "The attacks that restore HP or MP. Only with "
               "EFFECT_TYPE_BUFF_OR_DEBUFF and state "
               "EFFECT_STATE_HP_GAIN_ON_ATTACK or "
               "EFFECT_STATE_MP_GAIN_ON_ATTACK."},
      {.name = "value", .type = FieldType::kWhole, .low = kInt32Min,
       .high = kInt32Max, .fallback = "0",
       .text = "The amount of the effect. Not allowed with "
               "EFFECT_TYPE_ABILITY and EFFECT_TYPE_INSTANT_KO_BY_FAMILY."},
      {.name = "duration", .type = FieldType::kWhole, .low = kInt32Min,
       .high = kInt32Max, .fallback = "0",
       .text = "The duration in battle time, where 60 is about one turn. A "
               "new status ailment row, and a new row of a state that wears "
               "off, need it. 0 there cures the status or removes the "
               "state."},
      {.name = "rate", .type = FieldType::kWhole, .low = 0,
       .high = kEffectRateMax, .fallback = "100",
       .text = "The chance in percent that the effect applies. 0 to 200. 0 "
               "applies one time in 100, and above 100 overcomes part of a "
               "resistance."},
      {.name = "mode", .type = FieldType::kMember, .set = &kEffectModeSet,
       .low = 0, .high = kEffectModeMax, .wholeAllowed = true,
       .fallback = "0",
       .text = "How the effect applies value. 0 to 4. What each number "
               "does depends on type."},
      {.name = "attributes", .type = FieldType::kMembers, .set = &kAttributeSet,
       .atLeastOne = true, .fallback = "non_elemental",
       .text = "The elements of the effect. The default applies to "
               "EFFECT_TYPE_HP_CHANGE and EFFECT_TYPE_MP_CHANGE."},
      {.name = "ability", .type = FieldType::kMember, .set = &kAbilityCodeSet,
       .withType = "ability",
       .text = "The ability the effect grants. param holds its param. Only "
               "with EFFECT_TYPE_ABILITY."},
      {.name = "apply", .type = FieldType::kFunction,
       .text = "The behavior of the row, called as apply(target, e) after "
               "the chance roll. Returns true when the effect applied, false "
               "when it missed and nil for no effect. The row needs key and "
               "takes only value, duration and rate besides apply. Only a "
               "skill or a used item runs it. Equipment and abilities refuse "
               "the row.",
       .typeText = "function(target, e)",
       .luaType = "fun(target: Chara?, e: EffectInfo): boolean?"},
  }};
  return fields;
}

std::span<const LuaField> GameTables::ItemFields() {
  static constexpr std::array<LuaField, 19> fields{{
      {.name = "key", .type = FieldType::kText, .required = true,
       .requiredText = kNewRow,
       .text = "The name of the row inside the mod. 1 to 48 lowercase "
               "letters, digits and underscores. Required for a new row."},
      {.name = "id", .type = FieldType::kWhole, .low = 1, .high = kInt32Max,
       .text = "The id of a stock item to change. 1 or more. A new item "
               "gives key instead."},
      {.name = "name", .type = FieldType::kText, .required = true,
       .requiredText = kNewRow,
       .text = "The item name in every language. Not empty, with no tab, "
               "double quote or line break. Required for a new row."},
      {.name = "record", .type = FieldType::kText,
       .text = "The long text of the notebook page in every language. No "
               "tab, double quote or line break."},
      {.name = "description", .type = FieldType::kText,
       .text = "The help line in every language. No tab, double quote or "
               "line break."},
      {.name = "engine_type", .type = FieldType::kWhole, .low = 0,
       .high = kItemEngineTypeMax, .fallback = "5",
       .text = "The kind of item. 0 to 5. Only a new row takes it."},
      {.name = "subtype", .type = FieldType::kWhole, .low = 0,
       .high = kItemSubtypeMax, .fallback = "7",
       .text = "The subtype within the engine type. 0 to 7. engine_type 3 "
               "with subtype 2 is a magic book. Only a new row takes it."},
      {.name = "spell", .type = FieldType::kRow, .low = 1,
       .high = kSkillIdMax, .rows = &kSkillTable,
       .text = "The magic a magic book teaches. A stock skill of id 1 to 72. "
               "A magic book needs it, and only a new magic book takes it."},
      {.name = "usable", .type = FieldType::kMembers, .set = &kUsableSet,
       .text = "Where the item can be used. With an empty list the item "
               "cannot be used."},
      {.name = "reach", .type = FieldType::kMember, .set = &kReachSet,
       .text = "How far the item reaches."},
      {.name = "target_shape", .type = FieldType::kMember,
       .set = &kTargetShapeSet, .numbers = kTargetShapeNumbers,
       .text = "The shape of the target area."},
      {.name = "target_side", .type = FieldType::kMember,
       .set = &kTargetSideSet, .numbers = kTargetSideNumbers,
       .text = "The side the item targets."},
      {.name = "flags", .type = FieldType::kWhole, .low = 0,
       .high = kItemFlagMask,
       .text = "The flag bits of the row. 0 to 16777215."},
      {.name = "price", .type = FieldType::kWhole, .low = 0, .high = kInt32Max,
       .text = "The buy price where a shop list leaves the price blank. 0 "
               "or more. The sell price is half of it."},
      {.name = "icon", .type = FieldType::kWhole, .low = 0,
       .high = kItemIconMax, .fallback = "19",
       .text = "The item icon. 0 to 27."},
      {.name = "category", .type = FieldType::kMember,
       .set = &kItemCategorySet,
       .text = "The menu tab the item is listed under. An item that no menu "
               "lists has none. A new row without it takes the tab of its "
               "engine type and subtype."},
      {.name = "effects", .type = FieldType::kList,
       .text = "The effects of the item, replacing its list. An entry is an "
               "item or skill effect id, a db.effect row, the table "
               "db.effect:Add returns or an EffectDefinition. A magic book "
               "has none.",
       .table = "EffectDefinition"},
      {.name = "picture", .type = FieldType::kText,
       .text = "The path of a .dds file in the mod folder that the equipment "
               "screen shows for the item. A DDS file or a texture in the "
               "item_rec form. Only a new row takes it."},
      {.name = "notebook_number", .type = FieldType::kWhole,
       .low = kItemObtainedMax + 1, .high = kInt32Max,
       .text = "The number of the item in the notebook item list. 513 or "
               "more, held by no stock entry or other item. A new row "
               "without it takes the next free number from 951. Only a new "
               "row takes it."},
  }};
  return fields;
}

std::span<const LuaField> GameTables::EnemyFields() {
  static const std::vector<LuaField> fields = [] {
    constexpr std::string_view kStatText =
        "The base's value when left out.";
    std::vector<LuaField> out{
        {.name = "key", .type = FieldType::kText, .required = true,
         .requiredText = kNewRow,
         .text = "The name of the row inside the mod. 1 to 48 lowercase "
                 "letters, digits and underscores. Only db.enemy_zako:Add "
                 "takes it."},
        {.name = "id", .type = FieldType::kAny,
         .text = "The stock enemy to change. For db.enemy_zako:Add an ENEMY_ "
                 "member, a db.enemy_zako row or a zako id. For "
                 "db.enemy_boss:Add a db.enemy_boss row or a boss id. A new "
                 "variant gives key instead."},
        {.name = "base", .type = FieldType::kRow, .set = &kEnemySet,
         .low = 1, .high = kEnemyBossIdBase - 1, .required = true,
         .requiredText = kNewRow,
         .rows = &ScriptManTask::EnemyZako(),
         .text = "The stock zako the variant copies. An id is 1 to 9999. "
                 "Required for a new variant."},
        {.name = "name", .type = FieldType::kText,
         .text = "The enemy name in every language. 1 to 16 UTF-16 units, "
                 "with no comma, tab, double quote or line break."},
    };
    for (const auto &[name, column] : kEnemyNumberColumns)
      out.push_back({.name = name, .type = FieldType::kWhole,
                     .low = -kInt32Max, .high = kInt32Max,
                     .text = kStatText.data()});
    out.push_back({.name = "resistance", .type = FieldType::kBlock,
                   .fields = &EnemyResistFields,
                   .text = "The resistances to change, keyed by name.",
                   .table = "EnemyResistance"});
    out.push_back({.name = "drops", .type = FieldType::kList,
                   .text = "The items a win over the enemy can give, "
                           "replacing the base's list. At most two.",
                   .table = "EnemyReward"});
    out.push_back({.name = "steals", .type = FieldType::kList,
                   .text = "The items a steal takes, replacing the base's "
                           "list. At most two.",
                   .table = "EnemyReward"});
    out.push_back({.name = "bestiary", .type = FieldType::kText,
                   .text = "The bestiary text in every language. No tab, "
                           "double quote or line break. The base's text when "
                           "left out."});
    return out;
  }();
  return fields;
}

std::span<const LuaStruct> GameTables::Structs() {
  static const std::array<LuaStruct, 8> structs{{
      {.name = "SkillDefinition",
       .text = "The table db.skill:Add takes. A table with id changes the "
               "skill of that id, and a table with key adds a skill.",
       .fields = SkillFields()},
      {.name = "SkillVisual",
       .text = "The presentation field of a SkillDefinition. It sets the "
               "motion, effects and sounds of the skill.",
       .fields = PresentationFields()},
      {.name = "EffectDefinition",
       .text = "The table db.effect:Add takes. A table with id changes the "
               "skill or item effect of that id, and a table without id adds "
               "an effect. The effects list of a SkillDefinition takes the "
               "same table.",
       .fields = EffectFields()},
      {.name = "CueDefinition",
       .text = "One entry of the se list of a SkillVisual.",
       .fields = CueField()},
      {.name = "ItemDefinition",
       .text = "The table db.item:Add takes. A table with key adds an item, "
               "and a table with id changes the given fields of a stock "
               "item.",
       .fields = ItemFields()},
      {.name = "EnemyDefinition",
       .text = "The table db.enemy_zako:Add and db.enemy_boss:Add take. With "
               "key, db.enemy_zako:Add adds a variant of a stock zako. With "
               "id, either call changes the given fields of a stock enemy. "
               "The fields number, category, size, grid, species and "
               "movement cannot change.",
       .fields = EnemyFields()},
      {.name = "EnemyResistance",
       .text = "The resistance field of an EnemyDefinition.",
       .fields = EnemyResistFields()},
      {.name = "EnemyReward",
       .text = "One entry of the drops or steals list of an "
               "EnemyDefinition.",
       .fields = EnemyRewardFields()},
  }};
  return structs;
}

} // namespace bd::engine
