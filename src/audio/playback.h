/**
 * @file    audio/playback.h
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license BSD 3-Clause, see LICENSE
 */
#pragma once

namespace bd::audio {

class Playback {
public:
  static Playback &Get();

  // Posts to the UI thread, which is the one the runtime pauses audio on.
  void SetPaused(bool paused);
};

} // namespace bd::audio
