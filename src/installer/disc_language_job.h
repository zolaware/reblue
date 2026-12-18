/**
 * @file    installer/disc_language_job.h
 * @brief   Adding and removing game languages from disc images, on a worker
 *          thread.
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

#include "engine/engine.h"

namespace bd::installer {

class DiscLanguageJob final : public engine::LanguageJob {
public:
  static DiscLanguageJob &Get();

  // Registers this job with the engine's config menu.
  void Init();

  engine::LanguageAddResult AddSources(std::string &detail) override;
  void ClearSources() override;

  size_t OfferCount() const override;
  std::string OfferName(int index) const override;
  std::string OfferKinds(int index) const override;
  std::string OfferMovies() const override;

  bool Start(const std::vector<bool> &accepted, bool movies,
             std::string &detail) override;
  bool Remove(const std::filesystem::path &game, std::string code,
              std::string name) override;

  std::string Status() const override;
  int Percent() const override;
  bool Cancelable() const override;
  engine::LanguageJobOutcome Poll(std::string &error) override;
  void RequestCancel() override;
  void Cancel() override;

  bool Changed() const override;
  void ResetChanged() override;

private:
  DiscLanguageJob();
  ~DiscLanguageJob() override;

  struct State;
  std::unique_ptr<State> state_;
};

} // namespace bd::installer
