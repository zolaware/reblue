# ItemLocation

A pickup point. OnPostItemAdded receives it and map.GetLocations returns it.

| Field | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `key` | string | No |  | The id of the pickup point, the same in every run, such as bg01_01/chest/12. |
| `source` | [ITEM_SOURCE_](../enums/item_source.md) member | No |  | The kind of pickup point. |
| `map` | string | No |  | The name of the map the point is on. |
| `entry` | integer | No |  | The id of the scene entry that adds the items, for a chest or a scene script. |
| `enemy` | integer | No |  | The id of the enemy row, for a steal. |
| `var` | integer | No |  | The script variable the point sets when it is taken, as game.GetScriptVar takes it. |
| `value` | integer | No |  | The value of var at or above which the point is taken. |
| `flag` | integer | No |  | The script flag the point sets when it is taken, as game.GetScriptFlag takes it. |
| `item` | db.item row | No |  | The item the point adds. nil for a point that adds gold, medals or nothing, or reads its item from a script variable. |
| `shop` | integer | No |  | The number of the shop that sells the item, for a shop. The key is then `shop/<shop>/<item` id>. |
| `kind` | [SEARCH_KIND_](../enums/search_kind.md) member | No |  | What a search point holds in the map data. A fill from OnPreSearchPointExamined does not change it. nil for any other source. |

