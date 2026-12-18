/**
 * @file    installer/disc_install.h
 * @brief   Disc image and Games on Demand extraction into the game data dir.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include "installer/install_config.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <rex/filesystem/stfs.h>

#include "vfs/vfs.h"

namespace bd::installer {

inline constexpr const char *kInstallMarker = "reblue_install.marker";

inline constexpr SectionDigest kWesternReleaseSectionDigest = {
    0xF3, 0xB7, 0x0C, 0x4A, 0xBB, 0x3D, 0xB2, 0x2E, 0xD9, 0x45,
    0x06, 0x9A, 0x37, 0xD4, 0x6D, 0x41, 0xD0, 0xF3, 0xD8, 0xEE};

inline constexpr SectionDigest kJapaneseReleaseSectionDigest = {
    0x68, 0x60, 0x3C, 0x33, 0x22, 0x99, 0xB5, 0xBC, 0x5C, 0xA1,
    0x40, 0xA0, 0xBA, 0x69, 0xD3, 0x35, 0xE6, 0xDC, 0x51, 0x06};

inline constexpr SectionDigest kAsianReleaseSectionDigest = {
    0x7A, 0x17, 0x44, 0xCF, 0x88, 0xE2, 0xD8, 0x58, 0xA1, 0xC8,
    0x3F, 0x4E, 0x28, 0xF6, 0x10, 0xE8, 0xE0, 0xFE, 0x8F, 0x74};

inline constexpr std::array<SectionDigest, 2> kGameInstallSectionDigests = {
    kWesternReleaseSectionDigest, kAsianReleaseSectionDigest};

// The Japanese release lays its discs out differently.
inline constexpr std::array<SectionDigest, 2> kLanguageSourceSectionDigests = {
    kWesternReleaseSectionDigest, kAsianReleaseSectionDigest};

inline constexpr const char *kDiscLabels[kDiscCount] = {"DVD 1", "DVD 2",
                                                        "DVD 3"};

struct InstallProgress {
  std::atomic<size_t> files_done{0};
  std::atomic<size_t> files_total{0};
  std::atomic<size_t> bytes_done{0};
  std::atomic<size_t> bytes_total{0};
  std::atomic<bool> complete{false};
  std::atomic<bool> failed{false};
  std::atomic<bool> canceled{false};

  std::mutex file_mutex;
  std::string current_file;

  std::mutex error_mutex;
  std::string error_message;

  std::string GetCurrentFile() {
    std::lock_guard lock(file_mutex);
    return current_file;
  }

  void SetCurrentFile(const std::string &f) {
    std::lock_guard lock(file_mutex);
    current_file = f;
  }

  std::string GetError() {
    std::lock_guard lock(error_mutex);
    return error_message;
  }

  void SetError(const std::string &e) {
    std::lock_guard lock(error_mutex);
    error_message = e;
  }

  void Reset() {
    files_done.store(0);
    files_total.store(0);
    bytes_done.store(0);
    bytes_total.store(0);
    complete.store(false);
    failed.store(false);
    canceled.store(false);
    SetCurrentFile("");
    SetError("");
  }
};

class DiscImage {
public:
  static std::unique_ptr<DiscImage> Open(const std::filesystem::path &file);

  DiscImage(std::unique_ptr<rex::filesystem::IContainerImage> container,
            size_t content_size);
  ~DiscImage();

  const rex::filesystem::ContainerNode *Root(int disc_number) const {
    return roots_[disc_number - 1];
  }
  const rex::filesystem::IContainerImage &container() const { return *container_; }
  size_t ContentSize() const { return content_size_; }

  std::string Fingerprint(int disc_number) const;

  // The section digest of the disc's default.xex, nothing when it cannot be
  // read.
  std::optional<SectionDigest> Digest(int disc_number) const;

private:
  std::unique_ptr<rex::filesystem::IContainerImage> container_;
  std::array<const rex::filesystem::ContainerNode *, kDiscCount> roots_{};
  size_t content_size_ = 0;
};

// The discs of one install, repair or language add. Every disc of a set
// carries the same default.xex and the same bd_boot.ini, and the two Western
// sets share their default.xex. Only a repair compares its discs with the
// install. A language add never does, to let discs of one release add
// languages to an install of the other.
class DiscSet {
public:
  explicit DiscSet(std::span<const SectionDigest> allowed)
      : allowed_(allowed) {}

  // Holds a repair to the install in game: to the set its record holds, or
  // for a record without one to its default.xex and its bd_boot.ini. The
  // refusal text when a disc added before is from another set.
  std::optional<std::string>
  SetInstall(const std::filesystem::path &game,
             const std::optional<SetIdentity> &recorded);

  // Nothing when the disc is from an allowed release, from the set of the
  // install a repair targets and from the set of every disc added before it,
  // else the refusal text, empty when its default.xex cannot be read.
  std::optional<std::string> Add(const DiscImage &image, int disc_number);
  void Remove(int disc_number) { discs_[disc_number - 1].reset(); }
  void Reset() { discs_ = {}; }

  // What the install record takes: the set of the discs once every one is
  // added and, for a repair, shown to be the installed set. Else the set
  // the record holds.
  std::optional<SetIdentity> Identity() const;

private:
  // A record without a set leaves only the installed files to compare.
  struct Installed {
    std::optional<SetIdentity> recorded;
    std::optional<SectionDigest> release;
    vfs::BootLanguages languages;
  };

  enum class Match { kSame, kOther, kUnknown };

  Match Compare(const SetIdentity &disc) const;
  std::optional<std::string> InstallRefusal(const SetIdentity &disc,
                                            std::string_view name,
                                            int disc_number) const;

  std::span<const SectionDigest> allowed_;
  std::array<std::optional<SetIdentity>, kDiscCount> discs_{};
  std::optional<Installed> installed_;
};

struct LanguageChoice {
  std::string code;
  bool text = false;
  bool voice = false;
};

struct InstallSelection {
  std::vector<LanguageChoice> languages;
  bool movies = true;

  // What an install already holds, read from its bd_boot.ini and its movie
  // folder, for a repair that recopies only those.
  static InstallSelection FromInstall(const std::filesystem::path &game);
};

class Installer {
public:
  static std::thread
  RunAsync(const std::array<std::filesystem::path, kDiscCount> &sources,
           const std::filesystem::path &game_data_dest, bool repair,
           const InstallSelection &selection, InstallProgress &progress,
           bool require_complete = false);

  static std::thread AddLanguagesAsync(
      const std::array<std::filesystem::path, kDiscCount> &sources,
      const std::filesystem::path &game_data_dest,
      const InstallSelection &selection, InstallProgress &progress);

  static std::thread
  RemoveLanguageAsync(const std::filesystem::path &game_data_dest,
                      const std::string &lang, InstallProgress &progress);
};

} // namespace bd::installer
