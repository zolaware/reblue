# Member

This page lists the methods of Member.

Member has every method of [Chara](../classes/Chara.md).

## Member:GetSlotID

```lua
Member:GetSlotID()
```

Returns the character slot of the party member.

| Return type | Meaning |
|---|---|
| number | The slot id of the party member. |

## Member:GetName

```lua
Member:GetName()
```

Returns the name the game shows for the party member.

| Return type | Meaning |
|---|---|
| string or nil | The display name, or nil when the member no longer exists or has no name. |

## Member:GetOrder

```lua
Member:GetOrder()
```

Returns the position of the member in the party.

| Return type | Meaning |
|---|---|
| number or nil | The position in the party, or nil when the member no longer exists. |

## Member:GetLevel

```lua
Member:GetLevel()
```

Returns the level of the member.

| Return type | Meaning |
|---|---|
| number or nil | The level, or nil when the member no longer exists. |

## Member:GetClass

```lua
Member:GetClass()
```

Returns the class the member has active.

| Return type | Meaning |
|---|---|
| CLASS or nil | The active class, or nil when the member no longer exists. |

## Member:GetClassRank

```lua
Member:GetClassRank(class)
```

Returns the rank of the member in a class.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `class` | [CLASS_](../enums/class.md) member | Yes |  | The class. |

| Return type | Meaning |
|---|---|
| number or nil | The rank, 0 for a class the member has no rank in, or nil when the member no longer exists. |

## Member:GetMP

```lua
Member:GetMP()
```

Returns the MP of the member.

| Return type | Meaning |
|---|---|
| number or nil | The magic points, or nil when the member no longer exists. |

## Member:GetMaxMP

```lua
Member:GetMaxMP()
```

Returns the maximum MP of the member.

| Return type | Meaning |
|---|---|
| number or nil | The maximum magic points, or nil when the member no longer exists. |

## Member:GetStats

```lua
Member:GetStats()
```

Returns the combat stats of the member.

| Return type | Meaning |
|---|---|
| table or nil | A table with attack, defense, accuracy, magic_attack, magic_defense and agility, or nil when the member no longer exists. |

## Member:AddSkill

```lua
Member:AddSkill([skill])
```

Teaches a skill to the member.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `skill` | any | No |  | The skill. A skill id, a db.skill row or the table db.skill:Add returns. |

| Return type | Meaning |
|---|---|
| boolean | True when the member learned the skill. |
| string or nil | The reason when the skill is not in the skill table the game built. A skill defined after the table was built joins it at the next load from the title. |

## Member:RemoveSkill

```lua
Member:RemoveSkill([skill])
```

Removes a skill from the member.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `skill` | any | No |  | The skill. A skill id, a db.skill row or the table db.skill:Add returns. |

| Return type | Meaning |
|---|---|
| boolean | True when the member lost the skill. |

