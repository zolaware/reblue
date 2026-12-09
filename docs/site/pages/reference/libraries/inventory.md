# inventory library

This page lists the functions of the inventory library.

## inventory.GetGold

```lua
inventory.GetGold()
```

Returns the gold the party holds.

| Return type | Meaning |
|---|---|
| number or nil | The gold. |
| string or nil | The reason when no save is in play, 'inventory.GetGold works while a save is in play'. |

## inventory.GetMedals

```lua
inventory.GetMedals()
```

Returns the medals the party holds.

| Return type | Meaning |
|---|---|
| number or nil | The medals. 0 to 9999. |
| string or nil | The reason when no save is in play, 'inventory.GetMedals works while a save is in play'. |

## inventory.SetGold

```lua
inventory.SetGold(amount)
```

Sets the gold the party holds.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `amount` | integer | Yes |  | The gold to hold. 0 or more. A value above 99999999 sets 99999999. |

| Return type | Meaning |
|---|---|
| boolean | True when the gold was set. |
| string or nil | The reason when no save is in play, 'inventory.SetGold works while a save is in play'. |

## inventory.GetCount

```lua
inventory.GetCount(item)
```

Returns how many of an item the party holds.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `item` | [ITEM_](../enums/item.md) member, db.item row or integer | Yes |  | The item. |

| Return type | Meaning |
|---|---|
| number or nil | The number held, counted across every slot that holds the item. |
| string or nil | The reason when no save is in play, 'inventory.GetCount works while a save is in play'. |

## inventory.GetItems

```lua
inventory.GetItems()
```

Returns the items the party holds.

| Return type | Meaning |
|---|---|
| table | A list of tables with item, the db.item row, and count. Empty slots are excluded. |

## inventory.Add

```lua
inventory.Add(item, count)
```

Adds items to the inventory with no popup. The inventory holds at most 99 of an item. OnPreItemAdded runs first and can stop the add.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `item` | [ITEM_](../enums/item.md) member, db.item row or integer | Yes |  | The item. |
| `count` | integer | Yes |  | The number to add. 1 to 99. |

| Return type | Meaning |
|---|---|
| number or nil | The number added, 0 to count, or nil when no save is in play. When an OnPreItemAdded hook replaced the item, the number of the replacement added, 0 to the count the hook gave. |
| string or nil | The reason when fewer were added or no save is in play, such as 'inventory.Add needs a free slot'. |

## inventory.Remove

```lua
inventory.Remove(item, count)
```

Removes items from the inventory, up to the number held.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `item` | [ITEM_](../enums/item.md) member, db.item row or integer | Yes |  | The item. |
| `count` | integer | Yes |  | The number to remove. 1 to 99. |

| Return type | Meaning |
|---|---|
| number or nil | The number removed, 0 to count, or nil when no save is in play. |
| string or nil | The reason when fewer were removed, 'inventory.Remove found fewer of the item', or when no save is in play, 'inventory.Remove works while a save is in play'. |

