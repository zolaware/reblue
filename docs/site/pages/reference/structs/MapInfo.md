# MapInfo

The identity of a map. map.GetInfo returns it and the map hooks receive it.

| Field | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `name` | string | No |  | The name of the map, such as bg99_03. |
| `category` | integer | No |  | The area type. It selects the prefix of the map name. |
| `area` | integer | No |  | The area number. |
| `sub` | integer | No |  | The sub area number. |
| `display_name` | string | No |  | The name the game shows for the map. nil in the table of a hook other than OnPostMapLoaded and OnPreMapUnloaded. |

