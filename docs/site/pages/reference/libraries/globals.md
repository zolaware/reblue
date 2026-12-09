# Global functions

This page lists the global values and functions.

## Values

| Value | Type | Meaning |
|---|---|---|
| `VERSION` | string | The reblue version, such as 1.4.1. |

## Functions

### print

```lua
print(...)
```

Writes the arguments to the log at info level, with the mod folder name. Each argument is converted to text, and tabs separate them.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `...` | any | No |  | The values to write. |

### load

```lua
load(chunk, [chunkname], [mode], [env])
```

Compiles Lua source text and returns it as a function.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `chunk` | any | Yes |  | The Lua source text. |
| `chunkname` | string | No | `=(load)` | The chunk name shown in error messages. |
| `mode` | any | No |  | Unused. Only text chunks load. |
| `env` | any | No |  | The value the chunk reads its globals from. nil uses the globals of the mod. |

| Return type | Meaning |
|---|---|
| function or nil | The compiled chunk, or nil when the text does not compile. |
| string or nil | The compile error, or nil when the text compiled. |

### IsValid

```lua
IsValid([value])
```

Reports whether a value is valid. A handle is valid while its object exists. nil and false are not valid, and any other value is valid.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `value` | any | No |  | The value to test. |

| Return type | Meaning |
|---|---|
| boolean | True when the value is valid. |

### require

```lua
require(name)
```

Runs `lua/<name>.lua` of the mod once and returns its result. A later call with the same name returns the result of the first call.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `name` | string | Yes |  | The module name. A dot separates folders. |

| Return type | Meaning |
|---|---|
| any | The value the module returned, or true when it returned nil. |

