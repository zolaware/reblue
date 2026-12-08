#pragma once

#include <atomic>
#include <mutex>
#include <vector>

#include <rex/input_keys.h>
#include <rex/types.h>

#include "engine/input/binding_registry.h"

namespace bd::engine {

class InputSources {
public:
  static InputSources &Get();

  void Sample(u32 padBlock);

  void OnInputEvent(const rex::InputEvent &event);

  bool Active(const Source &source) const;
  void ConsumeShortcut(Action action);

  f32 Axis(const Source &source, int component) const;

  static bool IsKeyboard(const Source &source);
  bool KeyboardEnabled() const;
  bool MouseEnabled() const;

  bool DeviceEnabled(const Source &source) const;

  f32 PadAnalog(int slot) const;

  u32 PadHeld() const { return padHeld_; }

  // Records that the engine pad reported a press this frame, and reads that
  // back draining. True for a key the MnK driver turned into pad state too, so
  // a caller telling the devices apart has to test the keyboard first.
  void MarkPadInputSeen();
  bool TakePadInputSeen();

private:
  InputSources() = default;

  bool Tapped(const Source &source) const;

  rex::VirtualKey consumedKey_ = rex::VirtualKey::kNone;
  u32 padHeld_ = 0;
  f32 padAnalog_[4] = {};
  int wheel_ = 0;
  std::mutex tapMutex_;
  std::vector<Source> pendingTaps_;
  std::vector<Source> taps_;
  u64 sampledTick_ = 0;
  std::atomic<bool> padInputSeen_{false};
};

} // namespace bd::engine
