/**
 * @file    platform/os_language.cpp
 * @license BSD 3-Clause, see LICENSE
 */
#include "platform/os_language.h"

#include <string>
#include <string_view>

#include <rex/string/text.h>
#include <rex/xam/language.h>

namespace bd::platform {
namespace {

using rex::kernel::XLanguage;

// The twelve languages BD ships, English first as the fallback. BD's id 10 is
// Simplified Chinese, which the SDK numbers 17.
constexpr XLanguage kEngineLanguages[] = {
    XLanguage::kEnglish,    XLanguage::kJapanese, XLanguage::kGerman,
    XLanguage::kFrench,     XLanguage::kSpanish,  XLanguage::kItalian,
    XLanguage::kKorean,     XLanguage::kTChinese, XLanguage::kPortuguese,
    XLanguage::kSChinese,   XLanguage::kPolish,   XLanguage::kRussian,
};

constexpr u32 kEngineSChinese = 10;

} // namespace

u32 DetectOsXLanguage() {
  const XLanguage language = rex::xam::GetLanguageForLocales(
      rex::platform::GetPreferredLocales(), kEngineLanguages);
  if (language == XLanguage::kSChinese)
    return kEngineSChinese;
  return static_cast<u32>(language);
}

u32 XLanguageFromCode(std::string_view code) {
  // Codes follow BD's Language Set (bd_boot.ini): US JP DE FR ES IT KR TW CN
  // PO, with common ISO aliases also accepted. Values are XLanguage ids.
  const std::string s = rex::string::utf8_lower_ascii(code.substr(0, 7));
  if (s == "us" || s == "en")
    return 1;
  if (s == "jp" || s == "ja")
    return 2;
  if (s == "de")
    return 3;
  if (s == "fr")
    return 4;
  if (s == "es")
    return 5;
  if (s == "it")
    return 6;
  if (s == "kr" || s == "ko")
    return 7;
  if (s == "tw")
    return 8;
  if (s == "po" || s == "pt")
    return 9;
  if (s == "cn")
    return 10;
  return 0;
}
} // namespace bd::platform
