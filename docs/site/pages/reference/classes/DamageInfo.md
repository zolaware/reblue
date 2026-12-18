# DamageInfo

This page lists the methods of DamageInfo.

## DamageInfo:IsValid

```lua
DamageInfo:IsValid()
```

Reports whether the hit is in progress. The handle is valid only while the function that received it runs.

| Return type | Meaning |
|---|---|
| boolean | True while the hit is in progress. |

## DamageInfo:GetOwner

```lua
DamageInfo:GetOwner()
```

Returns the character that deals the hit.

| Return type | Meaning |
|---|---|
| [Chara](../classes/Chara.md) or nil | The character that deals the hit, or nil when the hit is over. |

## DamageInfo:GetTarget

```lua
DamageInfo:GetTarget()
```

Returns the character that takes the hit.

| Return type | Meaning |
|---|---|
| [Chara](../classes/Chara.md) or nil | The character that takes the hit, or nil when the hit is over. |

## DamageInfo:GetSkill

```lua
DamageInfo:GetSkill()
```

Returns the skill that causes the hit.

| Return type | Meaning |
|---|---|
| [DBRow](../classes/DBRow.md) or nil | The db.skill row of the skill, or nil for a hit with no skill or when the hit is over. |

## DamageInfo:GetEffect

```lua
DamageInfo:GetEffect()
```

Returns the effect the hit applies.

| Return type | Meaning |
|---|---|
| [HitEffect](../structs/HitEffect.md) or nil | The effect, or nil for a hit with no effect or when the hit is over. |

## DamageInfo:IsPhysical

```lua
DamageInfo:IsPhysical()
```

Reports whether the hit is physical.

| Return type | Meaning |
|---|---|
| boolean or nil | The result, or nil when the hit is over. |

## DamageInfo:IsMagic

```lua
DamageInfo:IsMagic()
```

Reports whether the hit is magic.

| Return type | Meaning |
|---|---|
| boolean or nil | The result, or nil when the hit is over. |

## DamageInfo:GetAttributes

```lua
DamageInfo:GetAttributes()
```

Returns the attributes of the hit.

| Return type | Meaning |
|---|---|
| table or nil | A list of ATTRIBUTE_ members, or nil when the hit is over. |

## DamageInfo:GetAttributeMask

```lua
DamageInfo:GetAttributeMask()
```

Returns the attributes of the hit as bits.

| Return type | Meaning |
|---|---|
| number or nil | The attribute bits, or nil when the hit is over. |

## DamageInfo:IsCritical

```lua
DamageInfo:IsCritical()
```

Reports whether the hit is a critical hit.

| Return type | Meaning |
|---|---|
| boolean or nil | The result, or nil when the hit is over. |

## DamageInfo:GetBase

```lua
DamageInfo:GetBase()
```

Returns the base damage of the damage formula.

| Return type | Meaning |
|---|---|
| number or nil | The value, or nil when the game has not computed it for this hit or the hit is over. |

## DamageInfo:SetBase

```lua
DamageInfo:SetBase(value)
```

Sets the base damage of the damage formula.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `value` | number | Yes |  | The base damage, rounded down. A value below 0 sets 0. |

| Return type | Meaning |
|---|---|
| boolean | True when the value was set. False when the hit is over. |
| string or nil | The reason after the hit or for a value the engine has not computed, `'DamageInfo:<method>` works inside OnPreDamageApplied' or `'DamageInfo:<method>` works on a value the engine has computed for this hit'. |

## DamageInfo:GetDefense

```lua
DamageInfo:GetDefense()
```

Returns the defense of the damage formula.

| Return type | Meaning |
|---|---|
| number or nil | The value, or nil when the game has not computed it for this hit or the hit is over. |

## DamageInfo:SetDefense

```lua
DamageInfo:SetDefense(value)
```

Sets the defense of the damage formula.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `value` | number | Yes |  | The defense, rounded down. |

| Return type | Meaning |
|---|---|
| boolean | True when the value was set. False when the hit is over. |
| string or nil | The reason after the hit or for a value the engine has not computed, `'DamageInfo:<method>` works inside OnPreDamageApplied' or `'DamageInfo:<method>` works on a value the engine has computed for this hit'. |

