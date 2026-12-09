# Entity

This page lists the methods of Entity.

## Entity:IsValid

```lua
Entity:IsValid()
```

Reports whether the entity exists.

| Return type | Meaning |
|---|---|
| boolean | True while the entity exists. |

## Entity:GetID

```lua
Entity:GetID()
```

Returns the id of the entity.

| Return type | Meaning |
|---|---|
| number | The entity id. |

## Entity:GetType

```lua
Entity:GetType()
```

Returns the type of the entity.

| Return type | Meaning |
|---|---|
| ENTITY_TYPE or nil | The type of the entity, or an integer for a type with no ENTITY_TYPE_ member. nil when the entity does not exist. |

## Entity:GetName

```lua
Entity:GetName()
```

Returns the speaker name of the entity.

| Return type | Meaning |
|---|---|
| string or nil | The speaker name, or nil when the entity does not exist or has no name. |

## Entity:SetName

```lua
Entity:SetName(name)
```

Sets the speaker name of an NPC entity on the map being built.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `name` | string | Yes |  | The speaker name. |

| Return type | Meaning |
|---|---|
| boolean | True when the value was set. False when the entity no longer exists. |
| string or nil | The reason on a loaded map, 'Entity:SetName works inside an OnPreMapLoaded hook or a scene script file function'. |

## Entity:GetPos

```lua
Entity:GetPos()
```

Returns the position of the entity.

| Return type | Meaning |
|---|---|
| [Vector](../classes/Vector.md) or nil | The position, or nil when the entity does not exist. |

## Entity:SetPos

```lua
Entity:SetPos(position)
```

Moves the entity.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `position` | Vector or table | Yes |  | The new position. A Vector, a table with x, y and z, or a list of three numbers. |

| Return type | Meaning |
|---|---|
| boolean | True when the value was set. False when the entity no longer exists. |
| string or nil | The reason for a carried NPC or a chest whose model has not loaded. |

## Entity:GetFacing

```lua
Entity:GetFacing()
```

Returns the angle the entity faces.

| Return type | Meaning |
|---|---|
| number or nil | The angle in degrees, or nil when the entity does not exist. |

## Entity:SetFacing

```lua
Entity:SetFacing(facing)
```

Turns the entity to an angle.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `facing` | number | Yes |  | The angle to face, in degrees. A finite number. |

| Return type | Meaning |
|---|---|
| boolean | True when the value was set. False when the entity no longer exists. |
| string or nil | The reason for a carried NPC or a chest whose model has not loaded. |

## Entity:GetModel

```lua
Entity:GetModel()
```

Returns the model number of an NPC entity.

| Return type | Meaning |
|---|---|
| number or nil | The model number, or nil when the entity is not an NPC or does not exist. |

## Entity:SetModel

```lua
Entity:SetModel(model)
```

Sets the model of an NPC entity on the map being built.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `model` | string, integer or DBRow | Yes |  | The character model. A chNNN_MM name, a model number from 1 to 99999 or a db.id_chr_table row. |

| Return type | Meaning |
|---|---|
| boolean | True when the value was set. False when the entity no longer exists. |
| string or nil | The reason on a loaded map, 'Entity:SetModel works inside an OnPreMapLoaded hook or a scene script file function'. |

## Entity:GetRadius

```lua
Entity:GetRadius()
```

Returns the radius of a zone entity.

| Return type | Meaning |
|---|---|
| number or nil | The radius, or nil when the entity is not a zone or does not exist. |

## Entity:SetRadius

```lua
Entity:SetRadius(radius)
```

Sets the radius of a zone entity on the map being built.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `radius` | number | Yes |  | The radius. Above 0. |

| Return type | Meaning |
|---|---|
| boolean | True when the value was set. False when the entity no longer exists. |
| string or nil | The reason on a loaded map, 'Entity:SetRadius works inside an OnPreMapLoaded hook or a scene script file function'. |

## Entity:GetChapters

```lua
Entity:GetChapters()
```

Returns the chapter range the entity appears in. The entity appears while game.GetChapter is within the range.

| Return type | Meaning |
|---|---|
| number or nil | The lowest chapter, or nil when the entity does not exist or has no chapter range. |
| number or nil | The highest chapter. 9999 for a range with no upper end. |

## Entity:SetChapters

```lua
Entity:SetChapters(from, to)
```

Sets the chapter range of a stock entity on the map being built.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `from` | integer | Yes |  | The lowest chapter the entity appears in. 1 to 9999. |
| `to` | integer | Yes |  | The highest chapter the entity appears in. At least from and at most 9999. 9999 means no upper end. |

| Return type | Meaning |
|---|---|
| boolean | True when the range was set. False when the entity no longer exists or has no chapter range. |
| string or nil | The reason on a loaded map, 'Entity:SetChapters works inside an OnPreMapLoaded hook or a scene script file function'. |

