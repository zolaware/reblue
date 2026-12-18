# SkillDefinition

The table db.skill:Add takes. A table with id changes the skill of that id, and a table with key adds a skill.

| Field | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `key` | string | For a new row |  | The name of the row inside the mod. 1 to 48 lowercase letters, digits and underscores. Required for a new row. |
| `id` | integer | No |  | The id of a stock skill to change. 1 or more. A new skill gives key instead. |
| `name` | string | For a new row |  | The skill name in every language. No tab, double quote or line break. Required for a new row. |
| `description` | string | No |  | The help line in every language. No tab, double quote or line break. |
| `command` | [COMMAND_](../enums/command.md) member | No | `COMMAND_SKILL` | The command the skill belongs to. Any member except COMMAND_SPELL. |
| `subtype` | integer | No |  | The skill subtype. 0 or more. Only an update of a stock skill takes it. |
| `usable` | list of [USABLE_](../enums/usable.md) members | No | `USABLE_BATTLE` | Where the skill can be used. |
| `target_side` | [TARGET_SIDE_](../enums/target_side.md) member | No | `TARGET_SIDE_ALL` | The side the skill targets. |
| `target_shape` | [TARGET_SHAPE_](../enums/target_shape.md) member | No | `TARGET_SHAPE_SINGLE` | The shape of the target area. |
| `reach` | [REACH_](../enums/reach.md) member | No | `REACH_SHORT_RANGE` | How far the skill reaches. |
| `mp` | integer | No | `0` | The MP cost. 0 to 999. 999 costs all MP. |
| `charge_time` | integer | No | `75` | The wait before the skill acts, where 60 is one turn. 0 or more. |
| `charge` | integer | No | `40` | The gauge timer ticks of one pass of the gauge. 0 or more. Unused with AREA_MODE_NO_CHARGE. |
| `charge_area` | integer | No | `50` | The growth at a full gauge. With AREA_MODE_AREA_GROWS, world units of target area, 0 or more. With AREA_MODE_HITS_GROW, the added hits minus 1, 0 to 99. |
| `area_mode` | [AREA_MODE_](../enums/area_mode.md) member or integer | No | `AREA_MODE_NO_CHARGE` | How the gauge works. An integer is 0 or more. |
| `flags` | list of [SKILL_FLAG_](../enums/skill_flag.md) members or integer | No | `0` | The skill flags. An integer is the flag bits, 0 to 16777215. |
| `effects` | list of [EffectDefinition](../structs/EffectDefinition.md) | No |  | The effects of the skill, applied in order. At most 12. An entry is an effect id, a db.effect row, the table db.effect:Add returns or an EffectDefinition. |
| `presentation` | [SkillVisual](../structs/SkillVisual.md) | For a new row |  | How the skill plays. Required for a new row. |

