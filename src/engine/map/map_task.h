/**
 * @file    engine/map/map_task.h
 * @brief   The field map task and the PartsLocate tasks under it, each one a
 *          model, light, collision or effect the map's own task tree loads,
 *          draws and frees.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#pragma once

#include <array>
#include <optional>
#include <string>

#include <rex/types.h>

#include "engine/task.h"

namespace bd::engine {

using ModelMatrix = std::array<f32, 16>;

// The parts of the map's default light that a blend between two areas of the
// map writes. The direction is pitch and yaw in radians.
struct AreaLight {
  f32 ambient[3];
  f32 diffuse[3];
  f32 direction[2];
};

class PartsLocate : public Task {
public:
  PartsLocate() = default;
  explicit PartsLocate(u32 address) : Task(address) {}

  // Whether the part has finished its own load.
  bool IsReady() const;

  PartsLocate Next() const;

  // Writes the model's world matrix and has the engine rebuild its bones. The
  // engine does not keep the matrix between frames, so a caller that moves a
  // part writes it again each frame. False when the part has no model yet.
  bool SetTransform(const ModelMatrix &matrix);

  // Composes the matrix the engine would build for a position, a rotation in
  // degrees and a scale. False when the engine has no memory for it.
  static bool BuildTransform(const Vec3 &position, const Vec3 &rotation,
                             const Vec3 &scale, ModelMatrix &out);

  // Before the title launches.
  static void AttachTitle();

  // After the title unloaded. Clears the matrix scratch address.
  static void DetachTitle();
};

class MapTask : public Task {
public:
  MapTask() = default;
  explicit MapTask(u32 address) : Task(address) {}

  // Whether the map and every part it lists have finished loading.
  bool IsLoaded() const;

  PartsLocate FirstPart() const;

  // Whether the part is on the map's parts list.
  bool Lists(const PartsLocate &part) const;

  // The default light while the map blends it to the light of another area,
  // which its update does once per tick. Empty when no blend runs.
  std::optional<AreaLight> BlendingLight() const;

  void SetLight(const AreaLight &light);

  // Takes a path in the engine's own spelling, as ModelPath returns it, and
  // the name the part is known by. The engine loads, draws and frees the part
  // with the map. Empty with the reason in why when it was refused.
  PartsLocate AddModel(const std::string &enginePath, const std::string &name,
                       std::string &why);

  // Unlinks the part from the list and flags it dead. False when the part is
  // not listed.
  bool RemovePart(PartsLocate part);

  // The path a script wrote as the engine spells it. False with the reason in
  // why for a path the engine must not be given.
  static bool ModelPath(const std::string &in, std::string &out,
                        std::string &why);

private:
  u32 DefaultLight() const;
};

} // namespace bd::engine