## DamageInfo:GetPercent

```lua
DamageInfo:GetPercent()
```

Returns the percent of the damage formula.

| Return type | Meaning |
|---|---|
| number or nil | The value, or nil when the game has not computed it for this hit or the hit is over. |

## DamageInfo:SetPercent

```lua
DamageInfo:SetPercent(value)
```

Sets the percent of the damage formula.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `value` | number | Yes |  | The percent, rounded down. |

| Return type | Meaning |
|---|---|
| boolean | True when the value was set. False when the hit is over. |
| string or nil | The reason after the hit or for a value the engine has not computed, `'DamageInfo:<method>` works inside OnPreDamageApplied' or `'DamageInfo:<method>` works on a value the engine has computed for this hit'. |

## DamageInfo:GetResistance

```lua
DamageInfo:GetResistance()
```

Returns the resistance of the damage formula.

| Return type | Meaning |
|---|---|
| number or nil | The value, or nil when the game has not computed it for this hit or the hit is over. |

## DamageInfo:SetResistance

```lua
DamageInfo:SetResistance(value)
```

Sets the resistance of the damage formula.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `value` | number | Yes |  | The resistance, rounded down. |

| Return type | Meaning |
|---|---|
| boolean | True when the value was set. False when the hit is over. |
| string or nil | The reason after the hit or for a value the engine has not computed, `'DamageInfo:<method>` works inside OnPreDamageApplied' or `'DamageInfo:<method>` works on a value the engine has computed for this hit'. |

## DamageInfo:GetCriticalBonus

```lua
DamageInfo:GetCriticalBonus()
```

Returns the critical bonus of the damage formula.

| Return type | Meaning |
|---|---|
| number or nil | The value, or nil when the game has not computed it for this hit or the hit is over. |

## DamageInfo:SetCriticalBonus

```lua
DamageInfo:SetCriticalBonus(value)
```

Sets the critical bonus of the damage formula.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `value` | number | Yes |  | The critical bonus, rounded down. A value below 0 sets 0. |

| Return type | Meaning |
|---|---|
| boolean | True when the value was set. False when the hit is over. |
| string or nil | The reason after the hit or for a value the engine has not computed, `'DamageInfo:<method>` works inside OnPreDamageApplied' or `'DamageInfo:<method>` works on a value the engine has computed for this hit'. |

## DamageInfo:GetGuard

```lua
DamageInfo:GetGuard()
```

Returns the guard factor of the damage formula.

| Return type | Meaning |
|---|---|
| number or nil | The guard factor, or nil when the game has not computed it for this hit or the hit is over. |

## DamageInfo:SetGuard

```lua
DamageInfo:SetGuard(value)
```

Sets the guard factor of the damage formula.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `value` | number | Yes |  | The guard factor. A value below 0 sets 0. |

| Return type | Meaning |
|---|---|
| boolean | True when the value was set. False when the hit is over. |
| string or nil | The reason after the hit or for a value the engine has not computed, 'DamageInfo:SetGuard works inside OnPreDamageApplied' or 'DamageInfo:SetGuard works on a value the engine has computed for this hit'. |

## DamageInfo:GetAmount

```lua
DamageInfo:GetAmount()
```

Returns the damage the hit dealt.

| Return type | Meaning |
|---|---|
| number or nil | The damage dealt, or nil once the hit is over. |
| string or nil | The reason inside OnPreDamageApplied, 'DamageInfo:GetAmount works inside OnPostDamageApplied'. |

## DamageInfo:IsAbsorbed

```lua
DamageInfo:IsAbsorbed()
```

Reports whether the target absorbed the hit.

| Return type | Meaning |
|---|---|
| boolean or nil | True when the target absorbed the hit, or nil once the hit is over. |
| string or nil | The reason inside OnPreDamageApplied, 'DamageInfo:IsAbsorbed works inside OnPostDamageApplied'. |

