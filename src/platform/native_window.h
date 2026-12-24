/**
 * @file    platform/native_window.h
 * @brief   The app window as the swap chain target NRI takes.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <optional>

#include <NRI.h>

#include <Extensions/NRISwapChain.h>
#include <rex/platform/native_window.h>
#include <rex/ui/window.h>

namespace rex {
struct NativeWindow;
}

namespace bd::platform {

// Empty when the window system has not created the native window yet.
std::optional<nri::Window> ToNRIWindow(const rex::NativeWindow &native);

// The drawable size. 0 by 0 while the window is minimized.
rex::ui::WindowSize WindowPixelSize(const rex::NativeWindow &native);

} // namespace bd::platform
