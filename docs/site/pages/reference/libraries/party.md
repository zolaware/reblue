# party library

This page lists the functions of the party library.

## party.GetMembers

```lua
party.GetMembers()
```

Returns every member of the party.

| Return type | Meaning |
|---|---|
| table | A list of Member handles. Empty when no party exists. |

## party.GetMember

```lua
party.GetMember([index])
```

Returns the party member for a character or a party position.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `index` | [CHARA_](../enums/chara.md) member or integer | No |  | The character, or a position in the party. A position counts from 1. |

| Return type | Meaning |
|---|---|
| [Member](../classes/Member.md) or nil | The member, or nil when the party has no such member. |
| string or nil | The reason when no save is in play, 'party.GetMember works while a save is in play'. |

## party.GetLeader

```lua
party.GetLeader()
```

Returns the member that leads the party.

| Return type | Meaning |
|---|---|
| [Member](../classes/Member.md) or nil | The leader, or nil when the party has no leader. |
| string or nil | The reason when no save is in play, 'party.GetLeader works while a save is in play'. |

## party.HasMember

```lua
party.HasMember([member])
```

Reports whether the party has a member in a slot.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `member` | [CHARA_](../enums/chara.md) member or integer | No |  | The slot. A Member, a CHARA_ member or a slot id. |

| Return type | Meaning |
|---|---|
| boolean | True when the party has a member in that slot. |

## party.GetLowestHP

```lua
party.GetLowestHP()
```

Returns the member with the lowest HP among those with HP above 0.

| Return type | Meaning |
|---|---|
| [Member](../classes/Member.md) or nil | The member, or nil when no member has HP above 0. |
| string or nil | The reason when no save is in play, 'party.GetLowestHP works while a save is in play'. |

## party.GetAliveMembers

```lua
party.GetAliveMembers()
```

Returns every member with HP above 0.

| Return type | Meaning |
|---|---|
| table | A list of Member handles. Empty when no party exists. |

