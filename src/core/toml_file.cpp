/**
 * @file    core/toml_file.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "core/toml_file.h"

#include "core/logging.h"

#include <format>
#include <string>
#include <system_error>

#include <rex/platform/file.h>
#include <rex/string/text.h>

namespace bd {

rex::Result<toml::table> ParseTOML(std::string_view text,
                                   std::string_view origin) {
  try {
    return toml::parse(text);
  } catch (const toml::parse_error &e) {
    const auto &begin = e.source().begin;
    return rex::Err<toml::table>(
        rex::ErrorCategory::kFormat,
        std::format("{}:{}:{}: {}", origin, begin.line, begin.column,
                    e.description()));
  }
}

std::optional<toml::table> LoadTOML(const std::filesystem::path &file) {
  std::error_code ec;
  if (file.empty() || !std::filesystem::exists(file, ec))
    return std::nullopt;

  const std::string name = rex::string::PathToUTF8(file);
  const auto bytes = rex::platform::ReadHostFile(file);
  if (!bytes) {
    REXBD_WARN("{} unreadable: {}", name, bytes.error().GetDescription());
    return std::nullopt;
  }
  auto parsed =
      ParseTOML({reinterpret_cast<const char *>(bytes->data()), bytes->size()},
                name);
  if (!parsed) {
    REXBD_WARN("{}", parsed.error().GetDescription());
    return std::nullopt;
  }
  return std::move(*parsed);
}

} // namespace bd
