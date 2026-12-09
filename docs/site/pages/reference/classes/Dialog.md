# Dialog

This page lists the methods of Dialog.

## Dialog:Battle

```lua
Dialog:Battle([enemy])
```

Starts a battle with an enemy and waits for it to end.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `enemy` | Entity or integer | No |  | The enemy entry. An integer is an enemy entry id. |

| Return type | Meaning |
|---|---|
| BATTLE_RESULT or nil | The result of the battle, or nil when the battle did not run. |
| string or nil | The reason outside the entry function that received the Dialog, 'Dialog:Battle works inside the entry function that received the Dialog, while that function runs'. |

## Dialog:Say

```lua
Dialog:Say([message], [speaker])
```

Shows message windows and waits until the user closes them.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `message` | any | No |  | The message. A message id, a string, or a list of 1 to 16 message ids and strings, one per page. |
| `speaker` | any | No |  | The speaker of a string message. An Entity of an NPC on the map, or a model as map.AddNPC takes it. A table { speaker = false } shows a blank name plate. |

| Return type | Meaning |
|---|---|
| boolean or nil | True when the call finished, or nil when the user skipped it. |
| string or nil | The reason outside the entry function that received the Dialog, `'Dialog:<method>` works inside the entry function that received the Dialog, while that function runs'. |

## Dialog:AddItem

```lua
Dialog:AddItem([item], count)
```

Adds items to the inventory with the item popup.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `item` | any | No |  | The item. An ITEM_ member, a db.item row or an item id. |
| `count` | integer | Yes |  | The number to add. 1 to 99. |

| Return type | Meaning |
|---|---|
| boolean or nil | True when the call finished, or nil when the user skipped it. |
| string or nil | The reason outside the entry function that received the Dialog, `'Dialog:<method>` works inside the entry function that received the Dialog, while that function runs'. |

## Dialog:AddGold

```lua
Dialog:AddGold(amount)
```

Adds gold to the party with the gold popup.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `amount` | integer | Yes |  | The gold to add. 1 to 99999999. |

| Return type | Meaning |
|---|---|
| boolean or nil | True when the call finished, or nil when the user skipped it. |
| string or nil | The reason outside the entry function that received the Dialog, `'Dialog:<method>` works inside the entry function that received the Dialog, while that function runs'. |

## Dialog:Wait

```lua
Dialog:Wait(frames)
```

Waits for a number of frames.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `frames` | integer | Yes |  | The number of frames to wait. 0 or more. |

| Return type | Meaning |
|---|---|
| boolean or nil | True when the call finished, or nil when the user skipped it. |
| string or nil | The reason outside the entry function that received the Dialog, `'Dialog:<method>` works inside the entry function that received the Dialog, while that function runs'. |

## Dialog:Op

```lua
Dialog:Op(name)
```

Runs one script opcode by name and waits for it to finish.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `name` | string | Yes |  | The name of the opcode. The arguments after it are its argument words, each -2147483648 to 4294967295. |

| Return type | Meaning |
|---|---|
| boolean or nil | True when the call finished, or nil when the user skipped it. |
| string or nil | The reason outside the entry function that received the Dialog, `'Dialog:<method>` works inside the entry function that received the Dialog, while that function runs'. |

## Dialog:GetEntity

```lua
Dialog:GetEntity()
```

Returns the entity the entry function runs for.

| Return type | Meaning |
|---|---|
| [Entity](../classes/Entity.md) or nil | The entity the entry function runs for. |
| string or nil | The reason outside the entry function that received the Dialog, 'Dialog:GetEntity works inside the entry function that received the Dialog, while that function runs'. |

## Dialog:Prompt

```lua
Dialog:Prompt([message], [options], [speaker])
```

Shows a message with options and waits for the user to pick one.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `message` | any | No |  | The message. A message id or a string. |
| `options` | any | No |  | The options. A list of 2 to 4 strings, or of 2 to 4 tables of a label and a function. A list of two functions, or the number 2, gives the stock Yes and No. |
| `speaker` | any | No |  | The speaker of a string message. An Entity of an NPC on the map, or a model as map.AddNPC takes it. A table { speaker = false } shows a blank name plate. |

| Return type | Meaning |
|---|---|
| number or nil | The position of the picked option, or the return value of the picked option function. nil when the user skipped the prompt. |
| string or nil | The reason outside the entry function that received the Dialog, 'Dialog:Prompt works inside the entry function that received the Dialog, while that function runs'. |

## Dialog:List

```lua
Dialog:List(spec)
```

Opens a scrolling list menu and waits for the user to pick an item.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `spec` | [ListOptions](../structs/ListOptions.md) | Yes |  | The items of the list and how each row reads. |

| Return type | Meaning |
|---|---|
| any or nil | The picked item, or nil when the user canceled the list. |
| string or nil | The reason outside the entry function that received the Dialog, 'Dialog:List works inside the entry function that received the Dialog, while that function runs'. |

## Dialog:OpenShop

```lua
Dialog:OpenShop(shop)
```

Opens the item shop window with the buy list of a shop and waits until it closes.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `shop` | any | Yes |  | The shop. A shop number from 1 to 999 or the table shop.Add returns. |

| Return type | Meaning |
|---|---|
| boolean or nil | True when the call finished, or nil when the user skipped it. |
| string or nil | The reason outside the entry function that received the Dialog, `'Dialog:<method>` works inside the entry function that received the Dialog, while that function runs'. |

