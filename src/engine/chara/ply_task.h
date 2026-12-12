/**
 * @file    engine/chara/ply_task.h
 * @brief   The party member task node, one link on both the marching and the
 *          roster chains, wrapping a Player body.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#pragma once

#include <rex/types.h>

#include "engine/chara/player.h"
#include "engine/list.h"
#include "engine/task.h"

namespace bd::engine {

class PlyTask : public Task {
public:
  PlyTask() = default;
  explicit PlyTask(u32 address) : Task(address) {}

  static PlyTask FromChara(const engine::Chara &chara);

  static List<PlyTask> PartyFrom(u32 head);
  static List<PlyTask> RosterFrom(u32 head);

  Player Chara() const;

  u32 UniqueId() const;
  bool IsVisible() const;
  bool IsHidden() const;

  u32 BlinkArm() const;
  bool SetBlinkArm(u32 v);

  // The host state of the blink hold, defined in ply_task.cpp.
  struct HostState;

  // While interpolating, a blink the engine arms for one tick holds the body
  // at half alpha until the tick ends, so every frame of that tick shows it.
  void HoldBlinkAlpha();

  // Steps the ambient fade in by the frame's share of a tick.
  void RampAmbient();

  // Restores the alpha a blink hold replaced, once per tick.
  static void FlushBlinkWindow();

  // Before the title launches.
  static void AttachTitle();

  // After the title unloaded. Clears every blink hold.
  static void DetachTitle();
};

} // namespace bd::engine
