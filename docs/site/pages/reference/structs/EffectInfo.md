# EffectInfo

The table a db.effect apply function receives as e.

| Field | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `value` | integer | Yes |  | The value of the row with its mode applied. |
| `duration` | integer | Yes |  | The duration of the effect row. |
| `rate` | integer | Yes |  | The chance in percent that the effect applies. |
| `source` | Chara or nil | No |  | The character that used the skill. nil for an item, a reactive row, a camp item or a passive. |
| `skill` | db.skill row | No |  | The skill that applies the effect, or nil. |
| `item` | db.item row | No |  | The item that applies the effect, or nil. |
| `in_battle` | boolean | Yes |  | True during a battle, false in the camp. |

