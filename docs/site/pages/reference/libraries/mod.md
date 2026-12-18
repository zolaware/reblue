# mod library

This page lists the functions of the mod library.

## mod.GetFolder

```lua
mod.GetFolder()
```

Returns the folder name of the running mod.

| Return type | Meaning |
|---|---|
| string | The folder name of the mod. |

## mod.GetID

```lua
mod.GetID()
```

Returns the id of the running mod. The save holds the save table of the mod under this id.

| Return type | Meaning |
|---|---|
| string | The id of the mod, from mod.toml or made from its folder name. An empty string in the state of lua_run and lua_exec. |

## mod.GetName

```lua
mod.GetName()
```

Returns the name of the running mod.

| Return type | Meaning |
|---|---|
| string | The name of the mod, or its folder name when it has none. |

## mod.GetVersion

```lua
mod.GetVersion()
```

Returns the version of the running mod.

| Return type | Meaning |
|---|---|
| string | The version of the mod, or an empty string when it has none. |

## mod.GetSaveData

```lua
mod.GetSaveData()
```

Returns the save table of the running mod. The table is the same for the whole session. Every save writes it, and it is filled again when play starts, before OnSaveLoaded. The table holds tables, strings, numbers and booleans. A string key that reads as an integer cannot be saved. A save holds at most 1 MiB of the table and 32 levels of nested tables. A db row, or a table an Add returns, is saved by its key and loads back as one. A table that cannot be saved is logged, and the mod keeps the data of its last capture.

| Return type | Meaning |
|---|---|
| table or nil | The save table of the mod, or nil in the state of lua_run and lua_exec. |
| string or nil | The reason in that state, 'mod.GetSaveData works in the state of a mod, not in lua_run or lua_exec'. |

## mod.IsSaveDataValid

```lua
mod.IsSaveDataValid()
```

Reports whether the save table of the running mod can be saved.

| Return type | Meaning |
|---|---|
| boolean | True when the save table can be saved as it is. |
| string or nil | The reason when the table cannot be saved or the state is that of lua_run and lua_exec, such as 'bad: a function cannot be saved'. |

