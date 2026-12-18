/**
 * @file    installer/desktop_shortcut.h
 * @brief   Writes a shortcut to the current user's desktop. Windows only.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <filesystem>
#include <string>
#include <string_view>

#include <rex/platform.h>

namespace bd::installer {

#if REX_PLATFORM_WIN32

class DesktopShortcut {
public:
  // Writes a shortcut named 'name' pointing at 'target'. Returns false and
  // fills 'error' on failure.
  static bool Create(const std::filesystem::path &target,
                     std::string_view name, std::string &error);
};

#endif // REX_PLATFORM_WIN32

} // namespace bd::installer
