/**
 * @file    engine/script/tutorials.cpp
 * @brief   Skips the SCA tutorial pages.
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "engine/script/script.h"
#include "core/cvar_table.h"
#include "engine/d2anime/anime_mouse.h"
#include "engine/settings/settings.h"

#include <rex/ppc/context.h>
#include <rex/types.h>
#include <rex/ppc/midasm.h>

namespace {

// The two groups that hold tutorials. Group 1 is the loading animation, 5 the
// story letters and 6 the warp map, all of which stay.
constexpr u32 kScaGroupTutorial = 2;
constexpr u32 kScaGroupMinigameTutorial = 3;

constexpr u32 kSkillTutorialDone = 0xFFFFFFFF;

bool TutorialsOff() { return bd::cvars::Get().disable_tutorials.Get(); }

} // namespace

// Opcode 5053, one page of an SCA sequence. Skipping the whole opcode leaves
// nothing to unwind, since the handler seizes player control and hides the
// field only once its own first state runs.
REX_MIDASM_BRANCH(bdScriptScaSkipHook, (PPCRegister &r3, u32 scriptVA)) {
  if (!TutorialsOff())
    return false;

  const u32 group = bd::engine::Script(scriptVA).CurrentOp().Group();
  if (group != kScaGroupTutorial && group != kScaGroupMinigameTutorial)
    return false;

  r3.u64 = 0;
  return true;
}
REX_MIDASM_AT(bdScriptScaSkipHook, kbdScriptScaSkipHook, before,
              kbdScriptScaSkipHook_Target, r3, r31);

REX_MIDASM_HOOK(bdScriptSkillTutorialSkipHook, (PPCRegister &r11)) {
  if (TutorialsOff())
    r11.u64 = kSkillTutorialDone;
}
REX_MIDASM_AT(bdScriptSkillTutorialSkipHook, kbdScriptSkillTutorialSkipHook,
              before, r11);

// bdScriptOpPlaySCA and bdScriptOpPlaySCAFromTable while their SCA task plays,
// and Script__Update while the skill tutorial it starts on its own plays. The
// page gate and the hold to speed up read Confirm with no AnimeMenu on the
// page.
REX_MIDASM_HOOK(bdScriptScaInputHook, ()) {
  bd::engine::MenuMouse::Get().MarkInputOwned(bd::engine::InputOwner::Menu);
}
REX_MIDASM_AT(bdScriptScaInputHook, kbdScriptScaInputHook_1, before);
REX_MIDASM_AT(bdScriptScaInputHook, kbdScriptScaInputHook_2, before);
REX_MIDASM_AT(bdScriptScaInputHook, kbdScriptScaInputHook_3, before);
