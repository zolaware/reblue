/**
 * @file    core/toml_file.h
 * @brief   TOML parsing from text and from host files.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <filesystem>
#include <optional>
#include <string_view>

#include <rex/result.h>
#include <toml++/toml.h>

namespace bd {

// Never logs. The error message names the origin, line and column.
rex::Result<toml::table> ParseTOML(std::string_view text,
                                   std::string_view origin);

// nullopt for a missing file without logging. An unreadable or malformed file
// logs one warning with its path and also gives nullopt.
std::optional<toml::table> LoadTOML(const std::filesystem::path &file);

} // namespace bd
