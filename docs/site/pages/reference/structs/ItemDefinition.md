# ItemDefinition

The table db.item:Add takes. A table with key adds an item, and a table with id changes the given fields of a stock item.

| Field | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `key` | string | For a new row |  | The name of the row inside the mod. 1 to 48 lowercase letters, digits and underscores. Required for a new row. |
| `id` | integer | No |  | The id of a stock item to change. 1 or more. A new item gives key instead. |
| `name` | string | For a new row |  | The item name in every language. Not empty, with no tab, double quote or line break. Required for a new row. |
| `record` | string | No |  | The long text of the notebook page in every language. No tab, double quote or line break. |
| `description` | string | No |  | The help line in every language. No tab, double quote or line break. |
| `engine_type` | integer | No | `5` | The kind of item. 0 to 5. Only a new row takes it. |
| `subtype` | integer | No | `7` | The subtype within the engine type. 0 to 7. engine_type 3 with subtype 2 is a magic book. Only a new row takes it. |
| `spell` | db.skill row or integer | No |  | The magic a magic book teaches. A stock skill of id 1 to 72. A magic book needs it, and only a new magic book takes it. |
| `usable` | list of [USABLE_](../enums/usable.md) members | No |  | Where the item can be used. With an empty list the item cannot be used. |
| `reach` | [REACH_](../enums/reach.md) member | No |  | How far the item reaches. |
| `target_shape` | [TARGET_SHAPE_](../enums/target_shape.md) member | No |  | The shape of the target area. |
| `target_side` | [TARGET_SIDE_](../enums/target_side.md) member | No |  | The side the item targets. |
| `flags` | integer | No |  | The flag bits of the row. 0 to 16777215. |
| `price` | integer | No |  | The buy price where a shop list leaves the price blank. 0 or more. The sell price is half of it. |
| `icon` | integer | No | `19` | The item icon. 0 to 27. |
| `category` | [ITEM_CATEGORY_](../enums/item_category.md) member | No |  | The menu tab the item is listed under. An item that no menu lists has none. A new row without it takes the tab of its engine type and subtype. |
| `effects` | list of [EffectDefinition](../structs/EffectDefinition.md) | No |  | The effects of the item, replacing its list. An entry is an item or skill effect id, a db.effect row, the table db.effect:Add returns or an EffectDefinition. A magic book has none. |
| `picture` | string | No |  | The path of a .dds file in the mod folder that the equipment screen shows for the item. A DDS file or a texture in the item_rec form. Only a new row takes it. |
| `notebook_number` | integer | No |  | The number of the item in the notebook item list. 513 or more, held by no stock entry or other item. A new row without it takes the next free number from 951. Only a new row takes it. |

