# Hooks

This page lists every event that hook.Add takes, with the arguments that its functions receive and the values that they can return. For an event with return values, the functions after one that returns an accepted value other than nil do not run. A function that raises an error or returns a value the event does not accept is removed, and the error is logged.

## OnBattleStarted

Runs when a battle starts.

## OnBattleEnded

Runs when a battle ends.

## OnEnemySpawned

Runs when an enemy spawns.

| Argument | Type | Meaning |
|---|---|---|
| `enemy` | [Enemy](classes/Enemy.md) or nil | The enemy that spawned, or nil when it has no character. |

## OnEnemyKO

Runs when an enemy is knocked out.

| Argument | Type | Meaning |
|---|---|---|
| `enemy` | [Enemy](classes/Enemy.md) or nil | The enemy that was knocked out, or nil when it has no character. |

## OnGameOverShown

Runs when the game over screen shows.

## OnSummonStarted

Runs when a summon starts.

## OnSaveLoaded

Runs once when play starts, before any other hook of that play. A retry after a game over counts as a start. The game state and the save table of every mod are loaded from the save. The first map is not loaded yet. Member:GetPos returns nil until OnPostMapLoaded, and save.map names the map that loads next.

| Argument | Type | Meaning |
|---|---|---|
| `save` | [SaveInfo](structs/SaveInfo.md) | How play started, the status of this mod's save table, and what the save holds. |

## OnPostMapLoaded

Runs after a map loads. OnPreMapUnloaded of the map it replaces runs first.

| Argument | Type | Meaning |
|---|---|---|
| `map` | [MapInfo](structs/MapInfo.md) | The map. |

## OnPreMapUnloaded

Runs when a map unloads, before OnPostMapLoaded of the map that replaces it. When play ends, it runs for every loaded map before OnPreSaveUnloaded, and the map functions fail inside it.

| Argument | Type | Meaning |
|---|---|---|
| `map` | [MapInfo](structs/MapInfo.md) | The map. |

## OnMemberSpawned

Runs when a party member spawns.

| Argument | Type | Meaning |
|---|---|---|
| `member` | [Member](classes/Member.md) or nil | The member that spawned, or nil when it has no character. |

## OnMemberKO

Runs when a party member is knocked out.

| Argument | Type | Meaning |
|---|---|---|
| `member` | [Member](classes/Member.md) or nil | The member that was knocked out, or nil when it has no character. |

## OnNothingCollected

Runs when an examined search point holds nothing.

| Argument | Type | Meaning |
|---|---|---|
| `total` | number | The new count of search points that held nothing. |

## OnGoldChanged

Runs when a scene script changes the gold the party holds.

| Argument | Type | Meaning |
|---|---|---|
| `previous` | number | The gold before the change. |
| `current` | number | The gold after the change. |

## OnPostItemAdded

Runs after items are added to the inventory, from any source. Does not run while a save restores.

| Argument | Type | Meaning |
|---|---|---|
| `item` | [DBRow](classes/DBRow.md) or nil | The db.item row, or nil when the item has no row. |
| `count` | number | The number added. |
| `source` | ITEM_SOURCE or nil | Where the items came from. nil for a source with no ITEM_SOURCE_ member, such as the game's debug screens. |
| `location` | [ItemLocation](structs/ItemLocation.md) or nil | The pickup point the items came from, or nil when the source has none. |

## OnItemRemoved

Runs after items are removed from the inventory. Does not run while a save restores.

| Argument | Type | Meaning |
|---|---|---|
| `item` | [DBRow](classes/DBRow.md) or nil | The db.item row, or nil when the item has no row. |
| `count` | number | The number removed. |
| `source` | ITEM_SOURCE or nil | What removed the items. nil for a source with no ITEM_SOURCE_ member, such as the game's debug screens. |

## OnMemberAdded

Runs when a member joins the party.

| Argument | Type | Meaning |
|---|---|---|
| `member` | [Member](classes/Member.md) or nil | The member that joined, or nil when it has no character. |

## OnPartyLeaderChanged

Runs when the party leader changes.

| Argument | Type | Meaning |
|---|---|---|
| `leader` | [Member](classes/Member.md) or nil | The new leader, or nil when it has no character. |

## OnEventStarted

Runs when an event scene starts.

| Argument | Type | Meaning |
|---|---|---|
| `event_id` | number | The event id. |

## OnEventEnded

Runs when an event scene ends.

| Argument | Type | Meaning |
|---|---|---|
| `event_id` | number | The event id. |

## OnStaffRollStarted

Runs when the ending staff roll starts.

## OnTick

Runs once per game tick.

| Argument | Type | Meaning |
|---|---|---|
| `tick` | number | The game tick count. |

## OnPreMapLoaded

Runs while a map loads, before its entries are built. The map functions that add entries work inside it.

| Argument | Type | Meaning |
|---|---|---|
| `map` | [MapInfo](structs/MapInfo.md) | The map that loads. |

