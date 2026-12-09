# ShopDefinition

The table shop.Add takes. It names the new shop and its buy list.

| Field | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `key` | string | Yes |  | The name of the shop inside the mod. 1 to 48 lowercase letters, digits and underscores. The shop keeps its number for the run. |
| `items` | list of [ShopGood](../structs/ShopGood.md) | Yes |  | The buy list. 1 or more entries. An entry is an item as shop.AddItem takes it, or a ShopGood with a price. |

