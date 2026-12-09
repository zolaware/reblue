# timer library

This page lists the functions of the timer library.

## timer.Simple

```lua
timer.Simple(delay, fn)
```

Calls a function once after a delay.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `delay` | number | Yes |  | The delay in seconds. 0 or more. The delay rounds up to whole game ticks, at least one. |
| `fn` | function | Yes |  | The function to call. |

## timer.Create

```lua
timer.Create(id, delay, repetitions, fn)
```

Calls a function at an interval. It replaces the timer under the same id.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `id` | string, Entity, Model, Member or Enemy | Yes |  | The id the timer is created under. |
| `delay` | number | Yes |  | The seconds between calls. 0 or more. The interval rounds up to whole game ticks, at least one. |
| `repetitions` | number | Yes |  | The number of calls. An integer, 0 or more. 0 repeats until the timer is removed. |
| `fn` | function | Yes |  | The function to call. |

## timer.Remove

```lua
timer.Remove(id)
```

Removes the timer created under an id.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `id` | string, Entity, Model, Member or Enemy | Yes |  | The id the timer was created under. |

## timer.IsActive

```lua
timer.IsActive(id)
```

Reports whether a timer is active under an id.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `id` | string, Entity, Model, Member or Enemy | Yes |  | The id the timer was created under. |

| Return type | Meaning |
|---|---|
| boolean | True when a timer exists under the id. |

