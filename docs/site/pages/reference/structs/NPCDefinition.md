# NPCDefinition

The table map.AddNPC takes.

| Field | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `position` | Vector or table | Yes |  | Where the entry stands. A Vector, a table with x, y and z, or a list of three numbers. |
| `facing` | number | No | `0` | The angle the entry faces, in degrees. A finite number. |
| `model` | string, integer or DBRow | Yes |  | The character model. A chNNN_MM name, a model number from 1 to 99999 or a db.id_chr_table row. |
| `name` | string | No |  | The speaker name shown on the plate of the NPC's text. |
| `on_talk` | function | No |  | The function that runs when the user talks to the NPC. |
| `movement` | [MovementDefinition](../structs/MovementDefinition.md) | No |  | How the NPC wanders. nil makes the NPC stand in place. |

