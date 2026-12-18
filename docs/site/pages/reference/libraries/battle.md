# battle library

This page lists the functions of the battle library.

## battle.IsActive

```lua
battle.IsActive()
```

Reports whether a battle exists.

| Return type | Meaning |
|---|---|
| boolean | True while a battle exists. |

## battle.GetGold

```lua
battle.GetGold()
```

Returns the gold the result screen pays out for the battle.

| Return type | Meaning |
|---|---|
| number or nil | The gold. |
| string or nil | The reason outside a battle, 'battle.GetGold works during a battle'. |

## battle.AddGold

```lua
battle.AddGold(amount)
```

Adds gold to the battle payout. The payout is at most 99999999.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `amount` | integer | Yes |  | The gold to add. 0 or more. |

| Return type | Meaning |
|---|---|
| boolean | True when the gold was added. |
| string or nil | The reason outside a battle, 'battle.AddGold works during a battle'. |

## battle.GetPhase

```lua
battle.GetPhase()
```

Returns the phase of the battle.

| Return type | Meaning |
|---|---|
| BATTLE_PHASE or nil | The phase, or an integer for a phase with no BATTLE_PHASE_ member. |
| string or nil | The reason outside a battle, 'battle.GetPhase works during a battle'. |

## battle.GetEnemies

```lua
battle.GetEnemies()
```

Returns the enemies in the battle.

| Return type | Meaning |
|---|---|
| table | A list of Enemy handles. Empty outside a battle. |

## battle.GetOwner

```lua
battle.GetOwner()
```

Returns the character whose action the battle is running.

| Return type | Meaning |
|---|---|
| [Chara](../classes/Chara.md) or nil | A Member or an Enemy, or nil when the actor is neither. |
| string or nil | The reason outside a battle, 'battle.GetOwner works during a battle'. |

