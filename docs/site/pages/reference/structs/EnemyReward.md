# EnemyReward

One entry of the drops or steals list of an EnemyDefinition.

| Field | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `item` | any | Yes |  | The item. An ITEM_ member, a db.item row, the table db.item:Add returns or an item id. In the drops list, 1000 to 1005 name a category instead of an item. |
| `rate` | integer | Yes |  | The weight of the entry. 0 or more. |

