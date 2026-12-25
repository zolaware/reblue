/**
 * @file    engine/graphics/pso_predictor.h
 * @brief   Predicts the pipelines of a model while it loads, from the shader
 *          technique table and the declarations its meshes register.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <rex/types.h>

namespace bd::engine {

class PSOPredictor {
public:
  // Before the title launches.
  static void AttachTitle();

  // After the title unloaded. Clears every prediction without touching game
  // memory.
  static void DetachTitle();

  // loadRequest is true at bdBinaryModelLoadRequest entry, a fresh load that
  // drops the model's previous asset links, and false at the late technique
  // writers (vf04 inits, .mdl parse, wind params).
  static void OnModelTechniqueKnown(u32 visualVa, bool loadRequest);

  // After bdLoadModelFindOrCreate returns inside bdBinaryModelLoadRequest.
  static void OnLoadModelCreated(u32 loadModelVa, u32 visualVa);

  // Bracket bdSceneGraphBuild on the loader thread. LH_Model preloads build
  // assets with no requester yet.
  static void OnLoadBegin(u32 loadModelVa);
  static void OnLoadEnd();

  // slotVa is a declaration cache slot, stride that of stream 0.
  static void OnDeclRegistered(u32 slotVa, u8 stride);

private:
  static void Reemit();
};

} // namespace bd::engine
