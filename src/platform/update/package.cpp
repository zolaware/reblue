/**
 * @file    platform/update/package.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "platform/update/package.h"

#include <filesystem>
#include <fstream>
#include <string>

#include <picosha2.h>

#include "core/logging.h"
#include "core/zip_unpack.h"

namespace bd::platform {

namespace {

std::string SHA256File(const std::filesystem::path &path) {
  std::ifstream file(path, std::ios::binary);
  if (!file)
    return {};

  picosha2::byte_t hash[picosha2::k_digest_size];
  picosha2::hash256(file, hash, hash + picosha2::k_digest_size);
  return picosha2::bytes_to_hex_string(hash, hash + picosha2::k_digest_size);
}

} // namespace

Package::Result Package::FetchVerified(const std::string &url,
                                       const std::string &sha256,
                                       const std::filesystem::path &dest,
                                       const DownloadProgress &progress) {
  namespace fs = std::filesystem;
  std::error_code ec;
  const fs::path parent = dest.parent_path();
  if (!parent.empty()) {
    fs::create_directories(parent, ec);
    if (ec) {
      REXBD_ERROR("package cannot create {}: {}", parent.string(), ec.message());
      return Result::kDownloadFailed;
    }
  }

  if (fs::symlink_status(dest, ec).type() == fs::file_type::regular &&
      SHA256File(dest) == sha256)
    return Result::kOk;

  ec.clear();
  fs::remove(dest, ec);
  if (ec) {
    REXBD_ERROR("package cannot replace {}: {}", dest.string(), ec.message());
    return Result::kDownloadFailed;
  }

  const HTTPResult result = HTTP::Download(url, dest, progress);
  if (!result.Succeeded()) {
    REXBD_ERROR("package {} download failed: {}", url, result.error);
    fs::remove(dest, ec);
    return Result::kDownloadFailed;
  }
  if (SHA256File(dest) != sha256) {
    REXBD_ERROR("package {} does not match its manifest digest", url);
    fs::remove(dest, ec);
    return Result::kHashMismatch;
  }
  return Result::kOk;
}

Package::Result Package::Fetch(const std::string &url,
                               const std::string &sha256,
                               const std::filesystem::path &cache_zip,
                               const std::filesystem::path &dest,
                               const DownloadProgress &progress) {
  namespace fs = std::filesystem;
  const Result fetched = FetchVerified(url, sha256, cache_zip, progress);
  if (fetched != Result::kOk)
    return fetched;

  std::error_code ec;
  fs::remove_all(dest, ec);
  std::string error;
  if (!bd::UnpackZip(cache_zip, dest, error)) {
    REXBD_ERROR("package unpack failed: {}", error);
    fs::remove_all(dest, ec);
    return Result::kUnpackFailed;
  }
  return Result::kOk;
}

} // namespace bd::platform
