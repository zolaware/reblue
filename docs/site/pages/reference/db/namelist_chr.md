# db.namelist_chr

This page lists the fields of a db.namelist_chr row and the methods of db.namelist_chr.

## Row fields

| Field | Type | Meaning |
|---|---|---|
| `id` | string | The key db.namelist_chr:Get takes. |
| `id` | string |  |
| `name` | string |  |
| `length_hint` | string |  |
| `crc` | integer |  |

## Methods

### db.namelist_chr:Get

```lua
db.namelist_chr:Get(key)
```

Returns the row with the given key or id.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `key` | string | Yes |  | The text key of the row. |

| Return type | Meaning |
|---|---|
| [DBRow](../classes/DBRow.md) or nil | The row, or nil when the collection has no such row. |

### db.namelist_chr:Find

```lua
db.namelist_chr:Find(name)
```

Returns the first row with the given name. Raises an error when the collection has no name field.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `name` | string | Yes |  | The name of the row, ignoring case. |

| Return type | Meaning |
|---|---|
| [DBRow](../classes/DBRow.md) or nil | The first row with that name, or nil when there is none. |

### db.namelist_chr:Where

```lua
db.namelist_chr:Where(filter)
```

Returns every row that matches the filter.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `filter` | any | Yes |  | The filter. A table of field values that a matching row equals, or a function that receives a row and returns true for a match. |

| Return type | Meaning |
|---|---|
| table | A list of DBRow. Empty when no row matches. |

### db.namelist_chr:First

```lua
db.namelist_chr:First(filter)
```

Returns the first row that matches the filter.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `filter` | any | Yes |  | The filter. A table of field values that a matching row equals, or a function that receives a row and returns true for a match. |

| Return type | Meaning |
|---|---|
| [DBRow](../classes/DBRow.md) or nil | The first matching row, or nil when no row matches. |

### db.namelist_chr:GetRows

```lua
db.namelist_chr:GetRows()
```

Returns every row of the collection.

| Return type | Meaning |
|---|---|
| table | A list of DBRow. |

### db.namelist_chr:GetCount

```lua
db.namelist_chr:GetCount()
```

Returns the number of rows in the collection.

| Return type | Meaning |
|---|---|
| number | The number of rows in the collection. |

