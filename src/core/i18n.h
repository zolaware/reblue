/**
 * @file    core/i18n.h
 * @brief   Localized text for the host's own UI: settings, config menu,
 *          installer wizard.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <array>
#include <format>
#include <functional>
#include <string>
#include <string_view>

#include <rex/kernel/types/content.h>
#include <rex/types.h>

namespace bd::i18n {

struct LocaleInfo {
  std::string_view code;  // bd_boot.ini's spelling
  std::string_view lower; // as the game spells it on disk
  u32 xLanguage;          // what g_xLangToBdLocaleJumpOffsets maps here
  std::string_view nameKey;
};

// Indexed by BD locale id, the order bdParseLanguageCode fixes.
inline constexpr std::array<LocaleInfo, 10> kLocales = {{
    {"JP", "jp", 2, "locale.jp"},
    {"US", "us", 1, "locale.us"},
    {"DE", "de", 3, "locale.de"},
    {"FR", "fr", 4, "locale.fr"},
    {"ES", "es", 5, "locale.es"},
    {"IT", "it", 6, "locale.it"},
    {"KR", "kr", 7, "locale.kr"},
    {"TW", "tw", 8, "locale.tw"},
    {"CN", "cn", 10, "locale.cn"},
    {"PO", "po", 9, "locale.po"},
}};

// The engine predates kSChinese and numbers Simplified Chinese with the id the
// SDK keeps as kSChineseDeprecated.
constexpr rex::kernel::XLanguage KernelLanguage(u32 xLanguage) {
  using rex::kernel::XLanguage;
  const XLanguage language = rex::kernel::ToXLanguage(xLanguage);
  return language == XLanguage::kSChineseDeprecated ? XLanguage::kSChinese
                                                    : language;
}

// The catalog name of a lowercase language code, else the code in uppercase.
std::string LanguageName(std::string_view code);

// BD locale ids, as bd::engine::Locale::Code spells them.
void SetLocale(u32 locale);
u32 CurrentLocale();

// Clears the catalog and the borrowed game terms. The next lookup reads them
// again from what the title launch mounted.
void Reload();

// The locale the guest latched from bd_boot.ini, else the bd_language cvar,
// else the OS. Safe before the guest exists, which is how the installer picks.
void SyncLocale();

// Text for a dotted key ("settings.display.vsync.label"). An unknown key reads
// "#key", which a screenshot shows and a blank row does not.
std::string Text(std::string_view key);

// True when the active language has its own line for the key, without the
// ".us" fallback Text reads. English counts its ".us" line.
bool HasText(std::string_view key);

// A translated format string is data, so a bad one degrades to the unformatted
// text rather than throwing out of a draw call.
template <typename... A> std::string Fmt(std::string_view key, A &&...args) {
  const std::string pattern = Text(key);
  try {
    return std::vformat(pattern, std::make_format_args(args...));
  } catch (const std::format_error &) {
    return pattern;
  }
}

// MiB up to a gibibyte, GiB past it.
std::string Bytes(u64 bytes);

// Reads a term out of the disc's own message tables. Registered by the engine,
// the only layer that can reach them. The installer runs without one.
using GameTermResolver = std::function<bool(
    std::string_view file, std::string_view key, u32 locale, std::string &out)>;
void SetGameTermResolver(GameTermResolver resolver);

} // namespace bd::i18n
