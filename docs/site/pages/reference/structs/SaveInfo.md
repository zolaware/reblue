# SaveInfo

What the save in play holds. OnSaveLoaded receives it and game.GetSaveInfo returns it.

| Field | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `start` | [SAVE_START_](../enums/save_start.md) member | No |  | How the session started. |
| `status` | [SAVE_STATUS_](../enums/save_status.md) member | No |  | The state of the save table of this mod. nil for code that lua_run or lua_exec runs. |
| `mod_version` | string | No |  | The version of this mod that wrote the save table the session started from. nil when the save holds no table of this mod, and for code that lua_run or lua_exec runs. |
| `members` | list of any | No |  | The party members in party order. |
| `items` | list of any | No |  | The items held, as inventory.GetItems returns them. |
| `gold` | integer | No |  | The gold held. |
| `medals` | integer | No |  | The medals held. |
| `chapter` | integer | No |  | The chapter, the story progress number. |
| `disc` | integer | No |  | The disc the save screen shows for the save. 1 to 3. |
| `play_time` | integer | No |  | The play time in seconds. |
| `map` | [MapInfo](../structs/MapInfo.md) | No |  | The map the session started on, with display_name. |
| `file` | [SaveFile](../structs/SaveFile.md) | No |  | The save file of the session. nil for a new game and for New Game+ until the first save. |

