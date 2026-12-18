/**
 * @file    core/i18n.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "core/cvar_table.h"
#include "core/i18n.h"

#include "core/app_root.h"
#include "core/logging.h"
#include "core/toml_file.h"

#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include <rex/string/text.h>
#include <rex/xam/language.h>
#include <toml++/toml.h>

#include "embedded.h"

namespace bd {
namespace {

constexpr std::string_view kGamePrefix = "@game:";

// English is both the fallback layer and a locale in its own right. Every
// catalog entry carries a locale suffix, so one key holds a ".us" line and,
// where a translator wrote one, a ".fr" line beside it.
constexpr u32 kLocaleUS = 1;
constexpr std::string_view kEnglishCode = "us";

void Flatten(const toml::table &tbl, const std::string &prefix, auto &out) {
  for (const auto &[k, v] : tbl) {
    std::string key = prefix.empty() ? std::string(k.str())
                                     : prefix + "." + std::string(k.str());
    if (const auto *sub = v.as_table())
      Flatten(*sub, key, out);
    // Empty means not translated yet, so it falls back instead of blanking.
    else if (const auto *str = v.as_string(); str && !str->get().empty())
      out[key] = str->get();
  }
}

void MergeTOML(std::string_view text, std::string_view origin, auto &out) {
  const auto parsed = ParseTOML(text, origin);
  if (!parsed) {
    REXBD_WARN("i18n {}", parsed.error().GetDescription());
    return;
  }
  Flatten(*parsed, "", out);
}

bool MergeFile(const std::filesystem::path &path, auto &out) {
  const auto parsed = LoadTOML(path);
  if (!parsed)
    return false;
  Flatten(*parsed, "", out);
  return true;
}

std::string_view CodeLower(u32 locale) {
  const I18N::LocaleInfo *info = I18N::FindLocale(locale);
  return info ? info->lower : std::string_view();
}

std::filesystem::path OverrideFolder() {
  const std::filesystem::path dir(bd::cvars::Get().lang_path.Get());
  return dir.is_absolute() ? dir : AppRootFolder() / dir;
}

} // namespace

I18N &I18N::Get() {
  static I18N instance;
  return instance;
}

I18N::I18N() : localeId_(kLocaleUS) {}

// What a missing key renders as, and what bd_i18n_keys renders everything as.
const std::string &I18N::KeyMarker(std::string_view key) {
  auto it = markers_.find(key);
  if (it == markers_.end())
    it = markers_.emplace(std::string(key), "#" + std::string(key)).first;
  return it->second;
}

void I18N::LoadCatalog() {
  catalog_.clear();
  markers_.clear();
  fallbacks_.clear();

  const std::filesystem::path delivered =
      finder_ ? finder_("localization.toml") : std::filesystem::path();
  if (MergeFile(delivered, catalog_)) {
    REXBD_INFO("i18n catalog from {}", delivered.string());
  } else {
    constexpr auto kCatalog = bd::Embedded("localization.toml");
    MergeTOML(kCatalog.text(), "localization.toml", catalog_);
  }

  MergeFile(OverrideFolder() / "localization.toml", catalog_);

  loaded_ = true;
}

// "@game:cfg_str/CFG_S0079|Cancel" takes the disc's own wording for the current
// language, falling back to the half after the bar when it cannot be read.
const std::string *I18N::Lookup(std::string_view key, std::string_view code) {
  suffixed_.assign(key).append(1, '.').append(code);

  auto it = catalog_.find(suffixed_);
  if (it == catalog_.end())
    return nullptr;
  if (!it->second.starts_with(kGamePrefix))
    return &it->second;

  std::string_view ref = it->second;
  ref.remove_prefix(kGamePrefix.size());
  std::string_view literal;
  if (const size_t bar = ref.find('|'); bar != std::string_view::npos) {
    literal = ref.substr(bar + 1);
    ref = ref.substr(0, bar);
  }

  const size_t slash = ref.find('/');
  if (resolver_ && slash != std::string_view::npos) {
    std::string text;
    if (resolver_(ref.substr(0, slash), ref.substr(slash + 1), localeId_,
                  text) &&
        !text.empty()) {
      it->second = std::move(text); // a locale change reloads the file
      return &it->second;
    }
  }

  if (literal.empty())
    return nullptr;
  auto fb = fallbacks_.find(suffixed_);
  if (fb == fallbacks_.end())
    fb = fallbacks_.emplace(suffixed_, std::string(literal)).first;
  return &fb->second;
}

void I18N::SetLocale(u32 locale) {
  {
    std::lock_guard lock(mutex_);
    if (loaded_ && locale == localeId_)
      return;
    localeId_ = locale;
    LoadCatalog();
  }
  const LocaleInfo *info = FindLocale(locale);
  REXBD_INFO("i18n locale {} ({})", info ? info->code : std::string_view(),
             LocaleName(locale));
}

std::string_view I18N::LocaleName(u32 locale) {
  const LocaleInfo *info = FindLocale(locale);
  return rex::xam::GetLanguageName(info ? KernelLanguage(info->xLanguage)
                                        : rex::kernel::XLanguage::kInvalid);
}

void I18N::Reload() {
  std::lock_guard lock(mutex_);
  loaded_ = false;
}

u32 I18N::Locale() {
  std::lock_guard lock(mutex_);
  return localeId_;
}

void I18N::SetGameTermResolver(GameTermResolver resolver) {
  std::lock_guard lock(mutex_);
  resolver_ = std::move(resolver);
  if (loaded_)
    LoadCatalog();
}

void I18N::SetContentFinder(ContentFinder finder) {
  std::lock_guard lock(mutex_);
  finder_ = std::move(finder);
}

std::string I18N::LanguageName(std::string_view code) {
  for (const LocaleInfo &locale : kLocales) {
    if (locale.lower != code)
      continue;
    std::string name = Text(locale.nameKey);
    if (!name.empty() && name.front() != '#')
      return name;
    break;
  }
  return rex::string::utf8_upper_ascii(code);
}

std::string I18N::Bytes(u64 bytes) {
  constexpr double kGiB = 1024.0 * 1024.0 * 1024.0;
  constexpr double kMiB = 1024.0 * 1024.0;
  const double b = static_cast<double>(bytes);
  if (b >= kGiB)
    return std::format("{:.2f} GiB", b / kGiB);
  return std::format("{:.1f} MiB", b / kMiB);
}

bool I18N::HasText(std::string_view key) {
  std::lock_guard lock(mutex_);
  if (!loaded_)
    LoadCatalog();
  return Lookup(key, CodeLower(localeId_)) != nullptr;
}

std::string I18N::Text(std::string_view key) {
  std::lock_guard lock(mutex_);
  if (!loaded_)
    LoadCatalog();

  if (bd::cvars::Get().i18n_keys.Get())
    return KeyMarker(key);

  const std::string_view code = CodeLower(localeId_);
  if (code != kEnglishCode)
    if (const std::string *text = Lookup(key, code))
      return *text;
  if (const std::string *text = Lookup(key, kEnglishCode))
    return *text;

  const bool first = !markers_.contains(key);
  if (first)
    REXBD_WARN("i18n missing key: {}", key);
  return KeyMarker(key);
}

} // namespace bd
