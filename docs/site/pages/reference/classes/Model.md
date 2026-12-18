# Model

This page lists the methods of Model.

## Model:IsValid

```lua
Model:IsValid()
```

Reports whether the model exists. A model exists until its map unloads or Model:Remove removes it.

| Return type | Meaning |
|---|---|
| boolean | True while the model exists. |

## Model:GetID

```lua
Model:GetID()
```

Returns the id of the model.

| Return type | Meaning |
|---|---|
| number | The id of the model. |

## Model:GetPath

```lua
Model:GetPath()
```

Returns the path the model was added from.

| Return type | Meaning |
|---|---|
| string or nil | The path the model was added from, or nil when the model does not exist. |

## Model:IsLoaded

```lua
Model:IsLoaded()
```

Reports whether the model has loaded.

| Return type | Meaning |
|---|---|
| boolean or nil | True once the model has loaded, or nil when the model does not exist. |

## Model:GetPos

```lua
Model:GetPos()
```

Returns the position of the model.

| Return type | Meaning |
|---|---|
| [Vector](../classes/Vector.md) or nil | The value, or nil when the model does not exist. |

## Model:SetPos

```lua
Model:SetPos([position])
```

Moves the model.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `position` | Vector or table | No |  | The new position. A Vector, a table with x, y and z, or a list of three numbers. |

| Return type | Meaning |
|---|---|
| boolean | True when the value was set. False when the model does not exist. |

## Model:GetRotation

```lua
Model:GetRotation()
```

Returns the rotation of the model.

| Return type | Meaning |
|---|---|
| [Vector](../classes/Vector.md) or nil | The value, or nil when the model does not exist. |

## Model:SetRotation

```lua
Model:SetRotation([rotation])
```

Rotates the model.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `rotation` | Vector or table | No |  | The new rotation. A Vector, a table with x, y and z, or a list of three numbers. |

| Return type | Meaning |
|---|---|
| boolean | True when the value was set. False when the model does not exist. |

## Model:GetScale

```lua
Model:GetScale()
```

Returns the scale of the model.

| Return type | Meaning |
|---|---|
| [Vector](../classes/Vector.md) or nil | The value, or nil when the model does not exist. |

## Model:SetScale

```lua
Model:SetScale([scale])
```

Scales the model.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `scale` | number, Vector or table | No |  | The new scale. A finite number sets the same scale on every axis. A Vector, a table with x, y and z, or a list of three numbers sets each axis. |

| Return type | Meaning |
|---|---|
| boolean | True when the value was set. False when the model does not exist. |

## Model:Remove

```lua
Model:Remove()
```

Removes the model from the map.

| Return type | Meaning |
|---|---|
| boolean | True when the model was removed. False when the model does not exist. |

