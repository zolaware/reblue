/**
 * @file    engine/script/ene_emit.h
 * @brief   The engine's EneEmit and the EneTeam inside it, which holds the
 *          enemy teams of the stage's etl file.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <cstddef>
#include <span>
#include <vector>

#include <rex/types.h>

#include "engine/object.h"

namespace bd::engine {

struct SceneTeam;

struct EneTeam_t {
  /* 0x00 */ be_u32 vtable;
  /* 0x04 */ be_i32 loadState;
  /* 0x08 */ be_i32 averageWeight;
  /* 0x0C */ be_i32 unk_0xC;
  /* 0x10 */ u8 unk_0x10[0x20 - 0x10];
  /* 0x20 */ be_u32 teams;
};
static_assert(offsetof(EneTeam_t, loadState) == 0x04);
static_assert(offsetof(EneTeam_t, averageWeight) == 0x08);
static_assert(offsetof(EneTeam_t, unk_0xC) == 0x0C);
static_assert(offsetof(EneTeam_t, unk_0x10) == 0x10);
static_assert(offsetof(EneTeam_t, teams) == 0x20);
REX_STATIC_ASSERT_SIZE(EneTeam_t, 0x24);

struct EneEmit_t {
  /* 0x000 */ u8 _pad000[0xF2C];
  /* 0xF2C */ EneTeam_t team;
};
static_assert(offsetof(EneEmit_t, team) == 0xF2C);

class EneEmit : public Object {
public:
  EneEmit() = default;
  explicit EneEmit(u32 address) : Object(address) {}

  // The enemy teams the stage loaded from its etl file, in index order. Empty
  // before that load is done.
  std::vector<SceneTeam> Teams() const;

  // Replaces those teams with an etl file's bytes and has the engine link
  // them as it links a file it read. The engine reads the etl before the
  // scene, so this is how a team defined while the scene loads reaches it.
  // False before the etl load is done or when the memory could not be had.
  bool SetTeams(std::span<const u8> file);
};

} // namespace bd::engine
