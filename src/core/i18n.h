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
#include <filesystem>
#include <format>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>

#include <rex/kernel/types/content.h>
#include <rex/types.h>
#include <rex/utility.h>

namespace bd {

class I18N : public rex::NonCopyable {
public:
  struct LocaleInfo {
    std::string_view code;  // bd_boot.ini's spelling
    std::string_view lower; // as the game spells it on disk
    u32 xLanguage;          // what g_xLangToBdLocaleJumpOffsets maps here
    std::string_view nameKey;
  };

  // Indexed by BD locale id, the order bdParseLanguageCode fixes.
  static constexpr std::array<LocaleInfo, 10> kLocales = {{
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

  // Reads a term out of the disc's own message tables. Registered by the
  // engine, the only layer that can reach them. The installer runs without
  // one.
  using GameTermResolver =
      std::function<bool(std::string_view file, std::string_view key,
                         u32 locale, std::string &out)>;

  // The path of a file a content pack delivers, empty when none does.
  // Registered by the VFS once it has mounted the packs.
  using ContentFinder =
      std::function<std::filesystem::path(std::string_view name)>;

  static I18N &Get();

  // The kLocales row of a BD locale id, null out of range.
  static constexpr const LocaleInfo *FindLocale(u32 locale) {
    return locale < kLocales.size() ? &kLocales[locale] : nullptr;
  }

  // "English" for a BD locale id, "Unknown" out of range.
  static std::string_view LocaleName(u32 locale);

  // The engine predates kSChinese and numbers Simplified Chinese with the id
  // the SDK keeps as kSChineseDeprecated.
  static constexpr rex::kernel::XLanguage KernelLanguage(u32 xLanguage) {
    using rex::kernel::XLanguage;
    const XLanguage language = rex::kernel::ToXLanguage(xLanguage);
    return language == XLanguage::kSChineseDeprecated ? XLanguage::kSChinese
                                                      : language;
  }

  // MiB up to a gibibyte, GiB past it.
  static std::string Bytes(u64 bytes);

  // The catalog name of a lowercase language code, else the code in
  // uppercase.
  std::string LanguageName(std::string_view code);

  // BD locale ids, as bd::engine::Locale::Code spells them.
  void SetLocale(u32 locale);
  u32 Locale();

  // Clears the catalog and the game terms borrowed into it. The next lookup
  // reads them again from what the title launch mounted. The engine clears
  // its own message table cache.
  void Reload();

  // Text for a dotted key ("settings.display.vsync.label"). An unknown key
  // reads "#key", which a screenshot shows and a blank row does not.
  std::string Text(std::string_view key);

  // True when the active language has its own line for the key, without the
  // ".us" fallback Text reads. English counts its ".us" line.
  bool HasText(std::string_view key);

  // A translated format string is data, so a bad one degrades to the
  // unformatted text rather than throwing out of a draw call.
  template <typename... A> std::string Fmt(std::string_view key, A &&...args) {
    const std::string pattern = Text(key);
    try {
      return std::vformat(pattern, std::make_format_args(args...));
    } catch (const std::format_error &) {
      return pattern;
    }
  }

  void SetGameTermResolver(GameTermResolver resolver);

  // Read on the next catalog load. A catalog loaded before the packs were
  // mounted stays as it is.
  void SetContentFinder(ContentFinder finder);

private:
  struct KeyHash {
    using is_transparent = void;
    size_t operator()(std::string_view s) const {
      return std::hash<std::string_view>{}(s);
    }
  };
  struct KeyEq {
    using is_transparent = void;
    bool operator()(std::string_view a, std::string_view b) const {
      return a == b;
    }
  };
  using Catalog = std::unordered_map<std::string, std::string, KeyHash, KeyEq>;

  I18N();

  void LoadCatalog();
  const std::string &KeyMarker(std::string_view key);
  const std::string *Lookup(std::string_view key, std::string_view code);

  std::mutex mutex_;
  Catalog catalog_;
  Catalog markers_;   // "#key" strings, kept so Text can return a reference
  Catalog fallbacks_; // literal half of a borrow that did not resolve
  std::string suffixed_;
  u32 localeId_;
  GameTermResolver resolver_;
  ContentFinder finder_;
  bool loaded_ = false;
};

} // namespace bd
