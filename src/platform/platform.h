/**
 * @file    platform/platform.h
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <string_view>

#include "platform/host_devices.h"
#include "platform/hid.h"
#include "platform/key_capture.h"
#include "platform/keyboard_bridge.h"
#include "platform/native_window.h"
#include "platform/os_language.h"
#include "platform/reboot.h"
#include "platform/update/content_sync.h"
#include "platform/update/http.h"
#include "platform/update/manifest.h"
#include "platform/update/updates.h"

namespace bd::platform {

class HostUI {
public:
  static void ShowFatal(std::string_view title, std::string_view body);
};

} // namespace bd::platform
