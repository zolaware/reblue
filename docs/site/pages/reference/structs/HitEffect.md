# HitEffect

The effect a hit applies, as DamageInfo:GetEffect returns it.

| Field | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `id` | integer | No |  | The effect id plus 1000. |
| `engine_type` | integer | No |  | The effect type as the game numbers it. It can differ from the value of the EFFECT_TYPE_ member the row was written with. |
| `engine_param` | integer | No |  | The effect param as the game numbers it. It can differ from the param the row was written with. |
| `mode` | integer | No |  | The mode of the effect row. |
| `value` | integer | No |  | The amount of the effect. |
| `rate` | integer | No |  | The chance in percent that the effect applies. |
| `duration` | integer | No |  | The duration in battle time, where 60 is about one turn. |
| `attribute_mask` | integer | No |  | The attribute bits of the hit. |
| `type` | [EFFECT_TYPE_](../enums/effect_type.md) member | For a new row |  | What the effect does. A row with apply has no type. |
| `status` | [EFFECT_STATUS_](../enums/effect_status.md) member | No |  | The status ailment the effect applies. Only with EFFECT_TYPE_STATUS_AILMENT. |
| `state` | [EFFECT_STATE_](../enums/effect_state.md) member | No |  | The state the effect applies. Only with EFFECT_TYPE_BUFF_OR_DEBUFF. |
| `ability` | [ABILITY_](../enums/ability.md) member | No |  | The ability the effect grants. param holds its param. Only with EFFECT_TYPE_ABILITY. |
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

