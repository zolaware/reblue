# SkillVisual

The presentation field of a SkillDefinition. It sets the motion, effects and sounds of the skill.

| Field | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `script` | [SCRIPT_LABEL_](../enums/script_label.md) member | No |  | The motion script the skill plays. A new row can give a list of script lines in place of the label. A new row needs script or script_of. |
| `script_of` | db.skill row or integer | No |  | A stock skill whose motion script the skill plays. An id is 1 or more. Only a new row without script takes it. |
| `eff_id` | integer | No | `0` | The number of the effect played on the targets. 0 or more. 0 plays effect 226. |
| `charge_id` | integer | No | `245` | The number of the effect played on the owner when the skill starts. 1 or more. |
| `charge_sub` | string | No | `a` | The variant letter of the charge_id effect. One lowercase letter. |
| `reflect_id` | integer | No | `0` | The number of the effect played after the target step. 0 or more. 0 plays none. |
| `reflect_sub` | string | No |  | The variant letter of the reflect_id effect. One lowercase letter or empty. |
| `se` | list of [CueDefinition](../structs/CueDefinition.md) | No |  | The sound cues of the skill, one per cue slot in slot order. At most five. |

