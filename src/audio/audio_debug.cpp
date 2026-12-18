/**
 * @file    audio/audio_debug.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause - see LICENSE
 */
#include "core/cvar_table.h"
#include "core/logging.h"

#include <mutex>
#include <unordered_map>

#include <rex/ppc/hook.h>
#include <rex/logging/log_category.h>
#include <rex/types.h>

namespace bd::audio {
namespace {

std::mutex g_freqScaleMutex;
std::unordered_map<u32, f32> g_lastFreqScale;

// Voices hold a steady ratio for long stretches, so only transitions are logged.
void LogFreqScale(u32 self, f32 scale) {
  std::lock_guard lk(g_freqScaleMutex);
  auto [it, inserted] = g_lastFreqScale.try_emplace(self, scale);
  if (!inserted && it->second == scale)
    return;
  it->second = scale;
  if (scale != 1.0f)
    REXBD_INFO("FreqScale voice={:08X} scale={:.5f}", self, scale);
}

} // namespace
} // namespace bd::audio

// bdSoundBankPlayCue(bank, cueIndex, mode, param, cb) -> cue handle (0 = fail,
// otherwise the cue slot's serial). Cue names appear in the on-screen cue
// monitor, and this log provides the timeline.
REX_DETOUR(bdSoundBankPlayCue, u32,
           (u32 bank, u32 cueIndex, u32 mode, u32 param, u32 callback)) {
  const u32 cue_index = cueIndex & 0xFFFF;
  const u32 handle = original(bank, cueIndex, mode, param, callback);
  if (bd::cvars::Get().audio_log.Get())
    REXBD_INFO("PlayCue bank={:08X} idx={} mode={} handle={:08X}", bank, cue_index,
            mode, handle);
  return handle;
}

// XAUDIO::CSourceStream::SetFrequencyScale(this, float). Pitch ratio actually
// applied to a voice. Classifies whine as authored/RPC pitch vs decode
// artifact.
REX_DETOUR(CSourceStream_SetFrequencyScale, u32, (u32 self, f32 scale)) {
  const u32 result = original(self, scale);
  if (!bd::cvars::Get().audio_log.Get())
    return result;

  bd::audio::LogFreqScale(self, scale);
  return result;
}
