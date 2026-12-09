# hook library

This page lists the functions of the hook library.

## hook.Add

```lua
hook.Add(name, id, fn)
```

Adds a function to an event under an id. It replaces the function of the event under the same id. A function that raises an error is removed.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `name` | string | Yes |  | The event name. |
| `id` | string, Entity, Model, Member or Enemy | Yes |  | The id the function is added under. With a handle, the function receives the handle before the event arguments and no longer runs once the handle is not valid. |
| `fn` | function | Yes |  | The function the event runs. |

## hook.Remove

```lua
hook.Remove(name, id)
```

Removes the function added to an event under an id.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `name` | string | Yes |  | The event name. |
| `id` | string, Entity, Model, Member or Enemy | Yes |  | The id the function was added under. |

## hook.Run

```lua
hook.Run(name, ...)
```

Runs the functions this mod added to an event, with the given values as arguments.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `name` | string | Yes |  | The event name. |
| `...` | any | No |  | The values passed to each function. |

