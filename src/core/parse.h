/**
 * @file    core/parse.h
 * @brief   Whole-token integer parsing and the ASCII digit test.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <charconv>
#include <concepts>
#include <optional>
#include <string_view>

namespace bd {

inline bool IsDigit(char c) { return c >= '0' && c <= '9'; }

// nullopt unless the whole text is one number that fits T.
template <std::integral T>
std::optional<T> ParseNumber(std::string_view text) {
  T value{};
  const char *end = text.data() + text.size();
  const auto result = std::from_chars(text.data(), end, value);
  if (result.ec != std::errc() || result.ptr != end)
    return std::nullopt;
  return value;
}

} // namespace bd
