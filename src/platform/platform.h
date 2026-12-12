/**
 * @file    platform/platform.h
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <string_view>

#include <rex/ppc/recompiled_code.h>
#include <rex/kernel/title_runtime.h>

#include "platform/content_sync.h"
#include "platform/desktop_shortcut.h"
#include "platform/host_devices.h"
#include "platform/hid.h"
#include "platform/http.h"
#include "platform/key_capture.h"
#include "platform/keyboard_bridge.h"
#include "platform/manifest.h"
#include "platform/native_window.h"
#include "platform/os_language.h"
#include "platform/reboot.h"
#include "platform/updates.h"

namespace bd::platform {

// The recompiled function at a title address, null when there is none.
PPCFunc *FindTitleFunction(u32 address);

void ShowFatal(std::string_view title, std::string_view body);

} // namespace bd::platform
