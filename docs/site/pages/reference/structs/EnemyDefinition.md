# EnemyDefinition

The table map.AddEnemy takes.

| Field | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `position` | Vector or table | Yes |  | Where the entry stands. A Vector, a table with x, y and z, or a list of three numbers. |
| `facing` | number | No | `0` | The angle the entry faces, in degrees. A finite number. |
| `team` | [Team](../classes/Team.md) | Yes |  | The team map.AddTeam returned for the same map. |

