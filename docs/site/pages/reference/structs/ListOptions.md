# ListOptions

The table Dialog:List takes. It sets the items of the list menu and how each row reads.

| Field | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `items` | list of any | Yes |  | The items of the list. 1 to 2000 values of any kind. |
| `title` | string | No |  | The text at the top of the list. |
| `label` | function | No |  | The function that returns the text of a row. It receives the item and its position. When nil, a string or number item is its own text, and a table or row item shows its name. |
| `value` | function | No |  | The function that returns the text at the right of a row, in the number font. It receives the item and its position. A nil result shows none. |
| `enabled` | function | No |  | The function that returns false to gray out a row. It receives the item and its position. The user cannot pick a gray row. |
| `description` | function | No |  | The function that returns the text under the list, at most two lines. It receives the item and its position, and runs when the cursor first reaches the row. |
| `start` | integer | No | `1` | The position the cursor starts on. 1 to the number of items. |
| `confirm` | string | No | `Select` | The footer text of the confirm button. |
| `cancel` | string | No | `Back` | The footer text of the cancel button. |

