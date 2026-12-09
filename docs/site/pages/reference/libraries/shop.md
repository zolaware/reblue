# shop library

This page lists the functions of the shop library.

## shop.Add

```lua
shop.Add(definition)
```

Adds a shop with a buy list. Its number is 900 to 999 and stays the same for the run. A second call with the same key replaces the list. The shop reads the list at the next visit.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `definition` | [ShopDefinition](../structs/ShopDefinition.md) | Yes |  | The key and the buy list of the new shop. |

| Return type | Meaning |
|---|---|
| table | The shop, a table with its number in id and its key. |

## shop.AddItem

```lua
shop.AddItem(shop, item, [price])
```

Adds an item to the buy list of a shop, or sets its price when the list holds it. The shop reads the list at the next visit.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `shop` | any | Yes |  | The shop. A shop number from 1 to 999 or the table shop.Add returns. |
| `item` | [ITEM_](../enums/item.md) member, db.item row or integer | Yes |  | The item, or the table db.item:Add returns. |
| `price` | integer | No |  | The buy price. 0 or more. nil or 0 uses the price of the item. |

## shop.RemoveItem

```lua
shop.RemoveItem(shop, item)
```

Removes an item from the buy list of a shop. The shop reads the list at the next visit.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `shop` | any | Yes |  | The shop. A shop number from 1 to 999 or the table shop.Add returns. |
| `item` | [ITEM_](../enums/item.md) member, db.item row or integer | Yes |  | The item, or the table db.item:Add returns. |

