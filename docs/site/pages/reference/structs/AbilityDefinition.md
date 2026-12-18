# AbilityDefinition

The table db.ability:Add takes. The ability fills a free rank of its class.

| Field | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `class` | any | Yes |  | The class the ability belongs to. A CLASS_ member, a db.class row or a class id. |
| `key` | string | Yes |  | The name of the row inside the mod. 1 to 48 lowercase letters, digits and underscores. |
| `rank` | any | Yes |  | The class rank that grants the ability. 1 to 99. No other ability of the class can hold the rank. |
| `name` | any | Yes |  | The name the Skill screen shows, in every language. |
| `description` | string | No |  | The help line of the Skill screen. |
| `ability` | any | No |  | The ability code. An ABILITY_ member or its number. Required unless on_damage or on_damage_dealt is set. |
| `param` | any | No |  | The param of the code. Its kind depends on the code. nil is 0 for a code whose param is a number or unused. |
| `on_damage` | function | No |  | The function that runs as an OnPreDamageApplied hook for a hit whose owner has the ability equipped. |
| `on_damage_dealt` | function | No |  | The function that runs as an OnPostDamageApplied hook for a hit whose owner has the ability equipped. |

