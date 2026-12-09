# db.effect

This page lists the fields of a db.effect row and the methods of db.effect.

## Row fields

| Field | Type | Meaning |
|---|---|---|
| `id` | integer | The key db.effect:Get takes. |
| `pool_key` | integer |  |
| `engine_type` | integer |  |
| `engine_param` | integer |  |
| `value` | integer |  |
| `duration` | integer |  |
| `rate` | integer |  |
| `mode` | integer, a [EFFECT_MODE_](../enums/effect_mode.md) value |  |
| `type` | [EFFECT_TYPE_](../enums/effect_type.md) member | What the effect does. A row with apply has no type. |
| `status` | [EFFECT_STATUS_](../enums/effect_status.md) member | The status ailment the effect applies. Only with EFFECT_TYPE_STATUS_AILMENT. |
| `state` | [EFFECT_STATE_](../enums/effect_state.md) member | The state the effect applies. Only with EFFECT_TYPE_BUFF_OR_DEBUFF. |
| `ability` | [ABILITY_](../enums/ability.md) member | The ability the effect grants. param holds its param. Only with EFFECT_TYPE_ABILITY. |
| `param` | integer | The ability param with EFFECT_TYPE_ABILITY, as for db.ability:Add. The form number with EFFECT_TYPE_FORM_CHANGE. Only with those two types. |
| `timed` | boolean | True when a stat or resistance change wears off, false or nil when it is permanent. Not allowed with EFFECT_TYPE_MAX_HP and EFFECT_TYPE_MAX_MP. |
| `flag` | [BATTLE_FLAG_](../enums/battle_flag.md) member | The battle flag the effect sets or clears. Only with EFFECT_TYPE_BATTLE_STATE. |
| `removes` | [REMOVES_](../enums/removes.md) member | What the effect removes. Only with EFFECT_TYPE_BUFF_AND_DEBUFF_REMOVAL. |
| `swap` | [SWAP_](../enums/swap.md) member | What the effect swaps. Only with EFFECT_TYPE_SWAP. |
| `removal` | [REMOVAL_](../enums/removal.md) member | How the target leaves the battle. REMOVAL_EATEN KOs the target. Only with EFFECT_TYPE_REMOVAL_FROM_BATTLE. |
| `row` | [ROW_](../enums/row.md) member | The row the effect moves the target to. Only with EFFECT_TYPE_ROW_CHANGE. |
| `counter` | [COUNTER_](../enums/counter.md) member | The battle count that multiplies value. Only with EFFECT_TYPE_DAMAGE_BY_A_BATTLE_COUNT. |
| `class` | [CLASS_](../enums/class.md) member | The class whose level the effect changes outside battle. Only with EFFECT_TYPE_SHADOW_CLASS_LEVEL. |
| `race` | [RACE_](../enums/race.md) member | The race the effect KOs. Only with EFFECT_TYPE_INSTANT_KO_BY_RACE. |
| `family` | integer | The enemy family the effect KOs. Only with EFFECT_TYPE_INSTANT_KO_BY_FAMILY. |
| `attack_kind` | [ATTACK_KIND_](../enums/attack_kind.md) member | The attacks that restore HP or MP. Only with EFFECT_TYPE_BUFF_OR_DEBUFF and state EFFECT_STATE_HP_GAIN_ON_ATTACK or EFFECT_STATE_MP_GAIN_ON_ATTACK. |

## Methods

### db.effect:Get

```lua
db.effect:Get(id)
```

Returns the row with the given key or id.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `id` | any | Yes |  | The id of the row. A row a mod added can be given by its key instead, as 'mod id:key'. |

| Return type | Meaning |
|---|---|
| [DBRow](../classes/DBRow.md) or nil | The row, or nil when the collection has no such row. |

### db.effect:Find

```lua
db.effect:Find(name)
```

Returns the first row with the given name. Raises an error when the collection has no name field.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `name` | string | Yes |  | The name of the row, ignoring case. |

| Return type | Meaning |
|---|---|
| [DBRow](../classes/DBRow.md) or nil | The first row with that name, or nil when there is none. |

### db.effect:Where

```lua
db.effect:Where(filter)
```

Returns every row that matches the filter.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `filter` | any | Yes |  | The filter. A table of field values that a matching row equals, or a function that receives a row and returns true for a match. |

| Return type | Meaning |
|---|---|
| table | A list of DBRow. Empty when no row matches. |

### db.effect:First

```lua
db.effect:First(filter)
```

Returns the first row that matches the filter.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `filter` | any | Yes |  | The filter. A table of field values that a matching row equals, or a function that receives a row and returns true for a match. |

| Return type | Meaning |
|---|---|
| [DBRow](../classes/DBRow.md) or nil | The first matching row, or nil when no row matches. |

### db.effect:GetRows

```lua
db.effect:GetRows()
```

Returns every row of the collection.

| Return type | Meaning |
|---|---|
| table | A list of DBRow. |

### db.effect:GetCount

```lua
db.effect:GetCount()
```

Returns the number of rows in the collection.

| Return type | Meaning |
|---|---|
| number | The number of rows in the collection. |

### db.effect:GetBuiltInRows

```lua
db.effect:GetBuiltInRows()
```

Returns the built-in effect rows. The game adds them to the effect table. GetRows, Where, First, Get, GetCount and the length operator exclude them.

| Return type | Meaning |
|---|---|
| table | A list of DBRow in pool order. Each row is read-only, and its id is nil. |

### db.effect:Add

```lua
db.effect:Add(definition)
```

Adds a row built from a table of fields.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `definition` | [EffectDefinition](../structs/EffectDefinition.md) | Yes |  | The fields of the new effect row. |

| Return type | Meaning |
|---|---|
| table | A table that names the added row. Its fields depend on the collection. A key field, when present, is 'mod id:key'. |

