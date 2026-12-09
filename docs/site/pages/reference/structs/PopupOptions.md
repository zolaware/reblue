# PopupOptions

The table Chara:Popup takes, with the plate or number the popup shows.

| Field | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `plate` | [POPUP_PLATE_](../enums/popup_plate.md) member | No |  | The plate to show in place of a number. |
| `number` | integer | No |  | The number to show. -99999999 to 99999999. Required when plate is nil, and unused when plate is set. |
| `color` | any | No | `POPUP_COLOR_DAMAGE` | The color of the number. A POPUP_COLOR_ member or an integer 0xAARRGGBB. |

