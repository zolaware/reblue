# ShopGood

An entry of the buy list of ShopDefinition that sets a price.

| Field | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `item` | any | Yes |  | The item. An ITEM_ member, a db.item row, the table db.item:Add returns or an item id. |
| `price` | integer | No |  | The buy price. 0 or more. nil or 0 uses the price of the item. |

