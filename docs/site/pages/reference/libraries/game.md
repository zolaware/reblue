# game library

This page lists the functions of the game library.

## game.GetMode

```lua
game.GetMode()
```

Returns the mode the game is in.

| Return type | Meaning |
|---|---|
| GAME_MODE | The mode the game is in. |

## game.IsLoading

```lua
game.IsLoading()
```

Reports whether the game is loading.

| Return type | Meaning |
|---|---|
| boolean | True while the game is loading. |

## game.GetScriptFlag

```lua
game.GetScriptFlag(id)
```

Returns a script flag. A flag holds two bits.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `id` | integer | Yes |  | The flag number. 0 to 9599. |

| Return type | Meaning |
|---|---|
| number or nil | The flag value. |
| string or nil | The reason when no save is in play, 'game.GetScriptFlag works while a save is in play'. |

## game.GetScriptVar

```lua
game.GetScriptVar(index)
```

Returns a global script variable.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `index` | integer | Yes |  | The variable number. 256 to 4351. |

| Return type | Meaning |
|---|---|
| number or nil | The variable value. |
| string or nil | The reason when no save is in play, 'game.GetScriptVar works while a save is in play'. |

## game.GetScriptLocalVar

```lua
game.GetScriptLocalVar(index)
```

Returns a local variable of the current scene.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `index` | integer | Yes |  | The index of the local variable of the scene. 0 to 255. |

| Return type | Meaning |
|---|---|
| number or nil | The variable value. |
| string or nil | The reason when there is no map or no local variable array, 'game.GetScriptLocalVar works while a map is loaded' or 'game.GetScriptLocalVar works on a map whose scene has local variables'. |

## game.GetPlayRecord

```lua
game.GetPlayRecord()
```

Returns the play record.

| Return type | Meaning |
|---|---|
| [PlayRecord](../structs/PlayRecord.md) or nil | The play record. |
| string or nil | The reason when no save is in play, 'game.GetPlayRecord works while a save is in play'. |

## game.GetChapter

```lua
game.GetChapter()
```

Returns the chapter, the story progress number. It is 1 at the start of a new game and rises to 1930 at the ending.

| Return type | Meaning |
|---|---|
| number or nil | The chapter, or nil when no save is in play. |
| string or nil | The reason when no save is in play, 'game.GetChapter works while a save is in play'. |

## game.GetDisc

```lua
game.GetDisc()
```

Returns the disc the save screen shows for the game in play.

| Return type | Meaning |
|---|---|
| number or nil | The disc, 1 to 3, or nil when no save is in play. |
| string or nil | The reason when no save is in play, 'game.GetDisc works while a save is in play'. |

## game.GetSaveInfo

```lua
game.GetSaveInfo()
```

Returns what the save in play holds, as OnSaveLoaded receives it.

| Return type | Meaning |
|---|---|
| [SaveInfo](../structs/SaveInfo.md) or nil | The SaveInfo of the session in play. |
| string or nil | The reason outside a session, 'game.GetSaveInfo works from OnSaveLoaded until OnPreSaveUnloaded'. |

## game.SetScriptFlag

```lua
game.SetScriptFlag(id, value)
```

Sets a script flag to the low two bits of the value.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `id` | integer | Yes |  | The flag number. 0 to 9599. |
| `value` | integer | Yes |  | The value to write. -2147483648 to 4294967295. |

| Return type | Meaning |
|---|---|
| boolean | True when the flag was set. |
| string or nil | The reason when no save is in play, 'game.SetScriptFlag works while a save is in play'. |

## game.SetScriptVar

```lua
game.SetScriptVar(index, value)
```

Sets a global script variable.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `index` | integer | Yes |  | The variable number. 256 to 4351. |
| `value` | integer | Yes |  | The value to write. -2147483648 to 4294967295. |

| Return type | Meaning |
|---|---|
| boolean | True when the variable was set. |
| string or nil | The reason when no save is in play, 'game.SetScriptVar works while a save is in play'. |

## game.SetScriptLocalVar

```lua
game.SetScriptLocalVar(index, value)
```

Sets a local variable of the current scene.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `index` | integer | Yes |  | The index of the local variable of the scene. 0 to 255. |
| `value` | integer | Yes |  | The value to write. -2147483648 to 4294967295. |

| Return type | Meaning |
|---|---|
| boolean | True when the variable was set. |
| string or nil | The reason when there is no map or no local variable array, 'game.SetScriptLocalVar works while a map is loaded' or 'game.SetScriptLocalVar works on a map whose scene has local variables'. |

## game.IsLocationTaken

```lua
game.IsLocationTaken(location)
```

Reports whether a pickup point is taken. Works for a point on any map while a save is in play.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `location` | [ItemLocation](../structs/ItemLocation.md) | Yes |  | The pickup point. |

| Return type | Meaning |
|---|---|
| boolean | True when the point is taken. |
| string or nil | The reason when no save is in play, 'game.IsLocationTaken works while a save is in play'. |

## game.SetLocationTaken

```lua
game.SetLocationTaken(location, taken)
```

Marks a chest or a search point taken or not taken. A chest on the loaded map keeps its look until the map loads again.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `location` | [ItemLocation](../structs/ItemLocation.md) | Yes |  | The chest or search point. |
| `taken` | boolean | Yes |  | True marks the point taken, false marks it not taken. |

| Return type | Meaning |
|---|---|
| boolean | True when the state was written. |
| string or nil | The reason when it was not, 'game.SetLocationTaken works on a chest or a search point' for another source, or 'game.SetLocationTaken works while a save is in play'. |

