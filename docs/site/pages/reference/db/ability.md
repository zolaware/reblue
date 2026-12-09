# db.ability

This page lists the fields of a db.ability row and the methods of db.ability.

## Row fields

| Field | Type | Meaning |
|---|---|---|
| `id` | integer | The key db.ability:Get takes. |
| `class` | string | Computed from the row. The row does not hold it. |
| `rank` | integer |  |
| `index` | integer |  |
| `ability` | string |  |
| `ability_id` | integer |  |
| `param` | integer |  |
| `name` | string |  |
| `description` | string |  |

## Methods

### db.ability:Get

```lua
db.ability:Get(id)
```

Returns the row with the given key or id.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `id` | any | Yes |  | The id of the row. A row a mod added can be given by its key instead, as 'mod id:key'. |

| Return type | Meaning |
|---|---|
| [DBRow](../classes/DBRow.md) or nil | The row, or nil when the collection has no such row. |

### db.ability:Find

```lua
db.ability:Find(name)
```

Returns the first row with the given name. Raises an error when the collection has no name field.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `name` | string | Yes |  | The name of the row, ignoring case. |

| Return type | Meaning |
|---|---|
| [DBRow](../classes/DBRow.md) or nil | The first row with that name, or nil when there is none. |

### db.ability:Where

```lua
db.ability:Where(filter)
```

Returns every row that matches the filter.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `filter` | any | Yes |  | The filter. A table of field values that a matching row equals, or a function that receives a row and returns true for a match. |

| Return type | Meaning |
|---|---|
| table | A list of DBRow. Empty when no row matches. |

### db.ability:First

```lua
db.ability:First(filter)
```

Returns the first row that matches the filter.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `filter` | any | Yes |  | The filter. A table of field values that a matching row equals, or a function that receives a row and returns true for a match. |

| Return type | Meaning |
|---|---|
| [DBRow](../classes/DBRow.md) or nil | The first matching row, or nil when no row matches. |

### db.ability:GetRows

```lua
db.ability:GetRows()
```

Returns every row of the collection.

| Return type | Meaning |
|---|---|
| table | A list of DBRow. |

### db.ability:GetCount

```lua
db.ability:GetCount()
```

Returns the number of rows in the collection.

| Return type | Meaning |
|---|---|
| number | The number of rows in the collection. |

### db.ability:Add

```lua
db.ability:Add(definition)
```

Adds a row built from a table of fields.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `definition` | [AbilityDefinition](../structs/AbilityDefinition.md) | Yes |  | The fields of the new ability row. |

| Return type | Meaning |
|---|---|
| table | A table that names the added row. Its fields depend on the collection. A key field, when present, is 'mod id:key'. |

