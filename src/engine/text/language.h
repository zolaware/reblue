/**
 * @file    engine/text/language.h
 * @brief   The language declarations BD parsed out of bd_boot.ini, plus the BD
 *          locale names the rest of the host maps onto.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#pragma once

#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include <rex/types.h>
#include <rex/utility.h>

#include "core/i18n.h"

namespace bd::engine {

// A BD locale id, in BD's own numbering. Anything that tests a locale spells it
// with these rather than restating the order.
enum LocaleId : u32 {
  kLocaleJP = 0,
  kLocaleUS,
  kLocaleDE,
  kLocaleFR,
  kLocaleES,
  kLocaleIT,
  kLocaleKR,
  kLocaleTW,
  kLocaleCN,
  kLocalePO,
};

inline constexpr u32 kLocaleCount = kLocalePO + 1;

static_assert(I18N::kLocales.size() == kLocaleCount);
static_assert(I18N::kLocales[kLocaleUS].lower == "us");
static_assert(I18N::kLocales[kLocaleCN].lower == "cn");

class Locale {
public:
  Locale() = default;
  explicit Locale(u32 id) : id_(id) {}

  // XLanguage id (1..10, host side) mapped through the engine's
  // g_xLangToBdLocaleJumpOffsets. Out of range gives US, the [DefaultLanguage]
  // the shipped bd_boot.ini names.
  static Locale FromXLanguage(u32 xlang);

  u32 Id() const { return id_; }

  const char *Code() const;      // "US", empty out of range
  const char *CodeLower() const; // "us", as the game spells it on disk
  std::string_view Name() const; // "English", "Unknown" out of range

  bool operator==(const Locale &) const = default;

private:
  u32 id_ = 0;
};

class Language {
public:
  Language() = default;

  // False until bd_boot.ini has been parsed, i.e. no locale is declared.
  explicit operator bool() const;

  Locale Current() const; // g_bdLocaleId, what the engine latched
  Locale Default() const; // [DefaultLanguage]
  bool IsAvailable(Locale l) const;
  u32 AvailableMask() const; // bit i set means locale i is on [Language]

  // bd_boot.ini [Voice], the voice tracks the disc carries. The game's own
  // VoiceType numbers this list from one, so VoiceLocale takes it that way.
  i32 VoiceCount() const;
  Locale VoiceLocale(i32 voiceType) const;
  i32 MovieVoiceType(i32 voiceType) const;
};

enum class LanguageAddResult { Canceled, Missing, NothingNew, Failed, Picked };
enum class LanguageJobOutcome { Running, Done, Canceled, Failed };

// Adds and removes game languages from disc images, on a worker thread. The
// installer registers the implementation through Set. Without one, nothing is
// offered and nothing changes.
class LanguageJob : public rex::NonCopyable {
public:
  static LanguageJob &Get();
  static void Set(LanguageJob &job);

  virtual LanguageAddResult AddSources(std::string &detail);
  virtual void ClearSources() {}

  virtual size_t OfferCount() const { return 0; }
  virtual std::string OfferName(int) const { return {}; }
  virtual std::string OfferKinds(int) const { return {}; }
  virtual std::string OfferMovies() const { return {}; }

  virtual bool Start(const std::vector<bool> &accepted, bool movies,
                     std::string &detail);
  virtual bool Remove(const std::filesystem::path &, std::string,
                      std::string) {
    return false;
  }

  virtual std::string Status() const { return {}; }
  virtual int Percent() const { return -1; }
  virtual bool Cancelable() const { return false; }
  virtual LanguageJobOutcome Poll(std::string &) {
    return LanguageJobOutcome::Done;
  }
  virtual void RequestCancel() {}
  virtual void Cancel() {}

  virtual bool Changed() const { return false; }
  virtual void ResetChanged() {}

protected:
  LanguageJob() = default;
  virtual ~LanguageJob() = default;
};

} // namespace bd::engine
