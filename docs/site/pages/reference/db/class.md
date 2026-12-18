# db.class

This page lists the fields of a db.class row and the methods of db.class.

## Row fields

| Field | Type | Meaning |
|---|---|---|
| `id` | integer | The key db.class:Get takes. |
| `id` | integer, a [CLASS_](../enums/class.md) value |  |
| `name` | string |  |
| `strength` | integer |  |
| `agility` | integer |  |
| `intellect` | integer |  |
| `wisdom` | integer |  |
| `vitality` | integer |  |
| `evasion` | integer |  |
| `abilities` | list of table | Holds 15 entries. |
| `abilities[].rank` | integer |  |
| `abilities[].index` | integer |  |
| `abilities[].ability` | string |  |
| `abilities[].ability_id` | integer |  |
| `abilities[].param` | integer |  |
| `abilities[].name` | string |  |
| `abilities[].description` | string |  |
| `basic` | list of table | Holds 3 entries. |
| `basic[].rank` | integer |  |
| `basic[].index` | integer |  |
| `basic[].ability` | string |  |
| `basic[].ability_id` | integer |  |
| `basic[].param` | integer |  |
| `basic[].name` | string |  |
| `basic[].description` | string |  |

## Methods

### db.class:Get

```lua
db.class:Get(id)
```

Returns the row with the given key or id.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `id` | number | Yes |  | The id of the row. 0 or more. |

| Return type | Meaning |
|---|---|
| [DBRow](../classes/DBRow.md) or nil | The row, or nil when the collection has no such row. |

### db.class:Find

```lua
db.class:Find(name)
```

Returns the first row with the given name. Raises an error when the collection has no name field.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `name` | string | Yes |  | The name of the row, ignoring case. |

| Return type | Meaning |
|---|---|
| [DBRow](../classes/DBRow.md) or nil | The first row with that name, or nil when there is none. |

### db.class:Where

```lua
db.class:Where(filter)
```

Returns every row that matches the filter.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `filter` | any | Yes |  | The filter. A table of field values that a matching row equals, or a function that receives a row and returns true for a match. |

| Return type | Meaning |
|---|---|
| table | A list of DBRow. Empty when no row matches. |

### db.class:First

```lua
db.class:First(filter)
```

Returns the first row that matches the filter.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `filter` | any | Yes |  | The filter. A table of field values that a matching row equals, or a function that receives a row and returns true for a match. |

| Return type | Meaning |
|---|---|
| [DBRow](../classes/DBRow.md) or nil | The first matching row, or nil when no row matches. |

### db.class:GetRows

```lua
db.class:GetRows()
```

Returns every row of the collection.

| Return type | Meaning |
|---|---|
| table | A list of DBRow. |

### db.class:GetCount

```lua
db.class:GetCount()
```

Returns the number of rows in the collection.

| Return type | Meaning |
|---|---|
| number | The number of rows in the collection. |

