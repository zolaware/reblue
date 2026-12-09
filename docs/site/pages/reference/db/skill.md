# db.skill

This page lists the fields of a db.skill row and the methods of db.skill.

## Row fields

| Field | Type | Meaning |
|---|---|---|
| `id` | integer | The key db.skill:Get takes. |
| `flags` | integer, a [SKILL_FLAG_](../enums/skill_flag.md) value |  |
| `name` | string |  |
| `record` | string |  |
| `description` | string |  |
| `id` | integer |  |
| `engine_type` | integer |  |
| `subtype` | integer |  |
| `target_shape` | integer, a [TARGET_SHAPE_](../enums/target_shape.md) value |  |
| `reach` | integer, a [REACH_](../enums/reach.md) value |  |
| `target_side` | integer, a [TARGET_SIDE_](../enums/target_side.md) value |  |
| `usable` | integer, a [USABLE_](../enums/usable.md) value |  |
| `charge_time` | integer |  |
| `mp` | integer |  |
| `charge` | integer |  |
| `charge_area` | integer |  |
| `area_mode` | integer, a [AREA_MODE_](../enums/area_mode.md) value |  |
| `script` | [SCRIPT_LABEL_](../enums/script_label.md) member or table of lines | The motion script the skill plays. A skill a mod defined with script lines reads as those lines, in the form db.skill:Add takes. nil for a skill that plays none. |

## Methods

### db.skill:Get

```lua
db.skill:Get(id)
```

Returns the row with the given key or id.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `id` | any | Yes |  | The id of the row. A row a mod added can be given by its key instead, as 'mod id:key'. |

| Return type | Meaning |
|---|---|
| [DBRow](../classes/DBRow.md) or nil | The row, or nil when the collection has no such row. |

### db.skill:Find

```lua
db.skill:Find(name)
```

Returns the first row with the given name. Raises an error when the collection has no name field.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `name` | string | Yes |  | The name of the row, ignoring case. |

| Return type | Meaning |
|---|---|
| [DBRow](../classes/DBRow.md) or nil | The first row with that name, or nil when there is none. |

### db.skill:Where

```lua
db.skill:Where(filter)
```

Returns every row that matches the filter.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `filter` | any | Yes |  | The filter. A table of field values that a matching row equals, or a function that receives a row and returns true for a match. |

| Return type | Meaning |
|---|---|
| table | A list of DBRow. Empty when no row matches. |

### db.skill:First

```lua
db.skill:First(filter)
```

Returns the first row that matches the filter.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `filter` | any | Yes |  | The filter. A table of field values that a matching row equals, or a function that receives a row and returns true for a match. |

| Return type | Meaning |
|---|---|
| [DBRow](../classes/DBRow.md) or nil | The first matching row, or nil when no row matches. |

### db.skill:GetRows

```lua
db.skill:GetRows()
```

Returns every row of the collection.

| Return type | Meaning |
|---|---|
| table | A list of DBRow. |

### db.skill:GetCount

```lua
db.skill:GetCount()
```

Returns the number of rows in the collection.

| Return type | Meaning |
|---|---|
| number | The number of rows in the collection. |

### db.skill:Add

```lua
db.skill:Add(definition)
```

Adds a row built from a table of fields.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `definition` | [SkillDefinition](../structs/SkillDefinition.md) | Yes |  | The fields of the new skill row. |

| Return type | Meaning |
|---|---|
| table | A table that names the added row. Its fields depend on the collection. A key field, when present, is 'mod id:key'. |

