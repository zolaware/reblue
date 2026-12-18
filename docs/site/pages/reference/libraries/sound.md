# sound library

This page lists the functions of the sound library.

## sound.Play

```lua
sound.Play(cue)
```

Plays a sound cue.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `cue` | string | Yes |  | The name of a cue in the sound list. Any other name raises an error. |

| Return type | Meaning |
|---|---|
| boolean | True when the cue played. |
| string or nil | The reason when the cue did not play. It names the repeat window and the bank of the cue, such as 'sound.Play plays a cue whose bank is loaded and that did not start in the last 30 milliseconds, and 'se_mapg162' is in bank 'ae01''. |