## Entity:SetTalkHandler

```lua
Entity:SetTalkHandler(fn)
```

Sets the function that runs when the user talks to an NPC entity.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `fn` | function | Yes |  | The function that runs when the user talks to the NPC. |

| Return type | Meaning |
|---|---|
| boolean | True when the function was set. False when the entity no longer exists. |
| string or nil | The reason on a loaded map, 'Entity:SetTalkHandler works inside an OnPreMapLoaded hook or a scene script file function'. |

## Entity:SetOpenHandler

```lua
Entity:SetOpenHandler(fn)
```

Sets the function that runs when the user opens a link entity.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `fn` | function | Yes |  | The function that runs when the user opens the link. |

| Return type | Meaning |
|---|---|
| boolean | True when the function was set. False when the entity no longer exists. |
| string or nil | The reason on a loaded map, 'Entity:SetOpenHandler works inside an OnPreMapLoaded hook or a scene script file function'. |

## Entity:SetEnterHandler

```lua
Entity:SetEnterHandler(fn)
```

Sets the function that runs when the user enters a zone entity.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `fn` | function | Yes |  | The function that runs when the user enters the zone. |

| Return type | Meaning |
|---|---|
| boolean | True when the function was set. False when the entity no longer exists. |
| string or nil | The reason on a loaded map, 'Entity:SetEnterHandler works inside an OnPreMapLoaded hook or a scene script file function'. |

## Entity:Remove

```lua
Entity:Remove()
```

Removes the entity from the map.

| Return type | Meaning |
|---|---|
| boolean | True when the entity was removed. |

## Entity:IsVisible

```lua
Entity:IsVisible()
```

Reports whether the entity is shown on the loaded map.

| Return type | Meaning |
|---|---|
| boolean or nil | True while the entity is shown, or nil when it does not exist. |
| string or nil | The reason while the map is built, 'Entity:IsVisible works on a loaded map, from OnPostMapLoaded on'. |

## Entity:Hide

```lua
Entity:Hide()
```

Hides the entity on the loaded map.

| Return type | Meaning |
|---|---|
| boolean | True when the entity was hidden. False when the entity is hidden or no longer exists. |
| string or nil | The reason while the map is built, 'Entity:Hide works on a loaded map, from OnPostMapLoaded on'. |

## Entity:Show

```lua
Entity:Show()
```

Shows the entity on the loaded map.

| Return type | Meaning |
|---|---|
| boolean | True when the entity was shown. False when the entity is shown or no longer exists. |
| string or nil | The reason while the map is built, 'Entity:Show works on a loaded map, from OnPostMapLoaded on'. |

## Entity:SetMovement

```lua
Entity:SetMovement(movement)
```

Sets how an NPC entity wanders on the loaded map.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `movement` | [MovementDefinition](../structs/MovementDefinition.md) | Yes |  | How the NPC wanders. false makes the NPC stand in place. |

| Return type | Meaning |
|---|---|
| boolean | True when the movement was set. False when the entity no longer exists. |
| string or nil | The reason while the map is built, or when the NPC cannot move. |

## Entity:GetMovement

```lua
Entity:GetMovement()
```

Returns how an NPC entity wanders on the loaded map.

| Return type | Meaning |
|---|---|
| [MovementDefinition](../structs/MovementDefinition.md) or nil | How the NPC wanders, false for an NPC that stands in place, or nil when the entity does not exist. |
| string or nil | The reason while the map is built, 'Entity:GetMovement works on a loaded map, from OnPostMapLoaded on'. |

## Entity:HasMovement

```lua
Entity:HasMovement()
```

Reports whether an NPC entity wanders on the loaded map.

| Return type | Meaning |
|---|---|
| boolean or nil | True while the NPC wanders, or nil when the entity does not exist. |
| string or nil | The reason while the map is built, 'Entity:HasMovement works on a loaded map, from OnPostMapLoaded on'. |

## Entity:IsMoving

```lua
Entity:IsMoving()
```

Reports whether an NPC entity is walking on the loaded map.

| Return type | Meaning |
|---|---|
| boolean or nil | True while the NPC walks, or nil when the entity does not exist. |
| string or nil | The reason while the map is built, 'Entity:IsMoving works on a loaded map, from OnPostMapLoaded on'. |

## Entity:MoveTo

```lua
Entity:MoveTo(position, [facing])
```

Walks an NPC entity to a position on the loaded map.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `position` | Vector or table | Yes |  | The position to walk to. A Vector, a table with x, y and z, or a list of three numbers. |
| `facing` | number | No |  | The angle the NPC faces on arrival, in degrees. A finite number. |

| Return type | Meaning |
|---|---|
| boolean | True when the NPC started walking. False when the entity no longer exists. |
| string or nil | The reason while the map is built, or when the NPC cannot walk. |

