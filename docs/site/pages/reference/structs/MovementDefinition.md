# MovementDefinition

How an NPC wanders, as the movement field of NPCDefinition. Entity:SetMovement takes it and Entity:GetMovement returns it.

| Field | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `radius` | number | Yes |  | The radius in world units of the circle around its position that the NPC wanders in. Above 0. |
| `speed` | number | No | `1.0` | The walking speed. 1.0 to 4.0 in steps of 0.5. |
| `pause` | integer | No | `0` | The pause level between walks. 0 to 15. |

