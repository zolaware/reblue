/**
 * @file    engine/text/language.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#include "engine/text/language.h"

#include "core/mem.h"
#include "core/shared_globals.h"
#include "engine/state_layout.h"
#include "vfs/vfs.h"

#include <rex/ppc/context.h>
#include <rex/ppc/midasm.h>

#include <algorithm>
#include <string>
#include <vector>

namespace bd::engine {

namespace {

const std::vector<std::string> &MovieVoices() {
  static const std::vector<std::string> kMovieVoices =
      bd::vfs::BootLanguages::FromFile(
          bd::vfs::VFS::Get().Paths().Game() / "bd_boot.ini")
          .Movie();
  return kMovieVoices;
}

LanguageJob *g_languageJob = nullptr;

void RemapMovieVoice(PPCRegister &r4) {
  r4.u64 = static_cast<u32>(
      Language().MovieVoiceType(static_cast<i32>(r4.u32)));
}

} // namespace

Locale Locale::FromXLanguage(u32 xlang) {
  for (u32 id = 0; id < kLocaleCount; ++id)
    if (I18N::kLocales[id].xLanguage == xlang)
      return Locale(id);
  return Locale(kLocaleUS);
}

const char *Locale::Code() const {
  const I18N::LocaleInfo *info = I18N::FindLocale(id_);
  return info ? info->code.data() : "";
}

const char *Locale::CodeLower() const {
  const I18N::LocaleInfo *info = I18N::FindLocale(id_);
  return info ? info->lower.data() : "";
}

std::string_view Locale::Name() const { return I18N::LocaleName(id_); }

static_assert(kLocaleCount == 10, "addr::kLanguageAvailable holds ten bytes");

u32 Language::AvailableMask() const {
  const auto *avail = addr::kLanguageAvailable.TryGetHost();
  if (!avail)
    return 0;
  u32 mask = 0;
  for (u32 i = 0; i < kLocaleCount; ++i)
    if ((*avail)[i])
      mask |= 1u << i;
  return mask;
}

// An empty mask means bd_boot.ini has not been parsed yet (or is missing), not
// that the install ships no languages.
Language::operator bool() const { return AvailableMask() != 0; }

Locale Language::Current() const {
  return Locale(static_cast<u32>(
      bd::mem::global_load(bd::globals::kLocaleId)));
}

Locale Language::Default() const {
  return Locale(bd::mem::global_load(addr::kBootDefaultLocale));
}

i32 Language::VoiceCount() const {
  return bd::mem::global_load(addr::kVoiceLanguageCount);
}

Locale Language::VoiceLocale(i32 voiceType) const {
  if (voiceType < 1 || voiceType > VoiceCount())
    return Locale(kLocaleCount);
  return Locale(bd::mem::try_load<u32>(addr::kVoiceLanguages +
                                       4 * (voiceType - 1)));
}

bool Language::IsAvailable(Locale l) const {
  return l.Id() < kLocaleCount && (AvailableMask() & (1u << l.Id())) != 0;
}

i32 Language::MovieVoiceType(i32 voiceType) const {
  const auto &movies = MovieVoices();
  const auto it = std::find(movies.begin(), movies.end(),
                            VoiceLocale(voiceType).CodeLower());
  if (it == movies.end())
    return 1;
  return static_cast<i32>(it - movies.begin()) + 1;
}

LanguageJob &LanguageJob::Get() {
  static LanguageJob none;
  return g_languageJob ? *g_languageJob : none;
}

void LanguageJob::Set(LanguageJob &job) { g_languageJob = &job; }

LanguageAddResult LanguageJob::AddSources(std::string &detail) {
  detail.clear();
  return LanguageAddResult::Canceled;
}

bool LanguageJob::Start(const std::vector<bool> &, bool, std::string &detail) {
  detail.clear();
  return false;
}

} // namespace bd::engine

REX_MIDASM_HOOK(bdDemoPlayMovieVoiceHook, (PPCRegister &r4)) {
  bd::engine::RemapMovieVoice(r4);
}
REX_MIDASM_AT(bdDemoPlayMovieVoiceHook, kbdDemoPlayMovieVoiceHook, after, r4);

REX_MIDASM_HOOK(viewMovieVoiceHook, (PPCRegister &r4)) { bd::engine::RemapMovieVoice(r4); }
REX_MIDASM_AT(viewMovieVoiceHook, kviewMovieVoiceHook, after, r4);

REX_MIDASM_HOOK(bdEventSceneMovieVoiceHook, (PPCRegister &r4)) {
  bd::engine::RemapMovieVoice(r4);
}
REX_MIDASM_AT(bdEventSceneMovieVoiceHook, kbdEventSceneMovieVoiceHook, after,
              r4);
