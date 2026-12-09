# ZoneDefinition

The table map.AddZone takes. A zone runs its function once per visit.

| Field | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `position` | Vector or table | Yes |  | Where the entry stands. A Vector, a table with x, y and z, or a list of three numbers. |
| `radius` | number | Yes |  | The radius of the zone. Above 0. |
| `on_enter` | function | No |  | The function that runs when the user enters the zone. |

