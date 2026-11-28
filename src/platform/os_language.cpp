/**
 * @file    platform/os_language.cpp
 * @license BSD 3-Clause, see LICENSE
 */
#include "platform/os_language.h"

#include <array>
#include <string>
#include <string_view>
#include <utility>

#include <rex/string/text.h>
#include <rex/xam/language.h>

#include "core/i18n.h"

namespace bd::platform {
namespace {

using rex::kernel::XLanguage;

// The languages the engine maps, English first as the fallback.
constexpr auto kEngineLanguages = [] {
  std::array<XLanguage, i18n::kLocales.size()> out{};
  size_t n = 0;
  out[n++] = XLanguage::kEnglish;
  for (const i18n::LocaleInfo &locale : i18n::kLocales)
    if (i18n::KernelLanguage(locale.xLanguage) != XLanguage::kEnglish)
      out[n++] = i18n::KernelLanguage(locale.xLanguage);
  return out;
}();

constexpr std::pair<std::string_view, std::string_view> kISOAliases[] = {
    {"en", "us"}, {"ja", "jp"}, {"ko", "kr"}, {"pt", "po"}};

} // namespace

u32 DetectOsXLanguage() {
  const XLanguage language = rex::xam::GetLanguageForLocales(
      rex::platform::GetPreferredLocales(), kEngineLanguages);
  for (const i18n::LocaleInfo &locale : i18n::kLocales)
    if (i18n::KernelLanguage(locale.xLanguage) == language)
      return locale.xLanguage;
  return static_cast<u32>(XLanguage::kEnglish);
}

u32 XLanguageFromCode(std::string_view code) {
  std::string s = rex::string::utf8_lower_ascii(code.substr(0, 7));
  for (const auto &[alias, lower] : kISOAliases)
    if (s == alias)
      s = lower;
  for (const i18n::LocaleInfo &locale : i18n::kLocales)
    if (locale.lower == s)
      return locale.xLanguage;
  return 0;
}
} // namespace bd::platform
