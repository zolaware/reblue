# db.enemy_boss

This page lists the fields of a db.enemy_boss row and the methods of db.enemy_boss.

## Row fields

| Field | Type | Meaning |
|---|---|---|
| `id` | integer | The key db.enemy_boss:Get takes. |
| `display_name` | string | Computed from the row. The row does not hold it. |
| `number` | integer |  |
| `category` | integer |  |
| `size` | integer |  |
| `grid` | integer |  |
| `name` | string |  |
| `species` | integer |  |
| `level` | integer |  |
| `hp` | integer |  |
| `mp` | integer |  |
| `attack` | integer |  |
| `magic_attack` | integer |  |
| `defense` | integer |  |
| `magic_defense` | integer |  |
| `evasion` | integer |  |
| `recovery` | integer |  |
| `accuracy` | integer |  |
| `agility` | integer |  |
| `cooldown` | integer |  |
| `resistance` | list of integer | Holds 27 entries. |
| `exp` | integer |  |
| `sp` | integer |  |
| `gold` | integer |  |
| `medals` | integer |  |
| `drops` | list of table | Holds 2 entries. |
| `drops[].item` | integer |  |
| `drops[].rate` | integer |  |
| `steals` | list of table | Holds 2 entries. |
| `steals[].item` | integer |  |
| `steals[].rate` | integer |  |
| `movement` | integer |  |

## Methods

### db.enemy_boss:Get

```lua
db.enemy_boss:Get(id)
```

Returns the row with the given key or id.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `id` | number | Yes |  | The id of the row. 0 or more. |

| Return type | Meaning |
|---|---|
| [DBRow](../classes/DBRow.md) or nil | The row, or nil when the collection has no such row. |

### db.enemy_boss:Find

```lua
db.enemy_boss:Find(name)
```

Returns the first row with the given name. Raises an error when the collection has no name field.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `name` | string | Yes |  | The name of the row, ignoring case. |

| Return type | Meaning |
|---|---|
| [DBRow](../classes/DBRow.md) or nil | The first row with that name, or nil when there is none. |

### db.enemy_boss:Where

```lua
db.enemy_boss:Where(filter)
```

Returns every row that matches the filter.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `filter` | any | Yes |  | The filter. A table of field values that a matching row equals, or a function that receives a row and returns true for a match. |

| Return type | Meaning |
|---|---|
| table | A list of DBRow. Empty when no row matches. |

### db.enemy_boss:First

```lua
db.enemy_boss:First(filter)
```

Returns the first row that matches the filter.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `filter` | any | Yes |  | The filter. A table of field values that a matching row equals, or a function that receives a row and returns true for a match. |

| Return type | Meaning |
|---|---|
| [DBRow](../classes/DBRow.md) or nil | The first matching row, or nil when no row matches. |

### db.enemy_boss:GetRows

```lua
db.enemy_boss:GetRows()
```

Returns every row of the collection.

| Return type | Meaning |
|---|---|
| table | A list of DBRow. |

### db.enemy_boss:GetCount

```lua
db.enemy_boss:GetCount()
```

Returns the number of rows in the collection.

| Return type | Meaning |
|---|---|
| number | The number of rows in the collection. |

### db.enemy_boss:Add

```lua
db.enemy_boss:Add(definition)
```

Adds a row built from a table of fields.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `definition` | [EnemyDefinition](../structs/EnemyDefinition.md) | Yes |  | The id of a stock boss and the fields to change. |

| Return type | Meaning |
|---|---|
| table | A table that names the added row. Its fields depend on the collection. A key field, when present, is 'mod id:key'. |

