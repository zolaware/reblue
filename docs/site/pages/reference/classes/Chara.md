# Chara

This page lists the methods of Chara.

## Chara:IsValid

```lua
Chara:IsValid()
```

Reports whether the handle refers to a character.

| Return type | Meaning |
|---|---|
| boolean | True while the handle refers to a character. |

## Chara:GetSide

```lua
Chara:GetSide()
```

Returns the side the character fights on.

| Return type | Meaning |
|---|---|
| SIDE or nil | The side of the character, or nil when the character no longer exists. |

## Chara:GetHP

```lua
Chara:GetHP()
```

Returns the HP of the character.

| Return type | Meaning |
|---|---|
| number or nil | The hit points, or nil when the character no longer exists. |

## Chara:GetMaxHP

```lua
Chara:GetMaxHP()
```

Returns the maximum HP of the character.

| Return type | Meaning |
|---|---|
| number or nil | The maximum hit points, or nil when the character no longer exists. |

## Chara:GetAttack

```lua
Chara:GetAttack()
```

Returns the attack of the character.

| Return type | Meaning |
|---|---|
| number or nil | The attack, or nil when the character no longer exists. |

## Chara:GetDefense

```lua
Chara:GetDefense()
```

Returns the defense of the character.

| Return type | Meaning |
|---|---|
| number or nil | The defense, or nil when the character no longer exists. |

## Chara:GetPos

```lua
Chara:GetPos()
```

Returns the position of the character.

| Return type | Meaning |
|---|---|
| [Vector](../classes/Vector.md) or nil | The position, or nil when the character no longer exists. |

## Chara:IsKO

```lua
Chara:IsKO()
```

Reports whether the character is knocked out.

| Return type | Meaning |
|---|---|
| boolean or nil | True when the character is knocked out, or nil when it no longer exists. |

## Chara:GetStatus

```lua
Chara:GetStatus()
```

Returns the status bits of the character.

| Return type | Meaning |
|---|---|
| number or nil | The status bits, or nil when the character no longer exists. |

## Chara:HasAbility

```lua
Chara:HasAbility([ability])
```

Reports whether an ability is in effect on the character.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `ability` | any | No |  | The ability. A db.ability row or the table db.ability:Add returns. |

| Return type | Meaning |
|---|---|
| boolean or nil | True when the ability is in effect on the character, or nil when the character no longer exists. |

## Chara:Popup

```lua
Chara:Popup(fields)
```

Shows a damage number or a battle plate over the character.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `fields` | [PopupOptions](../structs/PopupOptions.md) | Yes |  | The plate or number to show, and the color of a number. |

| Return type | Meaning |
|---|---|
| boolean | True when the popup showed. False when the character no longer exists. |
| string or nil | The reason when the popup did not show, 'Chara:Popup works during a battle' or 'Chara:Popup works on a character that fights in the battle'. |

## Chara:Glow

```lua
Chara:Glow([kind])
```

Plays the glow of an HP or MP recovery on the character.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `kind` | [GLOW_](../enums/glow.md) member | No |  | The glow to show. |

| Return type | Meaning |
|---|---|
| boolean | True when the glow showed. False when the character no longer exists. |
| string or nil | The reason when the glow did not show, 'Chara:Glow works during a battle' or 'Chara:Glow works on a character that fights in the battle'. |

