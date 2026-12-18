# Vector

This page lists the constructors, fields, operators and methods of Vector.

## Constructors

### Vector

```lua
Vector(x, y, z)
```

Creates a Vector from three coordinates.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `x` | number | Yes |  | The x coordinate. A finite number. |
| `y` | number | Yes |  | The y coordinate. A finite number. |
| `z` | number | Yes |  | The z coordinate. A finite number. |

| Return type | Meaning |
|---|---|
| [Vector](../classes/Vector.md) | The new Vector. |

## Fields

| Field | Type | Meaning |
|---|---|---|
| `x` | number | The x coordinate. A finite number. Assigning any other value raises an error. |
| `y` | number | The y coordinate. A finite number. Assigning any other value raises an error. |
| `z` | number | The z coordinate. A finite number. Assigning any other value raises an error. |
| `[1]` | number | The same value as x. |
| `[2]` | number | The same value as y. |
| `[3]` | number | The same value as z. |

## Operators

| Expression | Result | Meaning |
|---|---|---|
| `Vector + Vector` | Vector | Adds the coordinates of the two Vectors. |
| `Vector - Vector` | Vector | Subtracts the coordinates of the second Vector from the first. |
| `Vector * number` | Vector | Multiplies each coordinate by the number. |
| `number * Vector` | Vector | Multiplies each coordinate by the number. |
| `Vector == Vector` | boolean | True when x, y and z are equal. A value that is not a Vector is not equal. |
| `tostring(Vector)` | string | Returns the text Vector(x, y, z) with the three coordinates. |

## Methods

### Vector:Length

```lua
Vector:Length()
```

Returns the length of the Vector.

| Return type | Meaning |
|---|---|
| number | The length of the Vector. |

### Vector:Distance

```lua
Vector:Distance([other])
```

Returns the distance from the Vector to another point.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `other` | Vector or table | No |  | The other point. A Vector, a table with x, y and z, or a list of three numbers. |

| Return type | Meaning |
|---|---|
| number | The distance between the two points. |

