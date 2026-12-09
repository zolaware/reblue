/**
 * @file    engine/sfx.h
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 * @license     BSD 3-Clause - see LICENSE
 */

#pragma once

#include <cstddef>
#include <string>
#include <string_view>

#include <rex/kernel/memory_view.h>
#include <rex/ppc/hook.h>
#include <rex/ppc/stack.h>
#include <rex/types.h>

#include "core/guest_global.h"
#include "core/memory_helpers.h"

REX_IMPORT(__imp__bdPlaySoundEffect, PlaySoundEffect, u32(u32));
REX_IMPORT(__imp__bdSoundEffectIdByName, SoundEffectIdByName, u32(u32));

namespace bd::engine::sfx {

	inline constexpr u32 kOpen = 0;
	inline constexpr u32 kCancel = 1;
	inline constexpr u32 kDisabled = 2;
	inline constexpr u32 kCursor = 3;
	inline constexpr u32 kToggle = 4;

	inline void Play(u32 id) {
		PlaySoundEffect(id);
	}

	inline constexpr u32 kNoCue = ~0u;
	inline constexpr size_t kCueChars = 64;

	namespace addr {
	REX_GUEST_GLOBAL(be_u32, kSoundList, 0x82DC9AAC);
	REX_GUEST_GLOBAL(be_u32, kRepeatWindow, 0x827744A0);
	} // namespace addr

	struct SoundListRecord_t {
		/* 0x00 */ char cue[0x40];
		/* 0x40 */ char cueBank[0x40];
		/* 0x80 */ char waveBank[0x40];
		/* 0xC0 */ be_u32 streaming;
		/* 0xC4 */ be_i32 reverb;
		/* 0xC8 */ u8 unk_0xC8;
		/* 0xC9 */ u8 _padC9[3];
	};
	static_assert(offsetof(SoundListRecord_t, cueBank) == 0x40);
	static_assert(offsetof(SoundListRecord_t, streaming) == 0xC0);
	static_assert(offsetof(SoundListRecord_t, unk_0xC8) == 0xC8);
	static_assert(sizeof(SoundListRecord_t) == 0xCC);

	inline constexpr u32 kFirstListedCue = 100;
	inline constexpr std::string_view kCueBankSuffix = ".xsb";

	inline u32 CueId(std::string_view cue) {
		if (cue.empty() || cue.size() >= kCueChars)
			return kNoCue;
		rex::ppc::StackFrame frame;
		return SoundEffectIdByName(frame.PushString(cue).GetGuestAddress());
	}

	inline bool PlayCueId(u32 id) {
		return PlaySoundEffect(id) != 0;
	}

	inline std::string CueBank(u32 id) {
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

	inline u32 RepeatWindow() {
		return mem::global_load(addr::kRepeatWindow);
	}

} // namespace bd::engine::sfx

// Alias for global lookup
namespace sfx = bd::engine::sfx;