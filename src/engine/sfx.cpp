/**
 * @file    engine/sfx.cpp
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 * @license     BSD 3-Clause - see LICENSE
 */
#include "engine/sfx.h"

#include <rex/kernel/memory_view.h>
#include <rex/ppc/hook.h>
#include <rex/ppc/stack.h>

#include "core/guest_global.h"
#include "core/memory_helpers.h"

REX_IMPORT(__imp__bdPlaySoundEffect, PlaySoundEffect, u32(u32));
REX_IMPORT(__imp__bdSoundEffectIdByName, SoundEffectIdByName, u32(u32));

namespace bd::engine {

namespace addr {
REX_GUEST_GLOBAL(be_u32, kSoundList, 0x82DC9AAC);
REX_GUEST_GLOBAL(be_u32, kRepeatWindow, 0x827744A0);
} // namespace addr

namespace {

constexpr u32 kFirstListedCue = 100;
constexpr std::string_view kCueBankSuffix = ".xsb";

} // namespace

void SoundEffect::Play(u32 id) { PlaySoundEffect(id); }

u32 SoundEffect::CueId(std::string_view cue) {
  if (cue.empty() || cue.size() >= kCueChars)
    return kNoCue;
  rex::ppc::StackFrame frame;
  return SoundEffectIdByName(frame.PushString(cue).GetGuestAddress());
}

bool SoundEffect::PlayCueId(u32 id) { return PlaySoundEffect(id) != 0; }

std::string SoundEffect::CueBank(u32 id) {
  if (id < kFirstListedCue)
    return {};
  const u32 at = mem::global_load(addr::kSoundList) +
                 (id - kFirstListedCue) * sizeof(SoundListRecord_t);
  if (!mem::try_at<SoundListRecord_t>(at))
    return {};
  std::string bank = mem::cstr(at + offsetof(SoundListRecord_t, cueBank),
                               sizeof(SoundListRecord_t::cueBank));
  if (bank.ends_with(kCueBankSuffix))
    bank.resize(bank.size() - kCueBankSuffix.size());
  return bank;
}

u32 SoundEffect::RepeatWindow() {
  return mem::global_load(addr::kRepeatWindow);
}

} // namespace bd::engine
