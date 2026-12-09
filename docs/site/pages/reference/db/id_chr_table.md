# db.id_chr_table

This page lists the fields of a db.id_chr_table row and the methods of db.id_chr_table.

## Row fields

| Field | Type | Meaning |
|---|---|---|
| `id` | string | The key db.id_chr_table:Get takes. |
| `display_name` | string | Computed from the row. The row does not hold it. |
| `official_name` | string |  |
| `dev_name` | string |  |
| `chr_id` | string |  |
| `model_id` | string |  |
| `premotion` | integer |  |
| `color_flag` | integer |  |
| `scale` | number |  |
| `locop_mask` | integer |  |

## Methods

### db.id_chr_table:Get

```lua
db.id_chr_table:Get(key)
```

Returns the row with the given key or id.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `key` | string | Yes |  | The text key of the row. |

| Return type | Meaning |
|---|---|
| [DBRow](../classes/DBRow.md) or nil | The row, or nil when the collection has no such row. |

### db.id_chr_table:Find

```lua
db.id_chr_table:Find(name)
```

Returns the first row with the given name. Raises an error when the collection has no name field.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `name` | string | Yes |  | The name of the row, ignoring case. |

| Return type | Meaning |
|---|---|
| [DBRow](../classes/DBRow.md) or nil | The first row with that name, or nil when there is none. |

### db.id_chr_table:Where

```lua
db.id_chr_table:Where(filter)
```

Returns every row that matches the filter.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `filter` | any | Yes |  | The filter. A table of field values that a matching row equals, or a function that receives a row and returns true for a match. |

| Return type | Meaning |
|---|---|
| table | A list of DBRow. Empty when no row matches. |

### db.id_chr_table:First

```lua
db.id_chr_table:First(filter)
```

Returns the first row that matches the filter.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `filter` | any | Yes |  | The filter. A table of field values that a matching row equals, or a function that receives a row and returns true for a match. |

| Return type | Meaning |
|---|---|
| [DBRow](../classes/DBRow.md) or nil | The first matching row, or nil when no row matches. |

### db.id_chr_table:GetRows

```lua
db.id_chr_table:GetRows()
```

Returns every row of the collection.

| Return type | Meaning |
|---|---|
| table | A list of DBRow. |

### db.id_chr_table:GetCount

```lua
db.id_chr_table:GetCount()
```

Returns the number of rows in the collection.

| Return type | Meaning |
|---|---|
| number | The number of rows in the collection. |