## OnPreScriptOpRun

Runs before a scene script instruction runs.

| Argument | Type | Meaning |
|---|---|---|
| `op` | [ScriptOp](structs/ScriptOp.md) | The instruction about to run. |

| Return type | Meaning |
|---|---|
| boolean | True skips the instruction. |

## OnPreItemAdded

Runs before items are added to the inventory, for every ITEM_SOURCE_ member except ITEM_SOURCE_BATTLE, ITEM_SOURCE_CAMP and ITEM_SOURCE_EQUIPMENT. Does not run while a save restores. For a shop it runs for each entry of the cart before the payment. A stopped entry costs nothing, and a replaced entry costs the listed price.

| Argument | Type | Meaning |
|---|---|---|
| `item` | [DBRow](classes/DBRow.md) or nil | The db.item row, or nil when the item has no row. |
| `count` | number | The number the source adds. |
| `source` | ITEM_SOURCE | Where the items come from. |
| `location` | [ItemLocation](structs/ItemLocation.md) or nil | The pickup point the items come from, or nil when the source has none. |

| Return type | Meaning |
|---|---|
| boolean\|ITEM\|DBRow\|integer or nil | False stops the add. True lets the add go on unchanged. An ITEM_ member, a db.item row or an item id adds that item in place of the original item. |
| integer or nil | The number of the replacement item to add. 1 to 99. nil adds the original count. |

## OnPreGoldAdded

Runs before a chest, a scene script or a search point adds gold. No other source runs it. A stopped chest or scene script skips its instruction. A stopped search point adds nothing and counts as taken.

| Argument | Type | Meaning |
|---|---|---|
| `amount` | number | The gold the source adds. |
| `source` | ITEM_SOURCE | Where the gold comes from. |
| `location` | [ItemLocation](structs/ItemLocation.md) or nil | The pickup point the gold comes from, or nil when the source has none. |

| Return type | Meaning |
|---|---|
| boolean\|integer or nil | False stops the add. True lets the add go on unchanged. An integer from 1 to 99999999 adds that much gold in place of the original amount. The gold held is at most 99999999. |

## OnPreMedalsAdded

Runs before a chest, a scene script or a search point adds medals. No other source runs it. A stopped chest or scene script skips its instruction. A stopped search point adds nothing and counts as taken.

| Argument | Type | Meaning |
|---|---|---|
| `count` | number | The medals the source adds. |
| `source` | ITEM_SOURCE | Where the medals come from. |
| `location` | [ItemLocation](structs/ItemLocation.md) or nil | The pickup point the medals come from, or nil when the source has none. |

| Return type | Meaning |
|---|---|
| boolean\|integer or nil | False stops the add. True lets the add go on unchanged. An integer from 1 to 9999 adds that many medals in place of the original count. The medals held are at most 9999. |

## OnPreSearchPointExamined

Runs when the user examines a search point that map.GetLocations lists, nothing spots included, before the game gives what the point holds. A handler can put an item or gold in the point in place of what it holds. The game gives it as from a point that holds it, and sets the flag of the point when the add succeeds. OnPreItemAdded or OnPreGoldAdded then runs with ITEM_SOURCE_SEARCH_POINT and the same location. Does not run while the point is locked.

| Argument | Type | Meaning |
|---|---|---|
| `location` | [ItemLocation](structs/ItemLocation.md) | The search point, as map.GetLocations lists it. Its item is nil for a point that holds gold, medals or nothing. |

| Return type | Meaning |
|---|---|
| boolean\|ITEM\|DBRow\|integer\|SEARCH_KIND or nil | An ITEM_ member, a db.item row or an item id puts that item in the point in place of what it holds. SEARCH_KIND_GOLD puts gold in it. True leaves the point as it is. False and the other SEARCH_KIND_ members are not accepted. |
| integer or nil | The item count or the gold amount. With an item, 1 to 99, and nil is 1. With SEARCH_KIND_GOLD, 1 to 99999999, and nil is not accepted. |

## OnPreDamageApplied

Runs for each hit before its damage applies.

| Argument | Type | Meaning |
|---|---|---|
| `target` | [Chara](classes/Chara.md) or nil | The Member or Enemy that was hit. nil for any other target. |
| `damage` | [DamageInfo](classes/DamageInfo.md) | The hit. A handler can change its stages. The value is valid only during the call. |

## OnPostDamageApplied

Runs for each hit after its damage applies.

| Argument | Type | Meaning |
|---|---|---|
| `target` | [Chara](classes/Chara.md) or nil | The Member or Enemy that was hit. nil for any other target. |
| `damage` | [DamageInfo](classes/DamageInfo.md) | The hit with its final amount. The value is valid only during the call. |

## OnPreSaveWritten

Runs before the game captures its state for a save, or for the restart point of a game over. The save goes on after an error.

## OnPreSaveUnloaded

Runs when play of a save ends, on a return to the title and before a retry after a game over. Later changes to the save table are not saved.

