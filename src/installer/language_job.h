/**
 * @file    installer/language_job.h
 * @brief   Adding and removing game languages from disc images, on a worker
 *          thread. Without REBLUE_BUILD_INSTALLER every call is a no-op.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <cstddef>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace bd::installer {

enum class LanguageAddResult { Canceled, Missing, NothingNew, Failed, Picked };
enum class LanguageJobOutcome { Running, Done, Canceled, Failed };

class LanguageJob {
public:
  static LanguageJob &Get();

  LanguageAddResult AddSources(std::string &detail);
  void ClearSources();

  size_t OfferCount() const;
  std::string OfferName(int index) const;
  std::string OfferKinds(int index) const;
  std::string OfferMovies() const;

  bool Start(const std::vector<bool> &accepted, bool movies,
             std::string &detail);
  bool Remove(const std::filesystem::path &game, std::string code,
              std::string name);

  std::string Status() const;
  int Percent() const;
  bool Cancelable() const;
  LanguageJobOutcome Poll(std::string &error);
  void RequestCancel();
  void Cancel();

  bool Changed() const;
  void ResetChanged();

private:
  LanguageJob();
  ~LanguageJob();
  LanguageJob(const LanguageJob &) = delete;
  LanguageJob &operator=(const LanguageJob &) = delete;

  struct State;
  std::unique_ptr<State> state_;
};

} // namespace bd::installer
