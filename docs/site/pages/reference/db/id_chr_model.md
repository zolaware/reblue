# db.id_chr_model

This page lists the fields of a db.id_chr_model row and the methods of db.id_chr_model.

## Row fields

| Field | Type | Meaning |
|---|---|---|
| `id` | string | The key db.id_chr_model:Get takes. |
| `model_name` | string |  |
| `model_id` | string |  |
| `dummy_model` | string |  |
| `collision_type` | integer |  |
| `collision_radius` | number |  |
| `collision_offset` | list of number | Holds 3 entries. |
| `collision_height` | number |  |
| `move_motion_blend_rate` | number |  |
| `speed_info` | number |  |

## Methods

### db.id_chr_model:Get

```lua
db.id_chr_model:Get(key)
```

Returns the row with the given key or id.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `key` | string | Yes |  | The text key of the row. |

| Return type | Meaning |
|---|---|
| [DBRow](../classes/DBRow.md) or nil | The row, or nil when the collection has no such row. |

### db.id_chr_model:Find

```lua
db.id_chr_model:Find(name)
```

Returns the first row with the given name. Raises an error when the collection has no name field.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `name` | string | Yes |  | The name of the row, ignoring case. |

| Return type | Meaning |
|---|---|
| [DBRow](../classes/DBRow.md) or nil | The first row with that name, or nil when there is none. |

### db.id_chr_model:Where

```lua
db.id_chr_model:Where(filter)
```

Returns every row that matches the filter.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `filter` | any | Yes |  | The filter. A table of field values that a matching row equals, or a function that receives a row and returns true for a match. |

| Return type | Meaning |
|---|---|
| table | A list of DBRow. Empty when no row matches. |

### db.id_chr_model:First

```lua
db.id_chr_model:First(filter)
```

Returns the first row that matches the filter.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `filter` | any | Yes |  | The filter. A table of field values that a matching row equals, or a function that receives a row and returns true for a match. |

| Return type | Meaning |
|---|---|
| [DBRow](../classes/DBRow.md) or nil | The first matching row, or nil when no row matches. |

### db.id_chr_model:GetRows

```lua
db.id_chr_model:GetRows()
```

Returns every row of the collection.

| Return type | Meaning |
|---|---|
| table | A list of DBRow. |

### db.id_chr_model:GetCount

```lua
db.id_chr_model:GetCount()
```

Returns the number of rows in the collection.

| Return type | Meaning |
|---|---|
| number | The number of rows in the collection. |

