# SKILL_FLAG_ constants

This page lists the SKILL_FLAG_ constants.

The constants are flag bits. A value can combine several of them.

| Constant | Value |
|---|---|
| `SKILL_FLAG_HIDES_SKILL_NAME` | 0x80 |
| `SKILL_FLAG_SKIPS_WALL_AND_REFLECT_CHECKS` | 0x400 |
| `SKILL_FLAG_SKIPS_TARGET_STATE_CHECKS` | 0x800 |
| `SKILL_FLAG_IGNORES_DEFENSE` | 0x1000 |
| `SKILL_FLAG_CAN_HIT_TARGETS_THAT_DIVE` | 0x2000 |
| `SKILL_FLAG_GOLD_WON_GROWS_BY_HP_LOST` | 0x4000 |

## Used by

- [SkillDefinition field flags](../structs/SkillDefinition.md)
- [db.skill row field flags](../db/skill.md)

