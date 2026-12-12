/**
 * @file    installer/install_config.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "installer/install_config.h"

#include <charconv>
#include <filesystem>
#include <format>
#include <fstream>
#include <sstream>

#include <rex/platform/file.h>
#include <rex/platform/process.h>
#include <rex/string/text.h>
#include <rex/types.h>
#include <toml++/toml.h>

#include "core/app_root.h"
#include "core/build_info.h"
#include "core/logging.h"
#include "core/parse.h"
#include "core/toml_file.h"
#include "vfs/vfs.h"

#if REX_PLATFORM_WIN32
#include "core/windows_lean.h"
#endif

namespace bd::installer {
namespace {

namespace fs = std::filesystem;

// Every field added since schema 1 has a usable default, so an older record
// comes forward as it stands. A newer one cannot: this build has no idea what
// it left out, and leaving schema_version as written is what tells the caller.
void Migrate(InstallConfig &cfg) {
  const int stored = cfg.schema_version;
  if (stored > kInstallSchemaVersion) {
    REXBD_WARN("Install record schema {} was written by a newer build", stored);
    return;
  }
  cfg.schema_version = kInstallSchemaVersion;
  if (stored != kInstallSchemaVersion)
    REXBD_INFO("Install record migrated from schema {} to {}", stored,
            kInstallSchemaVersion);
}

bool HasGameFiles(const InstallConfig &cfg) {
  const auto default_xex =
      vfs::Paths::FromInstall(cfg.install_root).Game() / "default.xex";
  std::error_code ec;
  if (fs::exists(default_xex, ec))
    return true;
  REXBD_WARN("Install record ({}) present but {} missing, treating as uninstalled",
          ToString(cfg.connector), default_xex.string());
  return false;
}

std::optional<InstallConfig> Finish(InstallConfig cfg) {
  if (cfg.install_root.empty())
    return std::nullopt;
  Migrate(cfg);
  if (!HasGameFiles(cfg))
    return std::nullopt;
  return cfg;
}

fs::path AppImageFolder() {
#if !REX_PLATFORM_WIN32 && !REX_PLATFORM_MAC
  const auto value = rex::platform::GetEnvironmentValue("APPIMAGE");
  if (value && !value->empty()) {
    const fs::path appimage(*value);
    if (appimage.is_absolute())
      return appimage.parent_path();
  }
#endif
  return {};
}

fs::path PortableRecordPath() {
  return InstallConfig::PortableFolder() / kPortableRecordName;
}

std::string FingerprintKey(int index) {
  return "disc" + std::to_string(index + 1) + "_fingerprint";
}

constexpr const char *kSetDigestKey = "disc_set_digest";
constexpr const char *kSetTextKey = "disc_set_text";
constexpr const char *kSetVoiceKey = "disc_set_voice";

std::string JoinCodes(const std::vector<std::string> &codes) {
  std::string out;
  for (const std::string &code : codes) {
    if (!out.empty())
      out += ' ';
    out += code;
  }
  return out;
}

std::vector<std::string> SplitCodes(std::string_view text) {
  std::vector<std::string> out;
  for (const std::string_view code : rex::string::utf8_split(text, " ", true))
    out.emplace_back(code);
  return out;
}

toml::table Serialize(const InstallConfig &cfg, bool with_root) {
  toml::table t;
  if (with_root)
    t.insert("install_root", cfg.install_root.string());
  for (int i = 0; i < kDiscCount; ++i)
    t.insert(FingerprintKey(i), cfg.iso_fingerprints[i]);
  if (cfg.disc_set) {
    const SetIdentity::Record set = cfg.disc_set->ToRecord();
    t.insert(kSetDigestKey, set.digest);
    t.insert(kSetTextKey, set.text);
    t.insert(kSetVoiceKey, set.voice);
  }
  t.insert("schema_version", static_cast<i64>(kInstallSchemaVersion));
  t.insert("app_version", std::string(REBLUE_VERSION_STRING));
  return t;
}

std::optional<InstallConfig> ReadRecordFile(const fs::path &path,
                                            InstallConnector connector) {
  const auto t = LoadTOML(path);
  if (!t)
    return std::nullopt;

  InstallConfig cfg;
  cfg.connector = connector;
  cfg.install_root = (*t)["install_root"].value_or(std::string{});
  for (int i = 0; i < kDiscCount; ++i)
    cfg.iso_fingerprints[i] = (*t)[FingerprintKey(i)].value_or(std::string{});
  cfg.disc_set = SetIdentity::FromRecord(
      {(*t)[kSetDigestKey].value_or(std::string{}),
       (*t)[kSetTextKey].value_or(std::string{}),
       (*t)[kSetVoiceKey].value_or(std::string{})});
  cfg.schema_version = (*t)["schema_version"].value_or(0);
  cfg.app_version = (*t)["app_version"].value_or(std::string{});
  if (connector == InstallConnector::kPortableFile)
    cfg.install_root = path.parent_path();
  return Finish(std::move(cfg));
}

bool WriteRecordFile(const fs::path &path, const toml::table &t) {
  if (path.empty()) {
    REXBD_ERROR("Install record: neither XDG_CONFIG_HOME nor HOME is set");
    return false;
  }
  std::ostringstream text;
  text << t << '\n';
  if (auto written = rex::platform::WriteHostFile(path, text.str()); !written) {
    REXBD_ERROR("Install record: cannot write {}: {}", path.string(),
                written.error().message);
    return false;
  }
  return true;
}

bool RemoveRecordFile(const fs::path &path) {
  if (path.empty())
    return true;
  std::error_code ec;
  fs::remove(path, ec);
  return !fs::exists(path, ec);
}

#if REX_PLATFORM_WIN32

constexpr wchar_t kInstallKey[] = L"Software\\Zolaware\\reblue\\Install";
constexpr wchar_t kSetDigestValue[] = L"DiscSetDigest";
constexpr wchar_t kSetTextValue[] = L"DiscSetText";
constexpr wchar_t kSetVoiceValue[] = L"DiscSetVoice";

std::optional<std::wstring> ReadString(HKEY key, const wchar_t *name) {
  DWORD type = 0;
  DWORD size = 0;
  if (RegGetValueW(key, nullptr, name, RRF_RT_REG_SZ, &type, nullptr, &size) !=
      ERROR_SUCCESS) {
    return std::nullopt;
  }
  std::wstring out(size / sizeof(wchar_t), L'\0');
  if (RegGetValueW(key, nullptr, name, RRF_RT_REG_SZ, &type, out.data(),
                   &size) != ERROR_SUCCESS) {
    return std::nullopt;
  }
  // RegGetValueW counts the terminating null in 'size'.
  while (!out.empty() && out.back() == L'\0')
    out.pop_back();
  return out;
}

bool WriteString(HKEY key, const wchar_t *name, const std::wstring &value) {
  auto bytes = static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t));
  return RegSetValueExW(key, name, 0, REG_SZ,
                        reinterpret_cast<const BYTE *>(value.c_str()),
                        bytes) == ERROR_SUCCESS;
}

struct KeyGuard {
  HKEY k;
  ~KeyGuard() {
    if (k)
      RegCloseKey(k);
  }
};

std::optional<InstallConfig> ReadRegistry() {
  HKEY key = nullptr;
  if (RegOpenKeyExW(HKEY_CURRENT_USER, kInstallKey, 0, KEY_READ, &key) !=
      ERROR_SUCCESS) {
    return std::nullopt;
  }
  KeyGuard guard{key};

  auto root_w = ReadString(key, L"InstallRoot");
  if (!root_w || root_w->empty())
    return std::nullopt;

  InstallConfig cfg;
  cfg.install_root = *root_w;

  auto read_fp = [&](const wchar_t *name) -> std::string {
    auto w = ReadString(key, name);
    return w ? rex::string::ToUTF8(*w) : std::string{};
  };
  for (int i = 0; i < kDiscCount; ++i)
    cfg.iso_fingerprints[i] =
        read_fp((L"Disc" + std::to_wstring(i + 1) + L"Fingerprint").c_str());
  cfg.disc_set = SetIdentity::FromRecord({read_fp(kSetDigestValue),
                                          read_fp(kSetTextValue),
                                          read_fp(kSetVoiceValue)});

  if (auto sv = ReadString(key, L"SchemaVersion"))
    cfg.schema_version =
        ParseNumber<int>(rex::string::ToUTF8(*sv)).value_or(0);

  if (auto v = ReadString(key, L"AppVersion"))
    cfg.app_version = rex::string::ToUTF8(*v);
  cfg.connector = InstallConnector::kRegistry;
  return Finish(std::move(cfg));
}

bool ClearRegistry() {
  LONG status = RegDeleteTreeW(HKEY_CURRENT_USER, kInstallKey);
  if (status == ERROR_SUCCESS || status == ERROR_FILE_NOT_FOUND)
    return true;
  REXBD_ERROR("RegDeleteTreeW failed: {}", status);
  return false;
}

bool WriteRegistry(const InstallConfig &config) {
  HKEY key = nullptr;
  LONG create_status = RegCreateKeyExW(HKEY_CURRENT_USER, kInstallKey, 0,
                                       nullptr, REG_OPTION_NON_VOLATILE,
                                       KEY_WRITE, nullptr, &key, nullptr);
  if (create_status != ERROR_SUCCESS) {
    REXBD_ERROR("RegCreateKeyExW failed: {}", create_status);
    return false;
  }
  {
    KeyGuard guard{key};

    bool ok = true;
    ok &= WriteString(key, L"InstallRoot", config.install_root.wstring());
    for (int i = 0; i < kDiscCount; ++i)
      ok &= WriteString(
          key, (L"Disc" + std::to_wstring(i + 1) + L"Fingerprint").c_str(),
          rex::string::ToWideString(config.iso_fingerprints[i]));
    if (config.disc_set) {
      const SetIdentity::Record set = config.disc_set->ToRecord();
      ok &= WriteString(key, kSetDigestValue,
                        rex::string::ToWideString(set.digest));
      ok &= WriteString(key, kSetTextValue,
                        rex::string::ToWideString(set.text));
      ok &= WriteString(key, kSetVoiceValue,
                        rex::string::ToWideString(set.voice));
    } else {
      for (const wchar_t *name :
           {kSetDigestValue, kSetTextValue, kSetVoiceValue}) {
        const LONG removed = RegDeleteValueW(key, name);
        ok &= removed == ERROR_SUCCESS || removed == ERROR_FILE_NOT_FOUND;
      }
    }
    ok &= WriteString(key, L"SchemaVersion",
                      std::to_wstring(kInstallSchemaVersion));
    ok &= WriteString(key, L"AppVersion",
                      rex::string::ToWideString(REBLUE_VERSION_STRING));
    if (ok)
      return true;
    REXBD_ERROR("Failed to write one or more values to install record");
  }
  // Partial write: clear so InstallConfig::Read sees nullopt and re-runs the
  // installer.
  ClearRegistry();
  return false;
}

#else

fs::path ConfigRecordPath() {
  const auto base = bd::UserConfigFolder();
  return base.empty() ? fs::path{} : base / "install.toml";
}

#endif

} // namespace

SetIdentity::Record SetIdentity::ToRecord() const {
  Record out{.text = JoinCodes(text), .voice = JoinCodes(voice)};
  for (const u8 byte : digest)
    out.digest += std::format("{:02x}", byte);
  return out;
}

std::optional<SetIdentity> SetIdentity::FromRecord(const Record &record) {
  SetIdentity out;
  if (record.digest.size() != out.digest.size() * 2)
    return std::nullopt;
  for (size_t i = 0; i < out.digest.size(); ++i) {
    const char *first = record.digest.data() + i * 2;
    const auto parsed = std::from_chars(first, first + 2, out.digest[i], 16);
    if (parsed.ec != std::errc() || parsed.ptr != first + 2)
      return std::nullopt;
  }
  out.text = SplitCodes(record.text);
  out.voice = SplitCodes(record.voice);
  return out;
}

const char *ToString(InstallConnector connector) {
  switch (connector) {
  case InstallConnector::kPortableFile:
    return "portable file";
  case InstallConnector::kRegistry:
    return "registry";
  case InstallConnector::kConfigFile:
    return "config file";
  }
  return "unknown";
}

fs::path InstallConfig::PortableFolder() {
  if (auto folder = AppImageFolder(); !folder.empty())
    return folder;
  return rex::platform::GetExecutableFolder();
}

bool InstallConfig::PortableSupported() {
  return !rex::platform::IsPackagedApp() || !AppImageFolder().empty();
}

std::optional<InstallConfig> InstallConfig::Read() {
  if (auto cfg = ReadRecordFile(PortableRecordPath(),
                                InstallConnector::kPortableFile))
    return cfg;
#if REX_PLATFORM_WIN32
  return ReadRegistry();
#else
  return ReadRecordFile(ConfigRecordPath(), InstallConnector::kConfigFile);
#endif
}

fs::path InstallConfig::RecordFile() const {
  switch (connector) {
  case InstallConnector::kPortableFile:
    return PortableRecordPath();
#if !REX_PLATFORM_WIN32
  case InstallConnector::kConfigFile:
    return ConfigRecordPath();
#endif
  default:
    return {};
  }
}

bool InstallConfig::Write() const {
  switch (connector) {
  case InstallConnector::kPortableFile:
    return WriteRecordFile(PortableRecordPath(), Serialize(*this, false));
#if REX_PLATFORM_WIN32
  case InstallConnector::kRegistry:
    return WriteRegistry(*this);
#else
  case InstallConnector::kConfigFile:
    return WriteRecordFile(ConfigRecordPath(), Serialize(*this, true));
#endif
  default:
    REXBD_ERROR("Install connector '{}' is not available on this platform",
             ToString(connector));
    return false;
  }
}

bool InstallConfig::Clear(InstallConnector connector) {
  switch (connector) {
  case InstallConnector::kPortableFile:
    return RemoveRecordFile(PortableRecordPath());
#if REX_PLATFORM_WIN32
  case InstallConnector::kRegistry:
    return ClearRegistry();
#else
  case InstallConnector::kConfigFile:
    return RemoveRecordFile(ConfigRecordPath());
#endif
  default:
    return true;
  }
}

} // namespace bd::installer
