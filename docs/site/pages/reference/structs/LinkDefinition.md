# LinkDefinition

The table map.AddLink takes. A link looks like a treasure chest.

| Field | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `position` | Vector or table | Yes |  | Where the entry stands. A Vector, a table with x, y and z, or a list of three numbers. |
| `facing` | number | No | `0` | The angle the entry faces, in degrees. A finite number. |
| `on_open` | function | No |  | The function that runs when the user opens the link. |

