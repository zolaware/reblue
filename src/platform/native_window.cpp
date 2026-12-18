/**
 * @file    platform/native_window.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "platform/native_window.h"

#include <rex/platform.h>

#if REX_PLATFORM_MAC
#include <unistd.h>

#include <string>
#endif

#include <rex/platform/native_window.h>

#include "core/logging.h"
#include <rex/platform/file.h>
#include <rex/platform/process.h>

namespace bd::platform {

#if REX_PLATFORM_WIN32

std::optional<plume::RenderWindow>
ToRenderWindow(const rex::NativeWindow &native) {
  if (native.type != rex::NativeWindow::Type::kWin32 || !native.window) {
    REXBD_ERROR("Window has no native HWND yet");
    return std::nullopt;
  }
  return static_cast<plume::RenderWindow>(native.window);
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

std::optional<plume::RenderWindow>
ToRenderWindow(const rex::NativeWindow &native) {
  if (native.type != rex::NativeWindow::Type::kCocoa || !native.window ||
      !native.layer) {
    REXBD_ERROR(
        "Window exposed no NSWindow/CAMetalLayer for the Metal surface");
    return std::nullopt;
  }
  plume::RenderWindow out{};
  out.window = native.window;
  out.view = native.layer;
  return out;
}

#else

std::optional<plume::RenderWindow>
ToRenderWindow(const rex::NativeWindow &native) {
  plume::RenderWindow out{};
  out = static_cast<SDL_Window *>(native.sdl);
  if (!out) {
    REXBD_ERROR("No SDL window available for the Vulkan surface");
    return std::nullopt;
  }
  return out;
}

#endif

} // namespace bd::platform
