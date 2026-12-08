/**
 * @file    engine/script_man_task.h
 * @brief   The field scene root: the running Script, its variable block, the
 *          minimap task, and the map change the stage_warp command asks for.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#pragma once

#include <string_view>

#include <rex/types.h>

#include "engine/mini_map_task.h"
#include "engine/script.h"
#include "engine/script_vars.h"
#include "engine/task.h"

namespace bd::engine {

// Scene states of the one state machine every field and battle transition
// drives.
inline constexpr u32 kSceneStateIdle = 0;
inline constexpr u32 kSceneStateFadeOut = 2;
inline constexpr u32 kSceneStateStageTransition = 5;
inline constexpr u32 kSceneStateGameOver = 9;
inline constexpr u32 kSceneStateFadeOutDone = 11;

// No scene state at all, which is what an unresolved root reads as.
inline constexpr u32 kSceneStateNone = ~0u;

class ScriptManTask : public Task {
public:
  ScriptManTask() = default;
  explicit ScriptManTask(u32 address) : Task(address) {}

  u32 Chapter() const;
  u32 SceneState() const;

  engine::Script Script() const;
  engine::ScriptVars Vars() const;
  engine::MiniMapTask MiniMap() const;

  // The per-area block a map change clears when the area part of the stage
  // changes.
  void ClearAreaState();

  // What the camp warp writes on the task after it queues the load.
  void MarkWarpActive();

  // Warps to the stage a stem names, placing the party at a spawn entry. Any
  // thread. It parses the stem and posts the request to the engine thread,
  // which fades out and refuses anywhere but free movement on the field.
  static void RequestWarp(std::string_view stem, u32 spawn);

  // Engine thread only, from the bdMainGameStep detour ahead of the step.
  // While a warp fades, queues the load the way the camp warp does once the
  // fade is done.
  static void PollWarp();
};

} // namespace bd::engine
