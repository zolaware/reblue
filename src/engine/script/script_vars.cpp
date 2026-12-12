/**
 * @file    engine/script/script_vars.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#include "engine/script/script_vars.h"

#include <cstddef>

#include <rex/ppc/hook.h>

#include "core/memory_helpers.h"
#include "engine/events.h"
#include "engine/game.h"
#include "engine/script/script_man_task.h"

namespace bd::engine {

namespace {

constexpr u32 kGlobalCount = ScriptVars::kGlobalCount;
constexpr u32 kFlagsPerWord = 16;
constexpr u32 kFlagWordCount = ScriptVars::kFlagMax / kFlagsPerWord + 1;
constexpr u32 kVarNothings = 2385; // lifetime Nothings-collected total

struct ScriptVars_t {
  /* 0x0000 */ be_u32 globals[kGlobalCount];
  /* 0x4000 */ be_u32 flags[kFlagWordCount];
};
static_assert(offsetof(ScriptVars_t, globals) == 0x0000);
static_assert(offsetof(ScriptVars_t, flags) == 0x4000);

} // namespace

u32 ScriptVars::Global(u32 index) const {
  const auto *self = Self<ScriptVars_t>();
  if (!self || index >= kGlobalCount)
    return 0;
  return static_cast<u32>(self->globals[index]);
}

bool ScriptVars::SetGlobal(u32 index, u32 value) {
  auto *self = Self<ScriptVars_t>();
  if (!self || index >= kGlobalCount)
    return false;
  self->globals[index] = value;
  return true;
}

bool ScriptVars::SetFlag(u32 id, u32 value) {
  auto *self = Self<ScriptVars_t>();
  if (!self || id > kFlagMax)
    return false;
  const u32 shift = 2u * (id % kFlagsPerWord);
  be_u32 &word = self->flags[id / kFlagsPerWord];
  word = (static_cast<u32>(word) & ~(3u << shift)) | ((value & 3u) << shift);
  return true;
}

u32 ScriptVars::Flag(u32 id) const {
  const auto *self = Self<ScriptVars_t>();
  if (!self || id > kFlagMax)
    return 0;
  const u32 word = static_cast<u32>(self->flags[id / kFlagsPerWord]);
  return (word >> (2u * (id % kFlagsPerWord))) & 3u;
}

u32 ScriptVars::NothingsCollected() const { return Global(kVarNothings); }

} // namespace bd::engine

// Gmk::ReactGim::vf13, the step a search point runs. One case of its collect
// switch is the joke kind that gives nothing, and its increment of the
// lifetime Nothings total is the only one in the title. That case sits inside
// a jump table with no boundary of its own, so the count is read on either
// side of the step rather than off the store.
REX_DETOUR(Gmk__ReactGim__Update, void, (u32 gimmick)) {
  const auto &game = bd::engine::Game::Get();
  const u32 before = game.ScriptManTask().Vars().NothingsCollected();
  original(gimmick);
  const u32 after = game.ScriptManTask().Vars().NothingsCollected();
  if (after > before)
    bd::engine::Events::Publish(bd::engine::NothingCollected{after});
}
