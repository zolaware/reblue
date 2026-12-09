# map library

This page lists the functions of the map library.

## map.GetInfo

```lua
map.GetInfo()
```

Returns the identity of the current map.

| Return type | Meaning |
|---|---|
| [MapInfo](../structs/MapInfo.md) or nil | The identity of the current map. |
| string or nil | The reason when no map is loaded, 'map.GetInfo works while a map is loaded'. |

## map.AddNPC

```lua
map.AddNPC(definition)
```

Adds an NPC entry. Inside an OnPreMapLoaded hook or a scene script file function the entry joins the map being built. Elsewhere it joins the loaded map.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `definition` | [NPCDefinition](../structs/NPCDefinition.md) | Yes |  | The NPC to add. |

| Return type | Meaning |
|---|---|
| [Entity](../classes/Entity.md) or nil | The entity of the added entry, or nil when it was not added. |
| string or nil | The reason when the entry was not added, such as 'map.AddNPC works inside an OnPreMapLoaded hook, or on a loaded map with no map change running'. |

## map.AddLink

```lua
map.AddLink(definition)
```

Adds a link entry to the map being built.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `definition` | [LinkDefinition](../structs/LinkDefinition.md) | Yes |  | The link to add. |

| Return type | Meaning |
|---|---|
| [Entity](../classes/Entity.md) or nil | The entity of the added entry, or nil when it was not added. |
| string or nil | The reason outside an OnPreMapLoaded hook or a scene script file function, or when the map has no room for the entry. |

## map.AddZone

```lua
map.AddZone(definition)
```

Adds a zone entry to the map being built.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `definition` | [ZoneDefinition](../structs/ZoneDefinition.md) | Yes |  | The zone to add. |

| Return type | Meaning |
|---|---|
| [Entity](../classes/Entity.md) or nil | The entity of the added entry, or nil when it was not added. |
| string or nil | The reason outside an OnPreMapLoaded hook or a scene script file function, or when the map has no room for the entry. |

## map.AddTeam

```lua
map.AddTeam(definition)
```

Adds an enemy team to the map being built.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `definition` | [TeamDefinition](../structs/TeamDefinition.md) | Yes |  | The enemies of the new team. |

| Return type | Meaning |
|---|---|
| [Team](../classes/Team.md) or nil | The added team, or nil when it was not added. |
| string or nil | The reason outside an OnPreMapLoaded hook or a scene script file function, or when the map has no room for the team. |

## map.AddEnemy

```lua
map.AddEnemy(definition)
```

Adds an enemy entry to the map being built.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `definition` | [EnemyDefinition](../structs/EnemyDefinition.md) | Yes |  | The enemy entry to add. |

| Return type | Meaning |
|---|---|
| [Entity](../classes/Entity.md) or nil | The entity of the added entry, or nil when it was not added. |
| string or nil | The reason outside an OnPreMapLoaded hook or a scene script file function, or when the map has no room for the entry. |

## map.Remove

```lua
map.Remove(entity)
```

Removes an entry from the map. On the loaded map it removes only an NPC that map.AddNPC added.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `entity` | Entity or integer | Yes |  | The entity. An integer is an entity id. |

| Return type | Meaning |
|---|---|
| boolean | True when the entry was removed. |
| string or nil | The reason for a stock entry on a loaded map, 'map.Remove works on a stock entry inside an OnPreMapLoaded hook or a scene script file function'. |

## map.GetEntity

```lua
map.GetEntity(entity)
```

Returns the entity of an entry of the map.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `entity` | Entity or integer | Yes |  | The entity. An integer is an entity id. |

| Return type | Meaning |
|---|---|
| [Entity](../classes/Entity.md) or nil | The entity, or nil when the map has no entry with that id. |
| string or nil | The reason when no map is loaded, 'map.GetEntity works while a map is loaded'. |

## map.GetEntities

```lua
map.GetEntities()
```

Returns the entities of every entry of the map.

| Return type | Meaning |
|---|---|
| table | A list of Entity handles. |

## map.GetLocations

```lua
map.GetLocations([stem])
```

Returns the pickup points of a map.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `stem` | string | No |  | The name of a town, indoor or dungeon map, such as bg01_01. The map does not have to be loaded. nil reads the loaded map. |

| Return type | Meaning |
|---|---|
| table or nil | A list of ItemLocation tables, one per pickup point. A search point with no flag is excluded. |
| string or nil | The reason when no map is loaded, the name is not a town, indoor or dungeon map, or the map has no scene file. |

## map.GetNames

```lua
map.GetNames()
```

Returns the map names map.GetLocations takes. No map has to be loaded.

| Return type | Meaning |
|---|---|
| table | A list of the names of every town, indoor and dungeon map, in the order of the game's map table. A map map.GetLocations refuses is excluded. |

## map.ShowMessage

```lua
map.ShowMessage(message, [count])
```

Shows text, or an item as obtained, in the message window of an item pickup. The message waits until the user walks the field with no script, event or other window running. Messages show one at a time, and at most eight wait.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `message` | string, ITEM_ member, db.item row or integer | Yes |  | The text, or the item to show as obtained. Text is at most one window of three rows. |
| `count` | integer | No | `1` | The number of the item the window names. 1 to 99. Only with an item. |

| Return type | Meaning |
|---|---|
| boolean | True when the message waits to show. |
| string or nil | The reason when the message does not wait to show, such as 'map.ShowMessage holds 8 waiting messages at most'. |

## map.Clear

```lua
map.Clear([type])
```

Removes entries from the map being built.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `type` | [ENTITY_TYPE_](../enums/entity_type.md) member or integer | No |  | The type of the entries to remove. nil removes every entry except ENTITY_TYPE_WARP entries. |

| Return type | Meaning |
|---|---|
| number or nil | The number of entries removed. |
| string or nil | The reason outside an OnPreMapLoaded hook or a scene script file function. |

## map.AddModel

```lua
map.AddModel(path, [options])
```

Adds a model to the loaded field map.

| Argument | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `path` | string | Yes |  | The model path. |
| `options` | table | No |  | A table with position, rotation and scale. position and rotation are Vectors that default to 0. scale is a number or a Vector and defaults to 1. |

| Return type | Meaning |
|---|---|
| [Model](../classes/Model.md) or nil | The handle of the added model, or nil when the map cannot take it. |
| string or nil | The reason when no field map is loaded, the map is loading, or the game could not add the model. |

## map.GetModels

```lua
map.GetModels()
```

Returns every model that map.AddModel added.

| Return type | Meaning |
|---|---|
| table | A list of Model handles. |

