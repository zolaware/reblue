/**
 * @file    platform/native_window.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "platform/native_window.h"

#include <cstdint>
#include <string>

#include <rex/platform.h>
#include <rex/platform/file.h>
#include <rex/platform/native_window.h>
#include <rex/platform/process.h>
#include <rex/types.h>
#include <rex/ui/window.h>

#if REX_PLATFORM_WIN32
#include "core/windows_lean.h"
#else
#include <SDL3/SDL_video.h>
#endif
#if REX_PLATFORM_MAC
#include <unistd.h>
#endif

#include "core/logging.h"

namespace bd::platform {

#if REX_PLATFORM_WIN32

std::optional<nri::Window> ToNRIWindow(const rex::NativeWindow &native) {
  if (native.type != rex::NativeWindow::Type::kWin32 || !native.window) {
    REXBD_ERROR("Window has no native HWND yet");
    return std::nullopt;
  }
  nri::Window out{};
  out.windows.hwnd = native.window;
  return out;
}

rex::ui::WindowSize WindowPixelSize(const rex::NativeWindow &native) {
  // The client area of a minimized window is empty.
  RECT rect{};
  if (!GetClientRect(static_cast<HWND>(native.window), &rect))
    return {};
  return {static_cast<u32>(rect.right - rect.left),
          static_cast<u32>(rect.bottom - rect.top)};
}

#elif REX_PLATFORM_MAC

namespace {

void SetenvIfUnset(const char *name, const char *value) {
  if (const auto cur = rex::platform::GetEnvironmentValue(name);
      !cur || cur->empty())
    rex::platform::SetEnvironmentValue(name, value);
}

bool HasMoltenVK(const std::string &dir) {
  return access((dir + "/libMoltenVK.dylib").c_str(), R_OK) == 0;
}

bool PathListHas(const std::string &list, const std::string &dir) {
  for (size_t start = 0; start <= list.size();) {
    size_t end = list.find(':', start);
    if (end == std::string::npos)
      end = list.size();
    if (list.compare(start, end - start, dir) == 0)
      return true;
    start = end + 1;
  }
  return false;
}

// dyld reads its library search paths at launch.
__attribute__((constructor(101))) void
ReexecWithMoltenVK(int /*argc*/, char **argv) {
  (void)rex::platform::RaiseOpenFileLimit();

  SetenvIfUnset("SDL_MAC_PRESS_AND_HOLD", "0");

  SetenvIfUnset("MVK_CONFIG_SYNCHRONOUS_QUEUE_SUBMITS", "1");
  SetenvIfUnset("MVK_CONFIG_SEMAPHORE_SUPPORT_STYLE", "3");
  SetenvIfUnset("MVK_CONFIG_PRESENT_WITH_COMMAND_BUFFER", "1");

  if (rex::platform::GetEnvironmentValue("REBLUE_MOLTENVK_RELAUNCHED"))
    return;

  const std::string exe = rex::platform::GetExecutablePath().string();
  if (exe.empty())
    return;
  const std::string exe_dir = rex::platform::GetExecutableFolder().string();

  const std::string staged = exe_dir + "/vulkan/lib";
  const std::string old_lib =
      rex::platform::GetEnvironmentValue("DYLD_LIBRARY_PATH").value_or("");
  std::string new_lib = old_lib;
  if (HasMoltenVK(staged) && !PathListHas(old_lib, staged))
    new_lib = old_lib.empty() ? staged : staged + ":" + old_lib;

  // Keep Homebrew as a fallback so ImageIO loads Apple's PNG library.
  std::string old_fb =
      rex::platform::GetEnvironmentValue("DYLD_FALLBACK_LIBRARY_PATH")
          .value_or("");
  if (old_fb.empty())
    old_fb = "/usr/local/lib:/usr/lib";
  std::string new_fb = old_fb;
  for (const char *dir : {"/opt/homebrew/lib", "/usr/local/lib"}) {
    if (HasMoltenVK(dir) && !PathListHas(new_fb, dir)) {
      new_fb += ':';
      new_fb += dir;
    }
  }

  if (new_lib == old_lib && new_fb == old_fb)
    return;

  if (new_lib != old_lib)
    rex::platform::SetEnvironmentValue("DYLD_LIBRARY_PATH", new_lib);
  if (new_fb != old_fb)
    rex::platform::SetEnvironmentValue("DYLD_FALLBACK_LIBRARY_PATH", new_fb);
  rex::platform::SetEnvironmentValue("REBLUE_MOLTENVK_RELAUNCHED", "1");
  execv(exe.c_str(), argv);
}

} // namespace

std::optional<nri::Window> ToNRIWindow(const rex::NativeWindow &native) {
  if (native.type != rex::NativeWindow::Type::kCocoa || !native.layer) {
    REXBD_ERROR("Window exposed no CAMetalLayer for the Metal surface");
    return std::nullopt;
  }
  nri::Window out{};
  out.metal.caMetalLayer = native.layer;
  return out;
}

#else

std::optional<nri::Window> ToNRIWindow(const rex::NativeWindow &native) {
  nri::Window out{};
  if (native.type == rex::NativeWindow::Type::kWayland && native.window &&
      native.display) {
    out.wayland.display = native.display;
    out.wayland.surface = native.window;
    return out;
  }
  if (native.type == rex::NativeWindow::Type::kX11 && native.window &&
      native.display) {
    out.x11.dpy = native.display;
    out.x11.window = reinterpret_cast<uintptr_t>(native.window);
    return out;
  }
  REXBD_ERROR("Window exposed no X11 or Wayland handles for the Vulkan surface");
  return std::nullopt;
}

#endif

#if !REX_PLATFORM_WIN32

rex::ui::WindowSize WindowPixelSize(const rex::NativeWindow &native) {
  int width = 0;
  int height = 0;
  if (!SDL_GetWindowSizeInPixels(static_cast<SDL_Window *>(native.sdl), &width,
                                 &height))
    return {};
  return {static_cast<u32>(width), static_cast<u32>(height)};
}

#endif

} // namespace bd::platform
