# db.enemy_zako

This page lists the fields of a db.enemy_zako row and the methods of db.enemy_zako.

## Row fields

| Field | Type | Meaning |
|---|---|---|
| `id` | integer | The key db.enemy_zako:Get takes. |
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

### db.enemy_zako:Get

```lua
db.enemy_zako:Get(id)
```

Returns the row with the given key or id.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `id` | any | Yes |  | The id of the row. A row a mod added can be given by its key instead, as 'mod id:key'. |

| Return type | Meaning |
|---|---|
| [DBRow](../classes/DBRow.md) or nil | The row, or nil when the collection has no such row. |

### db.enemy_zako:Find

```lua
db.enemy_zako:Find(name)
```

Returns the first row with the given name. Raises an error when the collection has no name field.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `name` | string | Yes |  | The name of the row, ignoring case. |

| Return type | Meaning |
|---|---|
| [DBRow](../classes/DBRow.md) or nil | The first row with that name, or nil when there is none. |

### db.enemy_zako:Where

```lua
db.enemy_zako:Where(filter)
```

Returns every row that matches the filter.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `filter` | any | Yes |  | The filter. A table of field values that a matching row equals, or a function that receives a row and returns true for a match. |

| Return type | Meaning |
|---|---|
| table | A list of DBRow. Empty when no row matches. |

### db.enemy_zako:First

```lua
db.enemy_zako:First(filter)
```

Returns the first row that matches the filter.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `filter` | any | Yes |  | The filter. A table of field values that a matching row equals, or a function that receives a row and returns true for a match. |

| Return type | Meaning |
|---|---|
| [DBRow](../classes/DBRow.md) or nil | The first matching row, or nil when no row matches. |

### db.enemy_zako:GetRows

```lua
db.enemy_zako:GetRows()
```

Returns every row of the collection.

| Return type | Meaning |
|---|---|
| table | A list of DBRow. |

### db.enemy_zako:GetCount

```lua
db.enemy_zako:GetCount()
```

Returns the number of rows in the collection.

| Return type | Meaning |
|---|---|
| number | The number of rows in the collection. |

### db.enemy_zako:Add

```lua
db.enemy_zako:Add(definition)
```

Adds a row built from a table of fields.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `definition` | [EnemyDefinition](../structs/EnemyDefinition.md) | Yes |  | The key and base of a new variant, or the id of a stock zako, with the fields to change. |

| Return type | Meaning |
|---|---|
| table | A table that names the added row. Its fields depend on the collection. A key field, when present, is 'mod id:key'. |

