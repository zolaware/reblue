# bgm library

This page lists the functions of the bgm library.

## bgm.Play

```lua
bgm.Play(bgm)
```

Starts a piece of music with a fade.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `bgm` | DBRow, integer or string | Yes |  | The music. A db.bgm row, a bgm id or the name of a bgm cue. |

| Return type | Meaning |
|---|---|
| boolean | True when the change was made. |
| string or nil | The reason off the field or during a battle, 'bgm.Play works while the party is on a map' or 'bgm.Play works outside a battle'. |

## bgm.Stop

```lua
bgm.Stop([options])
```

Stops the music with a fade, or immediately.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `options` | table | No |  | Options. now = true stops the music immediately instead of fading it out. |

| Return type | Meaning |
|---|---|
| boolean | True when the change was made. |
| string or nil | The reason off the field or during a battle, 'bgm.Stop works while the party is on a map' or 'bgm.Stop works outside a battle'. |

## bgm.Restore

```lua
bgm.Restore()
```

Starts the music of the current map again.

| Return type | Meaning |
|---|---|
| boolean | True when the change was made. |
| string or nil | The reason off the field or during a battle, 'bgm.Restore works while the party is on a map' or 'bgm.Restore works outside a battle'. |

## bgm.GetCurrent

```lua
bgm.GetCurrent()
```

Returns the music the last change started.

| Return type | Meaning |
|---|---|
| [DBRow](../classes/DBRow.md) or nil | The db.bgm row, or nil when the music is stopped or fading out. |

## bgm.GetMapBGM

```lua
bgm.GetMapBGM()
```

Returns the music of the current map.

| Return type | Meaning |
|---|---|
| [DBRow](../classes/DBRow.md) or nil | The db.bgm row, or nil when the map has no music or the row does not exist. |

