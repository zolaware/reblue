# db.item

This page lists the fields of a db.item row and the methods of db.item.

## Row fields

| Field | Type | Meaning |
|---|---|---|
| `id` | integer | The key db.item:Get takes. |
| `category` | integer, a [ITEM_CATEGORY_](../enums/item_category.md) value | Computed from the row. The row does not hold it. |
| `flags` | integer |  |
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
| `price` | integer |  |
| `icon` | integer |  |
| `class_mask` | integer |  |

## Methods

### db.item:Get

```lua
db.item:Get(id)
```

Returns the row with the given key or id.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `id` | any | Yes |  | The id of the row. A row a mod added can be given by its key instead, as 'mod id:key'. |

| Return type | Meaning |
|---|---|
| [DBRow](../classes/DBRow.md) or nil | The row, or nil when the collection has no such row. |

### db.item:Find

```lua
db.item:Find(name)
```

Returns the first row with the given name. Raises an error when the collection has no name field.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `name` | string | Yes |  | The name of the row, ignoring case. |

| Return type | Meaning |
|---|---|
| [DBRow](../classes/DBRow.md) or nil | The first row with that name, or nil when there is none. |

### db.item:Where

```lua
db.item:Where(filter)
```

Returns every row that matches the filter.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `filter` | any | Yes |  | The filter. A table of field values that a matching row equals, or a function that receives a row and returns true for a match. |

| Return type | Meaning |
|---|---|
| table | A list of DBRow. Empty when no row matches. |

### db.item:First

```lua
db.item:First(filter)
```

Returns the first row that matches the filter.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `filter` | any | Yes |  | The filter. A table of field values that a matching row equals, or a function that receives a row and returns true for a match. |

| Return type | Meaning |
|---|---|
| [DBRow](../classes/DBRow.md) or nil | The first matching row, or nil when no row matches. |

### db.item:GetRows

```lua
db.item:GetRows()
```

Returns every row of the collection.

| Return type | Meaning |
|---|---|
| table | A list of DBRow. |

### db.item:GetCount

```lua
db.item:GetCount()
```

Returns the number of rows in the collection.

| Return type | Meaning |
|---|---|
| number | The number of rows in the collection. |

### db.item:Add

```lua
db.item:Add(definition)
```

Adds a row built from a table of fields.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `definition` | [ItemDefinition](../structs/ItemDefinition.md) | Yes |  | The id of a stock item and the fields to change. |

| Return type | Meaning |
|---|---|
| table | A table that names the added row. Its fields depend on the collection. A key field, when present, is 'mod id:key'. |

