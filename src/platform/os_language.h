/**
 * @file    platform/os_language.h
 * @license BSD 3-Clause, see LICENSE
 */
#pragma once

#include <rex/types.h>
#include <string>
#include <string_view>

namespace bd::platform {

// Best-effort host UI language as an engine XLanguage id (1..10, with 10 for
// Simplified Chinese). Returns 1 (English) when the host language is
// undetectable or not one the engine knows.
u32 DetectOsXLanguage();

// Parse a language code (us/en, jp/ja, de, fr, es, it, kr/ko, tw, po/pt, cn,
// case-insensitive) to an XLanguage id. Returns 0 for an unrecognized code
// (incl. "auto").
u32 XLanguageFromCode(std::string_view code);

// The XCONFIG_USER_LANGUAGE the title boots with. BD reads it once at boot.
struct UserLanguage {
  u32 xLanguage = 1;
  bool autodetected = false;
  // The code when it names no language, which boots English.
  std::string unknownCode;

  // From bd.language, a code from the install's own bd_boot.ini Language Set,
  // or 'auto' to follow the host display language.
  static UserLanguage FromSetting(std::string code);

  // Logs the language the title booted with, given the XLanguage it reads.
  void Log(u32 booted) const;
};

} // namespace bd::platform
