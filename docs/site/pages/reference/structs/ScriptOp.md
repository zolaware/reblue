# ScriptOp

The table OnPreScriptOpRun receives for a scene script instruction about to run.

| Field | Type | Required | Default | Meaning |
|---|---|---|---|---|
| `name` | string | No |  | The name of the opcode. |
| `opcode` | number | No |  | The opcode number. |
| `scene` | string | No |  | The name of the scene the instruction belongs to. |
| `entry` | integer | No |  | The id of the entry that runs the instruction. |
| `args` | list of any | No |  | The argument words of the instruction. Each is -2147483648 to 4294967295. A handler can change them. The instruction runs with the values the list holds when the handlers return. |

