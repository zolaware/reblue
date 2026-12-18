/**
 * @file    installer/install_config.h
 * @brief   Persists the install record through one of three connectors.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <array>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include <rex/kernel/types/xex.h>
#include <rex/types.h>

namespace bd::installer {

// Bump when an older record can no longer be brought forward in memory.
// Read migrates what it can and stamps this on success, so a caller that sees
// anything else is holding a record it cannot use.
constexpr int kInstallSchemaVersion = 3;

inline constexpr int kDiscCount = 3;

#if REX_PLATFORM_WIN32
inline constexpr const char *kGameExecutable = "reblue.exe";
#endif

inline constexpr const char *kPortableRecordName = ".reblue_install";

enum class InstallConnector { kPortableFile, kRegistry, kConfigFile };

#if REX_PLATFORM_WIN32
inline constexpr InstallConnector kPlatformConnector =
    InstallConnector::kRegistry;
#else
inline constexpr InstallConnector kPlatformConnector =
    InstallConnector::kConfigFile;
#endif

const char *ToString(InstallConnector connector);

using SectionDigest =
    std::array<u8, sizeof(rex::kernel::XEXSecurityInfoHeader::section_digest)>;

// What every disc of one set carries: the section digest of its default.xex
// and the [Language] and [Voice] codes of its bd_boot.ini.
struct SetIdentity {
  SectionDigest digest{};
  std::vector<std::string> text;
  std::vector<std::string> voice;

  // The install record's form: the digest in hex and each list as codes
  // separated by spaces.
  struct Record {
    std::string digest;
    std::string text;
    std::string voice;
  };
  Record ToRecord() const;
  // Nothing when the digest is not 40 hex digits.
  static std::optional<SetIdentity> FromRecord(const Record &record);

  bool operator==(const SetIdentity &) const = default;
};

struct InstallConfig {
  std::filesystem::path install_root;
  std::array<std::string, kDiscCount> iso_fingerprints;
  // The set of the discs installed from, nothing when no install or repair
  // has shown it.
  std::optional<SetIdentity> disc_set;
  int schema_version = 0;
  std::string app_version;
  InstallConnector connector = kPlatformConnector;

  bool Portable() const {
    return connector == InstallConnector::kPortableFile;
  }

  // The folder that holds portable data: beside the .AppImage when APPIMAGE
  // names one, else the executable folder.
  static std::filesystem::path PortableFolder();

  // False inside a macOS app bundle, whose folder is not user data.
  static bool PortableSupported();

  // Probes the portable file in PortableFolder(), then the platform store. Nullopt
  // when neither holds a record whose install_root/game/default.xex exists.
  static std::optional<InstallConfig> Read();

  // The file that holds the record, empty for the registry.
  std::filesystem::path RecordFile() const;

  // Writes through the record's own connector, stamping this build's version.
  bool Write() const;

  // True on success or if absent.
  static bool Clear(InstallConnector connector);
};

} // namespace bd::installer
