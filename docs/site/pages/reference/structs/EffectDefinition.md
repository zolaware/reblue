# EffectDefinition

The table db.effect:Add takes. A table with id changes the skill or item effect of that id, and a table without id adds an effect. The effects list of a SkillDefinition takes the same table.

| Field | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `key` | string | No |  | The name of the row inside the mod. An effect with a key keeps its id for the run and can be stored in the save table. |
| `id` | integer | No |  | The id of a stock skill or item effect to change. 0 to 2147482647. A new effect gives no id. |
| `type` | [EFFECT_TYPE_](../enums/effect_type.md) member | For a new row |  | What the effect does. A row with apply has no type. |
| `status` | [EFFECT_STATUS_](../enums/effect_status.md) member | No |  | The status ailment the effect applies. Only with EFFECT_TYPE_STATUS_AILMENT. |
| `state` | [EFFECT_STATE_](../enums/effect_state.md) member | No |  | The state the effect applies. Only with EFFECT_TYPE_BUFF_OR_DEBUFF. |
| `param` | integer | No |  | The ability param with EFFECT_TYPE_ABILITY, as for db.ability:Add. The form number with EFFECT_TYPE_FORM_CHANGE. Only with those two types. |
| `timed` | boolean | No |  | True when a stat or resistance change wears off, false or nil when it is permanent. Not allowed with EFFECT_TYPE_MAX_HP and EFFECT_TYPE_MAX_MP. |
| `flag` | [BATTLE_FLAG_](../enums/battle_flag.md) member | No |  | The battle flag the effect sets or clears. Only with EFFECT_TYPE_BATTLE_STATE. |
| `removes` | [REMOVES_](../enums/removes.md) member | No |  | What the effect removes. Only with EFFECT_TYPE_BUFF_AND_DEBUFF_REMOVAL. |
| `swap` | [SWAP_](../enums/swap.md) member | No |  | What the effect swaps. Only with EFFECT_TYPE_SWAP. |
| `removal` | [REMOVAL_](../enums/removal.md) member | No |  | How the target leaves the battle. REMOVAL_EATEN KOs the target. Only with EFFECT_TYPE_REMOVAL_FROM_BATTLE. |
| `row` | [ROW_](../enums/row.md) member | No |  | The row the effect moves the target to. Only with EFFECT_TYPE_ROW_CHANGE. |
| `counter` | [COUNTER_](../enums/counter.md) member | No |  | The battle count that multiplies value. Only with EFFECT_TYPE_DAMAGE_BY_A_BATTLE_COUNT. |
| `class` | [CLASS_](../enums/class.md) member | No |  | The class whose level the effect changes outside battle. Only with EFFECT_TYPE_SHADOW_CLASS_LEVEL. |
| `race` | [RACE_](../enums/race.md) member | No |  | The race the effect KOs. Only with EFFECT_TYPE_INSTANT_KO_BY_RACE. |
| `family` | integer | No |  | The enemy family the effect KOs. Only with EFFECT_TYPE_INSTANT_KO_BY_FAMILY. |
| `attack_kind` | [ATTACK_KIND_](../enums/attack_kind.md) member | No |  | The attacks that restore HP or MP. Only with EFFECT_TYPE_BUFF_OR_DEBUFF and state EFFECT_STATE_HP_GAIN_ON_ATTACK or EFFECT_STATE_MP_GAIN_ON_ATTACK. |
| `value` | integer | No | `0` | The amount of the effect. Not allowed with EFFECT_TYPE_ABILITY and EFFECT_TYPE_INSTANT_KO_BY_FAMILY. |
| `duration` | integer | No | `0` | The duration in battle time, where 60 is about one turn. A new status ailment row, and a new row of a state that wears off, need it. 0 there cures the status or removes the state. |
| `rate` | integer | No | `100` | The chance in percent that the effect applies. 0 to 200. 0 applies one time in 100, and above 100 overcomes part of a resistance. |
| `mode` | [EFFECT_MODE_](../enums/effect_mode.md) member or integer | No | `0` | How the effect applies value. 0 to 4. What each number does depends on type. |
| `attributes` | list of [ATTRIBUTE_](../enums/attribute.md) members | No | `ATTRIBUTE_NON_ELEMENTAL` | The elements of the effect. The default applies to EFFECT_TYPE_HP_CHANGE and EFFECT_TYPE_MP_CHANGE. |
| `ability` | [ABILITY_](../enums/ability.md) member | No |  | The ability the effect grants. param holds its param. Only with EFFECT_TYPE_ABILITY. |
| `apply` | function(target, e) | No |  | The behavior of the row, called as apply(target, e) after the chance roll. Returns true when the effect applied, false when it missed and nil for no effect. The row needs key and takes only value, duration and rate besides apply. Only a skill or a used item runs it. Equipment and abilities refuse the row. |

