#pragma once

#include <array>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <rex/hid/binding.h>
#include <rex/hid/input_system.h>
#include <rex/types.h>

#include "engine/input/actions.h"

namespace bd::engine {

using Source = rex::InputSource;
using SourceKind = rex::InputSourceType;

class Bindings {
public:
  static Bindings &Get();

  void Init(rex::hid::IInputSystem &input);

  // Adds the bind.* cvars to the registry and watches them. The registry keeps
  // the values a config file or the command line carried for them until then,
  // and the set reads them here.
  void Register();
  void Shutdown();

  // Seeds bind.* from the retired hid.keybind_* cvars and the controller type.
  // It reads the shipped button rows out of guest memory, so it runs once the
  // title is up, after Register.
  void Migrate();

  std::vector<Source> Sources(Action action) const;

  // The binds as of the last Reload, read without a lock or a copy. Engine
  // thread only. Everything else calls Sources.
  std::span<const Source> FrameSources(Action action) const;

  // Whether a mouse wheel direction is bound to a Mapped action live under
  // owners. Reads the binds as of the last Reload, engine thread only.
  bool WheelBound(OwnerMask owners) const;

  // Engine thread, once per frame. Copies the binds again when they changed.
  void Reload();

  bool SetSource(Action action, int slot, const Source &source);
  bool SetSources(Action action, std::span<const Source> sources);
  bool Reset(Action action);
  bool ResetContext(ActionContext context);

  std::vector<Action> Conflicts(Action action, const Source &source) const;

  u32 Generation() const { return set_ ? set_->GetGeneration() : 0; }

  void ReportParseErrors();

private:
  Bindings() = default;

  int Slot(Action action) const;

  rex::hid::IInputSystem *input_ = nullptr;
  std::array<rex::hid::BindingConfig, kActionCount> descs_;
  std::array<std::string, kActionCount> descriptions_;
  std::array<int, kActionCount> slot_ = {};
  std::unique_ptr<rex::hid::IBindingSet> set_;
  std::array<std::vector<Source>, kActionCount> frame_;
  u32 frame_generation_ = 0;
  bool migrated_ = false;
};

} // namespace bd::engine
