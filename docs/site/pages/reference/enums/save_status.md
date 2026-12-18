# SAVE_STATUS_ constants

This page lists the SAVE_STATUS_ constants.

| Constant | Value | Meaning |
|---|---|---|
| `SAVE_STATUS_OK` | 0 | The table holds what this mod last wrote for this save, or play started as a new game. |
| `SAVE_STATUS_MISSING` | 1 | The save holds no table of this mod, such as a save made before the mod was added. The table starts empty. |
| `SAVE_STATUS_STALE` | 2 | The save changed after this mod last wrote its table, such as a save made while the mod was turned off. The table holds what the mod last wrote. |

## Used by

- [SaveInfo field status](../structs/SaveInfo.md)

