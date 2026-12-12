/**
 * @file    audio/playback.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license BSD 3-Clause, see LICENSE
 */
#include "audio/playback.h"

#include <rex/kernel/title_runtime.h>
#include <rex/module.h>
#include <rex/ui/ui_system.h>

#include "platform/platform.h"

namespace bd::audio {

Playback &Playback::Get() {
  static Playback instance;
  return instance;
}

void Playback::SetPaused(bool paused) {
  auto *ui = REX_INTERFACE(rex::ui::IUISystem);
  if (!ui)
    return;
  ui->PostTask([paused] {
    if (rex::kernel::TitleRuntime *title = REX_RUNTIME())
      title->SetAudioPaused(paused);
  });
}

} // namespace bd::audio
